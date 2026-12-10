// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Readouts and controls for the Spine and the System stratum. Everything is
 * event-driven (ARCHITECTURE.md §9.3): udev for the battery, D-Bus signals
 * for the network, one minute-aligned timer for the clock; sound is queried
 * only when it changes or the panel opens. A missing service hides its
 * readout instead of showing an error.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <libudev.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shell.h"

/* ---------------------------------------------------------------- battery */

static long read_long(const char *dir, const char *name, long fallback)
{
	char path[512], buf[64];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	FILE *f = fopen(path, "re");
	if (!f)
		return fallback;
	long v = fallback;
	if (fgets(buf, sizeof buf, f))
		v = strtol(buf, NULL, 10);
	fclose(f);
	return v;
}

static void read_str(const char *dir, const char *name, char *out, size_t n)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	out[0] = '\0';
	FILE *f = fopen(path, "re");
	if (!f)
		return;
	if (fgets(out, (int)n, f))
		out[strcspn(out, "\n")] = '\0';
	fclose(f);
}

static guint battery_timer;

static gboolean battery_tick(gpointer data)
{
	(void)data;
	battery_timer = 0;
	battery_refresh();
	return G_SOURCE_REMOVE;
}

void battery_refresh(void)
{
	if (!shell->battery.path[0]) {
		DIR *d = opendir("/sys/class/power_supply");
		struct dirent *e;
		while (d && (e = readdir(d))) {
			char dir[400], type[32], scope[32];
			snprintf(dir, sizeof dir, "/sys/class/power_supply/%s", e->d_name);
			read_str(dir, "type", type, sizeof type);
			read_str(dir, "scope", scope, sizeof scope);
			if (!strcmp(type, "Battery") && strcmp(scope, "Device") != 0) {
				g_strlcpy(shell->battery.path, dir, sizeof shell->battery.path);
				break;
			}
		}
		if (d)
			closedir(d);
	}
	if (!shell->battery.path[0]) {
		shell->battery.present = false;
		return;
	}
	const char *p = shell->battery.path;
	char status[32];
	read_str(p, "status", status, sizeof status);
	shell->battery.present = true;
	shell->battery.percent = (int)read_long(p, "capacity", 0);
	shell->battery.charging = !strcmp(status, "Charging");
	shell->battery.full = !strcmp(status, "Full");
	long now = read_long(p, "energy_now", -1), rate = read_long(p, "power_now", -1);
	if (now < 0) {
		now = read_long(p, "charge_now", -1);
		rate = read_long(p, "current_now", -1);
	}
	shell->battery.minutes = (now > 0 && rate > 0 && !strcmp(status, "Discharging")) ? (int)(now * 60 / rate) : 0;
	/* Tell the compositor when the battery runs low, so AUTO stays at LITE
	 * at most (DESIGN.md §7). Only transitions are sent. */
	static int reported = -1;
	int low = !strcmp(status, "Discharging") && shell->battery.percent <= 20;
	if (low != reported && shell->mgr) {
		reported = low;
		shell_action("battery-low", low ? "on" : "off");
	}
	/* Discharging: re-read once a minute; otherwise udev events are enough. */
	if (!strcmp(status, "Discharging") && !battery_timer)
		battery_timer = g_timeout_add_seconds(60, battery_tick, NULL);
	spine_update();
	system_update();
}

static gboolean udev_event(gint fd, GIOCondition cond, gpointer data)
{
	(void)fd; (void)cond;
	struct udev_monitor *mon = data;
	struct udev_device *dev = udev_monitor_receive_device(mon);
	if (dev) {
		udev_device_unref(dev);
		battery_refresh();
	}
	return G_SOURCE_CONTINUE;
}

/* ---------------------------------------------------------------- network */

static void net_services(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (!v)
		return;
	GVariantIter *it;
	g_variant_get(v, "(a(oa{sv}))", &it);
	const char *path;
	GVariant *props;
	shell->net.naps = 0;
	shell->net.name[0] = '\0';
	shell->net.wifi = shell->net.wired = false;
	while (g_variant_iter_next(it, "(&o@a{sv})", &path, &props)) {
		const char *type = "", *name = "", *state = "";
		guchar strength = 0;
		gboolean favorite = FALSE;
		g_variant_lookup(props, "Type", "&s", &type);
		g_variant_lookup(props, "Name", "&s", &name);
		g_variant_lookup(props, "State", "&s", &state);
		g_variant_lookup(props, "Strength", "y", &strength);
		g_variant_lookup(props, "Favorite", "b", &favorite);
		bool connected = !strcmp(state, "ready") || !strcmp(state, "online");
		if (connected && !shell->net.name[0]) {
			g_strlcpy(shell->net.name, name[0] ? name : type, sizeof shell->net.name);
			shell->net.wifi = !strcmp(type, "wifi");
			shell->net.wired = !strcmp(type, "ethernet");
			shell->net.strength = strength;
		}
		if (!strcmp(type, "wifi") && name[0] && shell->net.naps < 12) {
			GVariant *sec = g_variant_lookup_value(props, "Security", G_VARIANT_TYPE("as"));
			bool secured = false;
			if (sec) {
				const char **s = g_variant_get_strv(sec, NULL);
				for (int i = 0; s[i]; i++)
					if (strcmp(s[i], "none"))
						secured = true;
				g_free(s);
				g_variant_unref(sec);
			}
			int i = shell->net.naps++;
			g_strlcpy(shell->net.aps[i].path, path, sizeof shell->net.aps[i].path);
			g_strlcpy(shell->net.aps[i].name, name, sizeof shell->net.aps[i].name);
			shell->net.aps[i].strength = strength;
			shell->net.aps[i].secured = secured;
			shell->net.aps[i].connected = connected;
			shell->net.aps[i].favorite = favorite;
		}
		g_variant_unref(props);
	}
	g_variant_iter_free(it);
	g_variant_unref(v);
	spine_update();
	system_update();
}

static void net_technologies(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (!v)
		return;
	GVariantIter *it;
	g_variant_get(v, "(a(oa{sv}))", &it);
	const char *path;
	GVariant *props;
	shell->net.have_wifi = false;
	while (g_variant_iter_next(it, "(&o@a{sv})", &path, &props)) {
		const char *type = "";
		gboolean powered = FALSE;
		g_variant_lookup(props, "Type", "&s", &type);
		g_variant_lookup(props, "Powered", "b", &powered);
		if (!strcmp(type, "wifi")) {
			shell->net.have_wifi = true;
			shell->net.wifi_powered = powered;
		}
		g_variant_unref(props);
	}
	g_variant_iter_free(it);
	g_variant_unref(v);
	system_update();
}

static void net_properties(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (!v) {
		shell->net.state = 0; /* no ConnMan: hide the readout */
		spine_update();
		return;
	}
	GVariant *props;
	g_variant_get(v, "(@a{sv})", &props);
	const char *state = "offline";
	g_variant_lookup(props, "State", "&s", &state);
	/* STRATA turns ConnMan's online check off (privacy), so "ready" means
	 * connected; "online" appears only if an admin turns the check on. */
	shell->net.state = !strcmp(state, "online") || !strcmp(state, "ready") ? 3 : 1;
	g_variant_unref(props);
	g_variant_unref(v);
	spine_update();
}

static void network_refresh(void)
{
	if (!shell->system_bus)
		return;
	GDBusConnection *b = shell->system_bus;
	g_dbus_connection_call(b, "net.connman", "/", "net.connman.Manager", "GetProperties", NULL,
			       G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, net_properties, NULL);
	g_dbus_connection_call(b, "net.connman", "/", "net.connman.Manager", "GetServices", NULL,
			       G_VARIANT_TYPE("(a(oa{sv}))"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, net_services, NULL);
	g_dbus_connection_call(b, "net.connman", "/", "net.connman.Manager", "GetTechnologies", NULL,
			       G_VARIANT_TYPE("(a(oa{sv}))"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, net_technologies, NULL);
}

static guint net_debounce;

static gboolean net_debounced(gpointer data)
{
	(void)data;
	net_debounce = 0;
	network_refresh();
	return G_SOURCE_REMOVE;
}

static void connman_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
			   const char *signal, GVariant *params, gpointer data)
{
	(void)c; (void)sender; (void)path; (void)iface; (void)signal; (void)params; (void)data;
	/* Scans emit bursts of signals: refresh once per burst. */
	if (!net_debounce)
		net_debounce = g_timeout_add(300, net_debounced, NULL);
}

void network_wifi_power(bool on)
{
	if (!shell->system_bus)
		return;
	g_dbus_connection_call(shell->system_bus, "net.connman", "/net/connman/technology/wifi",
			       "net.connman.Technology", "SetProperty",
			       g_variant_new("(sv)", "Powered", g_variant_new_boolean(on)), NULL,
			       G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
}

static void connect_done(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GError *err = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (v) {
		g_variant_unref(v);
		return;
	}
	notify_local("Network", "Could not connect", err->message, 1);
	g_error_free(err);
}

void network_connect(const char *path)
{
	/* A secured network that was never joined needs its password: Settings
	 * asks for it (it is ConnMan's agent while connecting). */
	for (int i = 0; i < shell->net.naps; i++)
		if (!strcmp(shell->net.aps[i].path, path) && shell->net.aps[i].secured && !shell->net.aps[i].favorite) {
			char *q = g_shell_quote(path), cmd[512];
			snprintf(cmd, sizeof cmd, "strata-settings --page network --connect %s", q);
			g_free(q);
			system_close();
			shell_exec(cmd);
			return;
		}
	if (shell->system_bus)
		g_dbus_connection_call(shell->system_bus, "net.connman", path, "net.connman.Service", "Connect", NULL,
				       NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL, connect_done, NULL);
}

/* ------------------------------------------------------------------ sound */

void sound_refresh(void)
{
	char *out = NULL;
	gint status = 1;
	char *argv[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (!g_file_test("/usr/bin/wpctl", G_FILE_TEST_IS_EXECUTABLE) ||
	    !g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL,
			  &status, NULL) || status != 0 || !out) {
		shell->sound.present = false;
		g_free(out);
		return;
	}
	double v = 0;
	if (sscanf(out, "Volume: %lf", &v) == 1) {
		shell->sound.present = true;
		shell->sound.volume = (int)(v * 100 + 0.5);
		shell->sound.muted = strstr(out, "MUTED") != NULL;
	}
	g_free(out);
}

void sound_change(int delta, bool toggle_mute)
{
	char cmd[128];
	if (toggle_mute)
		snprintf(cmd, sizeof cmd, "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle");
	else
		snprintf(cmd, sizeof cmd, "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ %d%%%c", delta < 0 ? -delta : delta,
			 delta < 0 ? '-' : '+');
	g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);
	sound_refresh();
	spine_osd(1);
	system_update();
}

/* ------------------------------------------------------------- brightness */

static void backlight_find(void)
{
	DIR *d = opendir("/sys/class/backlight");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char dir[400];
		snprintf(dir, sizeof dir, "/sys/class/backlight/%s", e->d_name);
		g_strlcpy(shell->backlight.name, e->d_name, sizeof shell->backlight.name);
		shell->backlight.max = (int)read_long(dir, "max_brightness", 0);
		shell->backlight.value = (int)read_long(dir, "brightness", 0);
		shell->backlight.present = shell->backlight.max > 0;
		break;
	}
	if (d)
		closedir(d);
}

void brightness_change(int delta_percent)
{
	if (!shell->backlight.present || !shell->system_bus)
		return;
	int v = shell->backlight.value + delta_percent * shell->backlight.max / 100;
	int min = shell->backlight.max / 20 > 0 ? shell->backlight.max / 20 : 1; /* never fully dark */
	v = v < min ? min : v > shell->backlight.max ? shell->backlight.max : v;
	/* logind lets the active session set brightness without root. */
	g_dbus_connection_call(shell->system_bus, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
			       "org.freedesktop.login1.Session", "SetBrightness",
			       g_variant_new("(ssu)", "backlight", shell->backlight.name, (guint32)v), NULL,
			       G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
	shell->backlight.value = v;
	spine_osd(2);
	system_update();
}

/* ------------------------------------------------------------------ power */

void power_action(const char *what)
{
	if (!strcmp(what, "lock")) {
		shell_action("lock", NULL);
		return;
	}
	if (!strcmp(what, "logout")) {
		shell_action("quit", NULL);
		return;
	}
	const char *method = !strcmp(what, "suspend") ? "Suspend" : !strcmp(what, "reboot") ? "Reboot"
			   : !strcmp(what, "poweroff") ? "PowerOff" : NULL;
	if (!method || !shell->system_bus)
		return;
	if (!strcmp(what, "suspend"))
		shell_action("lock", NULL); /* wake up locked */
	g_dbus_connection_call(shell->system_bus, "org.freedesktop.login1", "/org/freedesktop/login1",
			       "org.freedesktop.login1.Manager", method, g_variant_new("(b)", TRUE), NULL,
			       G_DBUS_CALL_FLAGS_NONE, 10000, NULL, NULL, NULL);
}

/* ------------------------------------------------------------------ clock */

void clock_text(char *hh, char *mm, char *date, size_t n)
{
	GDateTime *now = g_date_time_new_now_local();
	bool twelve = strata_clock_12h(&shell->cfg);
	char *h = g_date_time_format(now, twelve ? "%I" : "%H"), *m = g_date_time_format(now, "%M");
	/* 12 h: the Spine shows 01-12, the date line carries AM/PM. */
	char *d = g_date_time_format(now, twelve ? "%a %-d %B %Y · %p · week %V" : "%a %-d %B %Y · week %V");
	snprintf(hh, n, "%s", h);
	snprintf(mm, n, "%s", m);
	snprintf(date, 64, "%s", d);
	for (char *p = date; *p; p++)
		*p = (char)g_ascii_toupper(*p);
	g_free(h);
	g_free(m);
	g_free(d);
	g_date_time_unref(now);
}

static gboolean clock_tick(gpointer data)
{
	(void)data;
	spine_update();
	system_update();
	clock_start();
	return G_SOURCE_REMOVE;
}

/* One wake-up per minute, at the minute boundary (seconds are never shown). */
void clock_start(void)
{
	GDateTime *now = g_date_time_new_now_local();
	int ms = (60 - g_date_time_get_second(now)) * 1000 - g_date_time_get_microsecond(now) / 1000 + 50;
	g_date_time_unref(now);
	shell->clock_timer = g_timeout_add((guint)(ms > 0 ? ms : 1000), clock_tick, NULL);
}

/* -------------------------------------------------------------- bluetooth */
/* BlueZ is optional (Settings › Software installs it). The shell watches for
 * its bus name without starting it, so systems without Bluetooth pay nothing. */

static guint bt_sub, bt_timer;

static void bt_objects(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	shell->bt.present = false;
	shell->bt.powered = false;
	shell->bt.connected = 0;
	shell->bt.device[0] = '\0';
	if (v) {
		GVariantIter *objs, *ifaces;
		const char *path, *iface;
		GVariant *props;
		g_variant_get(v, "(a{oa{sa{sv}}})", &objs);
		while (g_variant_iter_next(objs, "{&oa{sa{sv}}}", &path, &ifaces)) {
			while (g_variant_iter_next(ifaces, "{&s@a{sv}}", &iface, &props)) {
				gboolean b = FALSE;
				const char *name = NULL;
				if (!strcmp(iface, "org.bluez.Adapter1") && !shell->bt.present) {
					shell->bt.present = true;
					g_strlcpy(shell->bt.adapter, path, sizeof shell->bt.adapter);
					if (g_variant_lookup(props, "Powered", "b", &b))
						shell->bt.powered = b;
				} else if (!strcmp(iface, "org.bluez.Device1") &&
					   g_variant_lookup(props, "Connected", "b", &b) && b) {
					if (!shell->bt.connected++ && g_variant_lookup(props, "Alias", "&s", &name))
						g_strlcpy(shell->bt.device, name, sizeof shell->bt.device);
				}
				g_variant_unref(props);
			}
			g_variant_iter_free(ifaces);
		}
		g_variant_iter_free(objs);
		g_variant_unref(v);
	}
	system_update();
}

static gboolean bt_refresh(gpointer data)
{
	(void)data;
	bt_timer = 0;
	g_dbus_connection_call(shell->system_bus, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager",
			       "GetManagedObjects", NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
			       G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000, NULL, bt_objects, NULL);
	return G_SOURCE_REMOVE;
}

static void bt_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
		      const char *sig, GVariant *params, gpointer data)
{
	(void)c; (void)sender; (void)path; (void)iface; (void)sig; (void)params; (void)data;
	/* Discovery produces a stream of RSSI updates; coalesce them. */
	if (!bt_timer)
		bt_timer = g_timeout_add(300, bt_refresh, NULL);
}

static void bt_appeared(GDBusConnection *c, const char *name, const char *owner, gpointer data)
{
	(void)name; (void)data;
	if (!bt_sub)
		bt_sub = g_dbus_connection_signal_subscribe(c, owner, NULL, NULL, NULL, NULL,
							    G_DBUS_SIGNAL_FLAGS_NONE, bt_signal, NULL, NULL);
	bt_refresh(NULL);
}

static void bt_vanished(GDBusConnection *c, const char *name, gpointer data)
{
	(void)name; (void)data;
	if (bt_sub) {
		g_dbus_connection_signal_unsubscribe(c, bt_sub);
		bt_sub = 0;
	}
	shell->bt.present = false;
	system_update();
}

static void bt_set_done(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GError *err = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (v) {
		g_variant_unref(v);
	} else {
		/* Usually org.bluez.Error.Blocked: a hardware switch or rfkill. */
		notify_local("Bluetooth", "Bluetooth could not be switched",
			     strstr(err->message, "Blocked") ? "it is blocked by a hardware switch or airplane mode"
							     : err->message, 1);
		g_error_free(err);
	}
	bt_refresh(NULL);
}

void bluetooth_power(bool on)
{
	if (!shell->bt.present)
		return;
	g_dbus_connection_call(shell->system_bus, "org.bluez", shell->bt.adapter, "org.freedesktop.DBus.Properties", "Set",
			       g_variant_new("(ssv)", "org.bluez.Adapter1", "Powered", g_variant_new_boolean(on)),
			       NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, bt_set_done, NULL);
}

/* ------------------------------------------------------------ night light */
/* [display] night-light, night-light-from/-to (HH:MM), night-light-temperature.
 * wlsunset does the work through wlr-gamma-control; it sleeps between its
 * transitions, so the cost is one small idle process while enabled. */

static GPid sunset_pid;
static char sunset_args[96];

static void sunset_exited(GPid pid, int status, gpointer data)
{
	(void)status; (void)data;
	g_spawn_close_pid(pid);
	if (pid == sunset_pid)
		sunset_pid = 0;
}

static bool valid_hhmm(const char *t)
{
	int h, m;
	return t && strlen(t) == 5 && sscanf(t, "%2d:%2d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60;
}

void nightlight_apply(void)
{
	const struct strata_config *c = &shell->cfg;
	bool on = strata_parse_bool(strata_config_get(c, "display", "night-light", NULL), false);
	const char *from = strata_config_get(c, "display", "night-light-from", "20:00");
	const char *to = strata_config_get(c, "display", "night-light-to", "07:00");
	int temp = strata_parse_int(strata_config_get(c, "display", "night-light-temperature", NULL), 4000, 2500, 6000);
	if (!valid_hhmm(from))
		from = "20:00";
	if (!valid_hhmm(to))
		to = "07:00";
	char args[96] = "";
	if (on)
		snprintf(args, sizeof args, "%s %s %d", from, to, temp);
	if (!strcmp(args, sunset_args) && (sunset_pid || !on))
		return;
	g_strlcpy(sunset_args, args, sizeof sunset_args);
	if (sunset_pid) {
		kill(sunset_pid, SIGTERM); /* its gamma control goes away and the screen returns to normal */
		sunset_pid = 0;
	}
	if (!on)
		return;
	char t[16];
	snprintf(t, sizeof t, "%d", temp);
	/* -d: a 30-minute fade at each end instead of a jump. */
	char *argv[] = { "wlsunset", "-t", t, "-T", "6500", "-s", (char *)from, "-S", (char *)to, "-d", "1800", NULL };
	GError *err = NULL;
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
			   G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &sunset_pid, &err)) {
		g_message("night light: %s", err->message);
		g_error_free(err);
		sunset_pid = 0;
		return;
	}
	g_child_watch_add(sunset_pid, sunset_exited, NULL);
}

void nightlight_stop(void)
{
	if (sunset_pid)
		kill(sunset_pid, SIGTERM);
	sunset_pid = 0;
}

/* ------------------------------------------------------------------- init */

void system_providers_init(void)
{
	battery_refresh();
	struct udev *udev = udev_new();
	if (udev) {
		struct udev_monitor *mon = udev_monitor_new_from_netlink(udev, "udev");
		if (mon) {
			udev_monitor_filter_add_match_subsystem_devtype(mon, "power_supply", NULL);
			udev_monitor_enable_receiving(mon);
			g_unix_fd_add(udev_monitor_get_fd(mon), G_IO_IN, udev_event, mon);
		}
	}
	backlight_find();
	sound_refresh();
	if (shell->system_bus) {
		g_dbus_connection_signal_subscribe(shell->system_bus, "net.connman", NULL, NULL, NULL, NULL,
						   G_DBUS_SIGNAL_FLAGS_NONE, connman_signal, NULL, NULL);
		network_refresh();
		g_bus_watch_name_on_connection(shell->system_bus, "org.bluez", G_BUS_NAME_WATCHER_FLAGS_NONE,
					       bt_appeared, bt_vanished, NULL, NULL);
	}
	drives_init();
	nightlight_apply();
}
