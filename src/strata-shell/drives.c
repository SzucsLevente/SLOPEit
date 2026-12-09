// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Removable drives: a toast when a USB stick or SD card with a filesystem
 * appears ("[ open ]"), DRIVE rows in the system stratum (open, eject).
 *
 * Detection is udev only; udisks2 is called (and so D-Bus-activated) the first
 * time a drive is opened or ejected, so a session that never sees a USB stick
 * never pays for udisksd. Mounting through udisks2 needs no password for the
 * active local session (its default polkit policy), and mounts land in
 * /media/USER/LABEL. A disk that has any filesystem mounted elsewhere (the
 * live USB stick, a disk in /etc/fstab) is the system's and is not offered.
 */
#include "shell.h"

#include <libudev.h>

#define UDISKS "org.freedesktop.UDisks2"

static struct udev *udev;

/* --------------------------------------------------------------- scanning */

struct mnt {
	dev_t dev;
	char path[256];
};

/* Mount points from /proc/self/mountinfo ("ID PARENT MAJ:MIN ROOT MOUNTPOINT ..."). */
static int read_mounts(struct mnt *m, int max)
{
	FILE *f = fopen("/proc/self/mountinfo", "re");
	if (!f)
		return 0;
	int n = 0;
	char line[1024];
	while (n < max && fgets(line, sizeof line, f)) {
		unsigned maj, min;
		char root[256], point[256];
		if (sscanf(line, "%*d %*d %u:%u %255s %255s", &maj, &min, root, point) != 4 || maj == 0)
			continue;
		/* Unescape the octal escapes mountinfo uses for spaces and tabs. */
		char *o = m[n].path;
		for (const char *p = point; *p && o < m[n].path + sizeof m[n].path - 1; p++) {
			if (p[0] == '\\' && p[1] >= '0' && p[1] <= '7' && p[2] && p[3]) {
				*o++ = (char)((p[1] - '0') * 64 + (p[2] - '0') * 8 + (p[3] - '0'));
				p += 3;
			} else {
				*o++ = *p;
			}
		}
		*o = '\0';
		m[n].dev = makedev(maj, min);
		n++;
	}
	fclose(f);
	return n;
}

static bool user_mount_point(const char *p)
{
	return g_str_has_prefix(p, "/media/") || g_str_has_prefix(p, "/run/media/");
}

static dev_t disk_of(struct udev_device *d)
{
	if (!g_strcmp0(udev_device_get_devtype(d), "disk"))
		return udev_device_get_devnum(d);
	struct udev_device *p = udev_device_get_parent_with_subsystem_devtype(d, "block", "disk");
	return p ? udev_device_get_devnum(p) : 0;
}

static dev_t disk_of_devnum(dev_t dev)
{
	struct udev_device *d = udev_device_new_from_devnum(udev, 'b', dev);
	if (!d)
		return 0;
	dev_t r = disk_of(d);
	udev_device_unref(d);
	return r;
}

static bool removable(struct udev_device *d)
{
	struct udev_device *disk = !g_strcmp0(udev_device_get_devtype(d), "disk") ? d
		: udev_device_get_parent_with_subsystem_devtype(d, "block", "disk");
	if (!disk)
		return false;
	const char *rem = udev_device_get_sysattr_value(disk, "removable");
	const char *bus = udev_device_get_property_value(d, "ID_BUS");
	const char *name = udev_device_get_sysname(disk);
	return (rem && rem[0] == '1') || !g_strcmp0(bus, "usb") || (name && g_str_has_prefix(name, "mmcblk"));
}

static void human_size(uint64_t bytes, char *out, size_t n)
{
	const char *u[] = { "B", "KB", "MB", "GB", "TB" };
	double v = (double)bytes;
	int i = 0;
	while (v >= 1000 && i < 4) {
		v /= 1000;
		i++;
	}
	snprintf(out, n, v < 10 && i ? "%.1f %s" : "%.0f %s", v, u[i]);
}

static void describe(struct udev_device *d, struct drive *dr)
{
	const char *label = udev_device_get_property_value(d, "ID_FS_LABEL");
	const char *model = udev_device_get_property_value(d, "ID_MODEL");
	if (label && *label) {
		g_strlcpy(dr->label, label, sizeof dr->label);
		for (char *p = dr->label; *p; p++)
			if (*p == '_')
				*p = ' ';
	} else if (model && *model) {
		snprintf(dr->label, sizeof dr->label, "%s", model);
		for (char *p = dr->label; *p; p++)
			if (*p == '_')
				*p = ' ';
	} else {
		g_strlcpy(dr->label, "USB drive", sizeof dr->label);
	}
	const char *sz = udev_device_get_sysattr_value(d, "size");
	dr->size[0] = '\0';
	if (sz)
		human_size(g_ascii_strtoull(sz, NULL, 10) * 512, dr->size, sizeof dr->size);
}

static struct drive *find_drive(const char *name)
{
	for (int i = 0; i < shell->ndrives; i++)
		if (!strcmp(shell->drives[i].name, name))
			return &shell->drives[i];
	return NULL;
}

static void announce(const struct drive *d);

/* Rebuild the drive list from udev and mountinfo; announce drives not seen before. */
void drives_scan(bool notify_new)
{
	if (!udev)
		return;
	struct mnt mounts[256];
	int nm = read_mounts(mounts, 256);
	dev_t system_disks[64];
	int ns = 0;
	for (int i = 0; i < nm && ns < 64; i++)
		if (!user_mount_point(mounts[i].path))
			system_disks[ns++] = disk_of_devnum(mounts[i].dev);

	struct drive old[MAX_DRIVES];
	int nold = shell->ndrives;
	memcpy(old, shell->drives, sizeof old);
	shell->ndrives = 0;

	struct udev_enumerate *en = udev_enumerate_new(udev);
	udev_enumerate_add_match_subsystem(en, "block");
	udev_enumerate_add_match_property(en, "ID_FS_USAGE", "filesystem");
	udev_enumerate_scan_devices(en);
	struct udev_list_entry *e;
	udev_list_entry_foreach(e, udev_enumerate_get_list_entry(en)) {
		if (shell->ndrives >= MAX_DRIVES)
			break;
		struct udev_device *d = udev_device_new_from_syspath(udev, udev_list_entry_get_name(e));
		if (!d)
			continue;
		bool ok = removable(d);
		dev_t disk = disk_of(d);
		for (int i = 0; ok && i < ns; i++)
			if (system_disks[i] && system_disks[i] == disk)
				ok = false;
		if (ok) {
			struct drive *dr = &shell->drives[shell->ndrives++];
			memset(dr, 0, sizeof *dr);
			g_strlcpy(dr->name, udev_device_get_sysname(d), sizeof dr->name);
			dr->disk = disk;
			describe(d, dr);
			dev_t dev = udev_device_get_devnum(d);
			for (int i = 0; i < nm; i++)
				if (mounts[i].dev == dev) {
					g_strlcpy(dr->mount, mounts[i].path, sizeof dr->mount);
					break;
				}
			for (int i = 0; i < nold; i++)
				if (!strcmp(old[i].name, dr->name))
					dr->busy = old[i].busy;
		}
		udev_device_unref(d);
	}
	udev_enumerate_unref(en);

	if (notify_new)
		for (int i = 0; i < shell->ndrives; i++) {
			bool seen = false;
			for (int k = 0; k < nold; k++)
				seen |= !strcmp(old[k].name, shell->drives[i].name);
			if (!seen)
				announce(&shell->drives[i]);
		}
	system_update();
}

/* ------------------------------------------------------------- udisks2 calls */

static char *block_path(const char *name)
{
	/* udisks escapes object path elements; kernel names of removable disks
	 * (sdb1, mmcblk0p1) only contain characters that need no escaping. */
	return g_strdup_printf("/org/freedesktop/UDisks2/block_devices/%s", name);
}

static void fail(const char *what, GError *err)
{
	char msg[256];
	const char *m = err ? err->message : "unknown error";
	/* Strip the "GDBus.Error:org.freedesktop.UDisks2.Error.DeviceBusy: " prefix. */
	const char *colon = g_str_has_prefix(m, "GDBus.Error:") ? strstr(m, ": ") : NULL;
	snprintf(msg, sizeof msg, "%s", colon ? colon + 2 : m);
	notify_local("Drives", what, msg, 1);
}

static void open_path(const char *path)
{
	char *argv[] = { "xdg-open", (char *)path, NULL };
	GError *err = NULL;
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
			   NULL, NULL, NULL, &err)) {
		fail("Could not open the drive", err);
		g_error_free(err);
	}
}

static void mount_done(GObject *src, GAsyncResult *res, gpointer data)
{
	char *name = data;
	GError *err = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	struct drive *d = find_drive(name);
	if (d)
		d->busy = false;
	if (!v) {
		/* Already mounted (by a file manager, say): just open it. */
		if (d && d->mount[0])
			open_path(d->mount);
		else
			fail("Could not open the drive", err);
		g_clear_error(&err);
	} else {
		const char *path;
		g_variant_get(v, "(&s)", &path);
		open_path(path);
		g_variant_unref(v);
	}
	g_free(name);
	drives_scan(false);
}

void drives_open(const char *name)
{
	struct drive *d = find_drive(name);
	if (!d || d->busy || !shell->system_bus)
		return;
	if (d->mount[0]) {
		open_path(d->mount);
		return;
	}
	d->busy = true;
	char *path = block_path(name);
	GVariantBuilder opts;
	g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
	g_dbus_connection_call(shell->system_bus, UDISKS, path, UDISKS ".Filesystem", "Mount",
			       g_variant_new("(a{sv})", &opts), G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE,
			       120000, NULL, mount_done, g_strdup(name));
	g_free(path);
	system_update();
}

/* Ejecting: unmount every mounted filesystem of the disk, then power it off. */
struct eject {
	dev_t disk;
	char label[96];
	char drive_obj[256];
	int pending;
	bool failed;
};

static void eject_finished(struct eject *e)
{
	for (int i = 0; i < shell->ndrives; i++)
		if (shell->drives[i].disk == e->disk)
			shell->drives[i].busy = false;
	if (!e->failed)
		notify_local("Drives", e->label, "can be removed now", 0);
	g_free(e);
	drives_scan(false);
}

static void poweroff_done(GObject *src, GAsyncResult *res, gpointer data)
{
	struct eject *e = data;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	/* Card readers cannot power off; the filesystems are unmounted, which is
	 * what makes removal safe, so this is not reported as a failure. */
	if (v)
		g_variant_unref(v);
	eject_finished(e);
}

static void drive_prop_done(GObject *src, GAsyncResult *res, gpointer data)
{
	struct eject *e = data;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	GVariant *inner = NULL;
	if (v) {
		g_variant_get(v, "(v)", &inner);
		const char *obj = g_variant_get_string(inner, NULL);
		g_strlcpy(e->drive_obj, obj, sizeof e->drive_obj);
		g_variant_unref(inner);
		g_variant_unref(v);
	}
	if (!e->failed && e->drive_obj[0] && strcmp(e->drive_obj, "/")) {
		GVariantBuilder opts;
		g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
		g_dbus_connection_call(shell->system_bus, UDISKS, e->drive_obj, UDISKS ".Drive", "PowerOff",
				       g_variant_new("(a{sv})", &opts), NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL,
				       poweroff_done, e);
		return;
	}
	eject_finished(e);
}

static void unmount_done(GObject *src, GAsyncResult *res, gpointer data)
{
	struct eject *e = data;
	GError *err = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (v) {
		g_variant_unref(v);
	} else if (!g_dbus_error_is_remote_error(err) ||
		   strcmp(g_dbus_error_get_remote_error(err), UDISKS ".Error.NotMounted")) {
		if (!e->failed) {
			char t[160];
			snprintf(t, sizeof t, "%s is still in use", e->label);
			fail(t, err);
		}
		e->failed = true;
	}
	g_clear_error(&err);
	if (--e->pending > 0)
		return;
	if (e->failed) {
		eject_finished(e);
		return;
	}
	/* Find the drive object through any partition of the disk. */
	for (int i = 0; i < shell->ndrives; i++)
		if (shell->drives[i].disk == e->disk) {
			char *path = block_path(shell->drives[i].name);
			g_dbus_connection_call(shell->system_bus, UDISKS, path, "org.freedesktop.DBus.Properties", "Get",
					       g_variant_new("(ss)", UDISKS ".Block", "Drive"), G_VARIANT_TYPE("(v)"),
					       G_DBUS_CALL_FLAGS_NONE, 30000, NULL, drive_prop_done, e);
			g_free(path);
			return;
		}
	eject_finished(e);
}

void drives_eject(const char *name)
{
	struct drive *d = find_drive(name);
	if (!d || d->busy || !shell->system_bus)
		return;
	struct eject *e = g_new0(struct eject, 1);
	e->disk = d->disk;
	g_strlcpy(e->label, d->label, sizeof e->label);
	for (int i = 0; i < shell->ndrives; i++) {
		struct drive *p = &shell->drives[i];
		if (p->disk != d->disk)
			continue;
		p->busy = true;
		e->pending++;
		char *path = block_path(p->name);
		GVariantBuilder opts;
		g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
		g_dbus_connection_call(shell->system_bus, UDISKS, path, UDISKS ".Filesystem", "Unmount",
				       g_variant_new("(a{sv})", &opts), NULL, G_DBUS_CALL_FLAGS_NONE, 120000, NULL,
				       unmount_done, e);
		g_free(path);
	}
	system_update();
}

/* --------------------------------------------------------------- toasts */

static void toast_action(const char *action, const char *arg)
{
	if (!strcmp(action, "open") || !strcmp(action, "default"))
		drives_open(arg);
}

static void announce(const struct drive *d)
{
	char body[160];
	snprintf(body, sizeof body, "%s%s%s", d->size, d->size[0] ? " · " : "", "open it, or eject it from the system stratum (Super+S)");
	const char *actions[] = { "default", "open", "open", "open", NULL };
	notify_local_full("Drives", "drive-removable-media", d->label, body, actions, toast_action, d->name);
}

/* ------------------------------------------------------------------ init */

static guint rescan_timer;

static gboolean rescan(gpointer data)
{
	(void)data;
	rescan_timer = 0;
	drives_scan(true);
	return G_SOURCE_REMOVE;
}

static gboolean udev_block_event(gint fd, GIOCondition cond, gpointer data)
{
	(void)fd; (void)cond;
	struct udev_device *dev = udev_monitor_receive_device(data);
	if (dev)
		udev_device_unref(dev);
	/* A stick produces a burst of events (disk, partitions, change); one
	 * rescan after they settle. */
	if (rescan_timer)
		g_source_remove(rescan_timer);
	rescan_timer = g_timeout_add(400, rescan, NULL);
	return G_SOURCE_CONTINUE;
}

void drives_init(void)
{
	udev = udev_new();
	if (!udev)
		return;
	struct udev_monitor *mon = udev_monitor_new_from_netlink(udev, "udev");
	if (mon) {
		udev_monitor_filter_add_match_subsystem_devtype(mon, "block", NULL);
		udev_monitor_enable_receiving(mon);
		g_unix_fd_add(udev_monitor_get_fd(mon), G_IO_IN, udev_block_event, mon);
	}
	drives_scan(false); /* drives already present at login are listed, not announced */
}
