// SPDX-License-Identifier: GPL-3.0-or-later
/* 06 PERFORMANCE, 09 POWER, 14 DATE & TIME, 15 ABOUT. */
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>

#include "settings.h"

GtkWidget *motion_switch_new(GtkWidget *section);

static char *read_file(const char *path)
{
	char *s = NULL;
	if (!g_file_get_contents(path, &s, NULL, NULL))
		return NULL;
	return g_strstrip(s);
}

static long meminfo(const char *key)
{
	char *m = read_file("/proc/meminfo");
	long v = -1;
	char *p = m ? strstr(m, key) : NULL;
	if (p)
		sscanf(p + strlen(key), ": %ld", &v);
	g_free(m);
	return v;
}

/* ============================================================ PERFORMANCE */

static GtkWidget *tier_seg, *tier_detected, *derived[3], *zram_value, *prefetch_sw, *logs_sw, *index_sw, *mitig_sw, *mitig_row;
static GtkWidget *boot_value, *ram_value, *cpu_value;

static void tier_set(const char *id, gpointer d)
{
	(void)d;
	/* GTK/Qt animations follow the tier too: the theme files are rewritten. */
	conf_set("performance", "visual-mode", id, CONF_THEME);
	performance_shown();
}

static gboolean prefetch_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	const char *args[] = { "prefetch", on ? "on" : "off", NULL };
	admin_switch(sw, on, args, on ? "Boot prefetch on: the next boots learn and read ahead"
				      : "Boot prefetch off from the next boot");
	return TRUE;
}

static gboolean logs_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	const char *args[] = { "journal", on ? "disk" : "ram", NULL };
	admin_switch(sw, on, args, on ? "Logs are kept on disk from now on" : "Logs stay in memory from now on");
	return TRUE;
}

static gboolean index_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	const char *args[] = { "file-index", on ? "on" : "off", NULL };
	admin_switch(sw, on, args, on ? "File search index on: refreshed once a day when the computer is idle"
				      : "File search index off: the lens finds recent files only");
	return TRUE;
}

static gboolean mitig_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	if (!on && !confirm("Turn off CPU security mitigations?",
			    "Programs run noticeably faster on 2008-era processors (5–30 % for some work), but a "
			    "malicious program or web page could read memory it should not see (Meltdown, Spectre and "
			    "related flaws). Only do this on a computer that runs software you trust.\n\n"
			    "Takes effect after a restart.", "Turn off")) {
		switch_set_quiet(GTK_WIDGET(sw), TRUE);
		return TRUE;
	}
	const char *args[] = { "mitigations", on ? "on" : "off", NULL };
	admin_switch(sw, on, args, "Restart the computer to apply the change");
	return TRUE;
}

GtkWidget *page_performance(void)
{
	GtkWidget *p = page_new("PERFORMANCE", "How much the desktop animates, and how the system saves memory and disk work.");
	GtkWidget *s = section_new(p, "VISUAL MODE");
	static const char *const ids[] = { "auto", "full", "lite", "still", NULL };
	static const char *const lbl[] = { "AUTO", "FULL", "LITE", "STILL", NULL };
	tier_seg = segmented_new(ids, lbl, strata_visual_mode_name(S.cfg.visual_mode), tier_set, NULL);
	GtkWidget *r = row_new(s, "Visual mode", "AUTO measures this computer at login and picks one.", tier_seg);
	tier_detected = g_object_get_data(G_OBJECT(r), "strata-sub");
	derived[0] = row_value(s, "Animations", "");
	derived[1] = row_value(s, "Depth shading and dimming", "");
	derived[2] = row_value(s, "Window switching", "");
	motion_switch_new(s);

	s = section_new(p, "MEMORY AND DISK");
	zram_value = row_value(s, "Compressed memory (zram)", "");
	prefetch_sw = row_switch(s, "Boot file prefetch", "Reads the files the next boot needs in one sweep (hard disks).",
				 FALSE, prefetch_set, NULL);
	logs_sw = row_switch(s, "Keep logs on disk", "Off: logs live in memory and vanish at shutdown (fewer disk writes).",
			     FALSE, logs_set, NULL);
	index_sw = row_switch(s, "File search index", "Lets the lens find any file; a daily scan reads the disk for a minute at idle priority.",
			      TRUE, index_set, NULL);

	s = section_new(p, "SECURITY AND SPEED");
	mitig_sw = row_switch(s, "CPU security mitigations", NULL, TRUE, mitig_set, NULL);
	mitig_row = gtk_widget_get_parent(mitig_sw);
	row_set_sub(mitig_row, "Turning this off is faster on 2008-era CPUs but unsafe. Needs a restart.");

	s = section_new(p, "THIS COMPUTER NOW");
	boot_value = row_value(s, "Last boot", "");
	ram_value = row_value(s, "Memory in use", "");
	cpu_value = row_value(s, "Processor load", "");
	return p;
}

void performance_shown(void)
{
	segmented_set(tier_seg, strata_visual_mode_name(S.cfg.visual_mode));
	/* What the compositor detected: "visual tier: lite (auto: ...)". */
	const char *ctl[] = { "strata-ctl", "state", NULL };
	char *st = run_capture(ctl, NULL), *tier = NULL, *reason = NULL;
	char *line = st ? strstr(st, "visual tier: ") : NULL;
	if (line) {
		line += 13;
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		char *paren = strchr(line, '(');
		tier = g_strndup(line, paren ? (gsize)(paren - line - 1) : strlen(line));
		reason = paren ? g_strndup(paren + 1, strlen(paren + 1) - (g_str_has_suffix(paren, ")") ? 1 : 0)) : NULL;
	}
	char *up = tier ? g_ascii_strup(tier, -1) : NULL;
	char *det = g_strdup_printf("Now: %s%s%s", up ? up : "unknown (compositor not running)", reason ? " — " : "",
				    reason ? reason : "");
	gtk_label_set_text(GTK_LABEL(tier_detected), det);
	gtk_widget_set_no_show_all(tier_detected, FALSE);
	gtk_widget_show(tier_detected);
	gboolean still = S.cfg.reduce_motion || (tier && !strcmp(tier, "still"));
	gboolean lite = tier && !strcmp(tier, "lite");
	gtk_label_set_text(GTK_LABEL(derived[0]), still ? "none" : lite ? "short (90 ms at most)" : "full (up to 220 ms)");
	gtk_label_set_text(GTK_LABEL(derived[1]), still || lite ? "off" : "on");
	gtk_label_set_text(GTK_LABEL(derived[2]), still ? "list only" : "live raise");
	g_free(det); g_free(up); g_free(tier); g_free(reason); g_free(st);

	/* zram: size, algorithm, compression ratio. */
	char *size = read_file("/sys/block/zram0/disksize"), *alg = read_file("/sys/block/zram0/comp_algorithm");
	char *mm = read_file("/sys/block/zram0/mm_stat");
	if (size && atoll(size) > 0) {
		char a[32] = "?";
		const char *b = alg ? strchr(alg, '[') : NULL;
		if (b)
			sscanf(b + 1, "%31[^]]", a);
		unsigned long long orig = 0, compr = 0;
		if (mm)
			sscanf(mm, "%llu %llu", &orig, &compr);
		char *v = compr > 0 ? g_strdup_printf("%.1f GB · %s · %.1f× (%llu MB in use)", atoll(size) / 1e9, a,
						      (double)orig / (double)compr, orig >> 20)
				    : g_strdup_printf("%.1f GB · %s · unused", atoll(size) / 1e9, a);
		gtk_label_set_text(GTK_LABEL(zram_value), v);
		g_free(v);
	} else
		gtk_label_set_text(GTK_LABEL(zram_value), "off");
	g_free(size); g_free(alg); g_free(mm);

	const char *en[] = { "systemctl", "is-enabled", "strata-prefetch.service", NULL };
	int status = 1;
	g_free(run_capture(en, &status));
	switch_set_quiet(prefetch_sw, status == 0);
	switch_set_quiet(logs_sw, g_file_test("/etc/systemd/journald.conf.d/95-strata-storage.conf", G_FILE_TEST_EXISTS));
	const char *ix[] = { "systemctl", "is-enabled", "plocate-updatedb.timer", NULL };
	int ist = 1;
	g_free(run_capture(ix, &ist));
	switch_set_quiet(index_sw, ist == 0);
	gtk_widget_set_sensitive(index_sw, g_file_test("/usr/bin/plocate", G_FILE_TEST_EXISTS));

	char *cmdline = read_file("/proc/cmdline");
	gboolean off_now = cmdline && strstr(cmdline, "mitigations=off");
	gboolean off_next = g_file_test("/etc/default/grub.d/91-strata-mitigations.cfg", G_FILE_TEST_EXISTS);
	switch_set_quiet(mitig_sw, !off_next);
	row_set_sub(mitig_row, off_now != off_next ? "Changes at the next restart."
				: off_now ? "Off: faster, but programs can read memory they should not. Needs a restart to change."
					  : "Turning this off is faster on 2008-era CPUs but unsafe. Needs a restart.");
	g_free(cmdline);

	const char *an[] = { "systemd-analyze", "time", NULL };
	char *t = run_capture(an, NULL);
	char *eq = t ? strstr(t, "= ") : NULL;
	if (eq) {
		char *nl = strchr(eq, '\n');
		if (nl)
			*nl = '\0';
		gtk_label_set_text(GTK_LABEL(boot_value), eq + 2);
	} else
		gtk_label_set_text(GTK_LABEL(boot_value), "—");
	g_free(t);
	long total = meminfo("MemTotal"), avail = meminfo("MemAvailable");
	char *mv = g_strdup_printf("%ld MB of %ld MB", (total - avail) / 1024, total / 1024);
	gtk_label_set_text(GTK_LABEL(ram_value), mv);
	g_free(mv);
	char *la = read_file("/proc/loadavg");
	double l1 = la ? g_ascii_strtod(la, NULL) : 0;
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	char *cv = g_strdup_printf("%.0f %% (%ld core%s, 1-minute average)", 100.0 * l1 / (cpus > 0 ? cpus : 1), cpus,
				   cpus == 1 ? "" : "s");
	gtk_label_set_text(GTK_LABEL(cpu_value), cv);
	g_free(cv);
	g_free(la);
}

/* ================================================================== POWER */

static GtkWidget *bat_value, *bat_health, *lock_combo, *lid_combo, *key_combo;
static gboolean power_loading;

static void lock_set(GtkComboBox *cb, gpointer d)
{
	(void)d;
	const char *id = gtk_combo_box_get_active_id(cb);
	if (id && !power_loading)
		conf_set("session", "lock-after", id, 0); /* the shell follows the file */
}

static void power_done(int status, const char *out, gpointer d)
{
	(void)d;
	if (status == 0) {
		toast("Saved");
		return;
	}
	char *l = last_line(out);
	toast("Not changed: %s", status == 126 || status == 127 ? "an administrator password is needed" : l ? l : "failed");
	g_free(l);
	power_shown();
}

static void logind_set(GtkComboBox *cb, gpointer d)
{
	(void)cb; (void)d;
	if (power_loading)
		return;
	const char *lid = gtk_combo_box_get_active_id(GTK_COMBO_BOX(lid_combo));
	const char *key = gtk_combo_box_get_active_id(GTK_COMBO_BOX(key_combo));
	if (!lid || !key)
		return;
	const char *args[] = { "power", lid, key, NULL };
	admin_run(args, NULL, NULL, power_done, NULL);
}

static char *logind_value(const char *key, const char *fallback)
{
	char *f = read_file("/etc/systemd/logind.conf.d/90-strata.conf");
	char *v = NULL, *p = f ? strstr(f, key) : NULL;
	if (p && p[strlen(key)] == '=') {
		p += strlen(key) + 1;
		v = g_strndup(p, strcspn(p, "\n"));
	}
	g_free(f);
	return v ? v : g_strdup(fallback);
}

GtkWidget *page_power(void)
{
	GtkWidget *p = page_new("POWER", NULL);
	GtkWidget *s = section_new(p, "BATTERY");
	bat_value = row_value(s, "Charge", "");
	bat_health = row_value(s, "Capacity left (wear)", "");
	s = section_new(p, "LOCKING");
	static const char *const lids[] = { "1", "2", "5", "10", "15", "30", "0", NULL };
	static const char *const lidl[] = { "1 minute", "2 minutes", "5 minutes", "10 minutes", "15 minutes", "30 minutes",
					    "never", NULL };
	lock_combo = row_combo(s, "Lock the screen after", "Without keyboard or mouse use. Playing video holds it back.",
			       lids, lidl, conf_get("session", "lock-after", "10"), lock_set, NULL);
	note_new(s, "The screen always locks before the computer sleeps.");
	s = section_new(p, "BUTTONS AND LID");
	static const char *const acts[] = { "suspend", "lock", "ignore", "poweroff", NULL };
	static const char *const actl[] = { "sleep", "lock the screen", "do nothing", "shut down", NULL };
	lid_combo = row_combo(s, "When the lid is closed", "Laptops; also with the charger plugged in.", acts, actl, NULL,
			      logind_set, NULL);
	static const char *const keys[] = { "poweroff", "suspend", "lock", "ignore", NULL };
	static const char *const keyl[] = { "shut down", "sleep", "lock the screen", "do nothing", NULL };
	key_combo = row_combo(s, "Power button", NULL, keys, keyl, NULL, logind_set, NULL);
	return p;
}

void power_shown(void)
{
	power_loading = TRUE;
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(lock_combo), conf_get("session", "lock-after", "10"));
	char *lid = logind_value("HandleLidSwitch", "suspend"), *key = logind_value("HandlePowerKey", "poweroff");
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(lid_combo), lid);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(key_combo), key);
	g_free(lid);
	g_free(key);
	power_loading = FALSE;

	/* The first battery in sysfs. */
	gboolean found = FALSE;
	DIR *d = opendir("/sys/class/power_supply");
	struct dirent *e;
	while (d && (e = readdir(d)) && !found) {
		char *base = g_build_filename("/sys/class/power_supply", e->d_name, NULL), *tp = g_build_filename(base, "type", NULL);
		char *type = read_file(tp);
		if (type && !strcmp(type, "Battery")) {
			found = TRUE;
			char *cp = g_build_filename(base, "capacity", NULL), *sp = g_build_filename(base, "status", NULL);
			char *cap = read_file(cp), *stat = read_file(sp);
			char *v = g_strdup_printf("%s %% · %s", cap ? cap : "?", stat ? stat : "?");
			gtk_label_set_text(GTK_LABEL(bat_value), v);
			g_free(v);
			const char *full_n[] = { "energy_full", "charge_full" }, *design_n[] = { "energy_full_design", "charge_full_design" };
			char *health = NULL;
			for (int i = 0; i < 2 && !health; i++) {
				char *fp = g_build_filename(base, full_n[i], NULL), *dp = g_build_filename(base, design_n[i], NULL);
				char *f = read_file(fp), *ds = read_file(dp);
				if (f && ds && atoll(ds) > 0)
					health = g_strdup_printf("%.0f %% of new", 100.0 * (double)atoll(f) / (double)atoll(ds));
				g_free(fp); g_free(dp); g_free(f); g_free(ds);
			}
			gtk_label_set_text(GTK_LABEL(bat_health), health ? health : "—");
			g_free(health); g_free(cp); g_free(sp); g_free(cap); g_free(stat);
		}
		g_free(type); g_free(tp); g_free(base);
	}
	if (d)
		closedir(d);
	if (!found) {
		gtk_label_set_text(GTK_LABEL(bat_value), "no battery");
		gtk_label_set_text(GTK_LABEL(bat_health), "—");
	}
}

/* ============================================================ DATE & TIME */

static GtkWidget *now_value, *tz_combo, *auto_sw, *set_button, *fmt_combo;
static gboolean dt_loading;
static guint dt_timer;

static void dt_call_done(GObject *src, GAsyncResult *res, gpointer d)
{
	GError *e = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &e);
	if (v) {
		g_variant_unref(v);
		if (d)
			toast("%s", (const char *)d);
	} else {
		toast("Not changed: %s", e->message);
		g_error_free(e);
	}
	datetime_shown();
}

static void tz_set(GtkComboBox *cb, gpointer d)
{
	(void)d;
	if (dt_loading || !S.system_bus)
		return;
	const char *tz = gtk_combo_box_get_active_id(cb);
	if (!tz)
		return;
	/* timedated asks polkit (interactive: our agent shows the card). */
	g_dbus_connection_call(S.system_bus, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
			       "org.freedesktop.timedate1", "SetTimezone", g_variant_new("(sb)", tz, TRUE), NULL,
			       G_DBUS_CALL_FLAGS_ALLOW_INTERACTIVE_AUTHORIZATION, 120000, NULL, dt_call_done, "Time zone changed");
}

static gboolean auto_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw) || !S.system_bus)
		return FALSE;
	/* ConnMan keeps the clock: TimeUpdates auto = NTP. */
	g_dbus_connection_call(S.system_bus, "net.connman", "/", "net.connman.Clock", "SetProperty",
			       g_variant_new("(sv)", "TimeUpdates", g_variant_new_string(on ? "auto" : "manual")), NULL,
			       G_DBUS_CALL_FLAGS_NONE, 5000, NULL, dt_call_done, NULL);
	gtk_widget_set_sensitive(set_button, !on);
	return FALSE;
}

static void set_time_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	GDateTime *now = g_date_time_new_now_local();
	char *date = g_date_time_format(now, "%Y-%m-%d"), *time = g_date_time_format(now, "%H:%M");
	const char *labels[] = { "Date (YYYY-MM-DD)", "Time (HH:MM, 24 h)" };
	const char *init[] = { date, time };
	char *vals[2] = { NULL, NULL };
	if (form_dialog("Set date and time", NULL, "Set", 2, labels, NULL, init, vals)) {
		int Y, M, D, h, m;
		if (sscanf(vals[0], "%d-%d-%d", &Y, &M, &D) == 3 && sscanf(vals[1], "%d:%d", &h, &m) == 2) {
			GDateTime *t = g_date_time_new_local(Y, M, D, h, m, 0);
			if (t) {
				g_dbus_connection_call(S.system_bus, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
						       "org.freedesktop.timedate1", "SetTime",
						       g_variant_new("(xbb)", g_date_time_to_unix(t) * G_USEC_PER_SEC, FALSE, TRUE),
						       NULL, G_DBUS_CALL_FLAGS_ALLOW_INTERACTIVE_AUTHORIZATION, 120000, NULL,
						       dt_call_done, "Clock set");
				g_date_time_unref(t);
			} else
				toast("That date does not exist");
		} else
			toast("Write the date as 2026-12-08 and the time as 14:32");
	}
	g_free(vals[0]); g_free(vals[1]); g_free(date); g_free(time);
	g_date_time_unref(now);
}

static void fmt_set(GtkComboBox *cb, gpointer d)
{
	(void)d;
	const char *id = gtk_combo_box_get_active_id(cb);
	if (!dt_loading && id)
		conf_set("clock", "format", id, 0);
	datetime_shown();
}

static gboolean dt_tick(gpointer d)
{
	(void)d;
	GDateTime *now = g_date_time_new_now_local();
	char *s = g_date_time_format(now, strata_clock_12h(&S.cfg) ? "%A %-d %B %Y   %-I:%M:%S %p   %Z (UTC%:z)"
								  : "%A %-d %B %Y   %H:%M:%S   %Z (UTC%:z)");
	gtk_label_set_text(GTK_LABEL(now_value), s);
	g_free(s);
	g_date_time_unref(now);
	if (!gtk_widget_get_mapped(now_value)) {
		dt_timer = 0;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

GtkWidget *page_datetime(void)
{
	GtkWidget *p = page_new("DATE & TIME", NULL);
	GtkWidget *s = section_new(p, "NOW");
	now_value = row_value(s, "Date and time", "");
	s = section_new(p, "SETTINGS");
	tz_combo = gtk_combo_box_text_new_with_entry();
	gtk_widget_set_size_request(tz_combo, 260, -1);
	g_signal_connect(tz_combo, "changed", G_CALLBACK(tz_set), NULL);
	GtkEntry *entry = GTK_ENTRY(gtk_bin_get_child(GTK_BIN(tz_combo)));
	GtkEntryCompletion *comp = gtk_entry_completion_new();
	gtk_entry_completion_set_model(comp, gtk_combo_box_get_model(GTK_COMBO_BOX(tz_combo)));
	gtk_entry_completion_set_text_column(comp, 0);
	gtk_entry_completion_set_minimum_key_length(comp, 2);
	gtk_entry_set_completion(entry, comp);
	row_new(s, "Time zone", "Type a city: Europe/Budapest, America/Sao_Paulo…", tz_combo);
	auto_sw = row_switch(s, "Set the time automatically", "From time servers on the internet (NTP), through ConnMan.",
			     TRUE, auto_set, NULL);
	set_button = row_button(s, "Set the time by hand", "Only when automatic time is off.", "Set…",
				set_time_clicked, NULL);
	static const char *const ids[] = { "auto", "24h", "12h", NULL };
	static const char *const lbl[] = { "as the language does", "24 hours (14:32)", "12 hours (2:32 PM)", NULL };
	fmt_combo = row_combo(s, "Clock format", NULL, ids, lbl, conf_get("clock", "format", "auto"), fmt_set, NULL);
	return p;
}

void datetime_shown(void)
{
	dt_loading = TRUE;
	if (!dt_timer)
		dt_timer = g_timeout_add_seconds(1, dt_tick, NULL);
	dt_tick(NULL);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(fmt_combo), conf_get("clock", "format", "auto"));
	if (S.system_bus) {
		GtkTreeModel *m = gtk_combo_box_get_model(GTK_COMBO_BOX(tz_combo));
		if (gtk_tree_model_iter_n_children(m, NULL) == 0) {
			GVariant *v = g_dbus_connection_call_sync(S.system_bus, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
								  "org.freedesktop.timedate1", "ListTimezones", NULL,
								  G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
			if (v) {
				GVariantIter *it;
				const char *tz;
				g_variant_get(v, "(as)", &it);
				while (g_variant_iter_next(it, "&s", &tz))
					gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(tz_combo), tz, tz);
				g_variant_iter_free(it);
				g_variant_unref(v);
			}
		}
		GVariant *v = g_dbus_connection_call_sync(S.system_bus, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
							  "org.freedesktop.DBus.Properties", "Get",
							  g_variant_new("(ss)", "org.freedesktop.timedate1", "Timezone"),
							  G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL);
		if (v) {
			GVariant *inner;
			g_variant_get(v, "(v)", &inner);
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(tz_combo), g_variant_get_string(inner, NULL));
			g_variant_unref(inner);
			g_variant_unref(v);
		}
		v = g_dbus_connection_call_sync(S.system_bus, "net.connman", "/", "net.connman.Clock", "GetProperties", NULL,
						G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
		if (v) {
			GVariant *props;
			const char *tu = "auto";
			g_variant_get(v, "(@a{sv})", &props);
			g_variant_lookup(props, "TimeUpdates", "&s", &tu);
			switch_set_quiet(auto_sw, !strcmp(tu, "auto"));
			gtk_widget_set_sensitive(set_button, strcmp(tu, "auto") != 0);
			g_variant_unref(props);
			g_variant_unref(v);
		} else {
			gtk_widget_set_sensitive(auto_sw, FALSE);
			gtk_widget_set_sensitive(set_button, TRUE);
		}
	}
	dt_loading = FALSE;
}

/* ================================================================== ABOUT */

static GtkWidget *about_vals[11];

static void copy_report(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	static const char *const names[] = { "System", "Based on", "Kernel", "Processor", "Memory", "Graphics",
					     "Renderer", "Disk", "Session", "Computer name", "Boot mode" };
	GString *r = g_string_new("STRATA system report\n");
	for (int i = 0; i < 11; i++)
		g_string_append_printf(r, "%s: %s\n", names[i], gtk_label_get_text(GTK_LABEL(about_vals[i])));
	gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), r->str, -1);
	g_string_free(r, TRUE);
	toast("System report copied: paste it into a bug report or a forum post");
}

GtkWidget *page_about(void)
{
	GtkWidget *p = page_new("ABOUT", NULL);
	GtkWidget *s = section_new(p, "SOFTWARE");
	about_vals[0] = row_value(s, "System", "");
	about_vals[1] = row_value(s, "Based on", "");
	about_vals[2] = row_value(s, "Kernel", "");
	about_vals[8] = row_value(s, "Session", "");
	s = section_new(p, "HARDWARE");
	about_vals[3] = row_value(s, "Processor", "");
	about_vals[4] = row_value(s, "Memory", "");
	about_vals[5] = row_value(s, "Graphics", "");
	about_vals[6] = row_value(s, "Renderer", "");
	about_vals[7] = row_value(s, "Disk", "");
	about_vals[9] = row_value(s, "Computer name", "");
	about_vals[10] = row_value(s, "Boot mode", "");
	s = section_new(p, "REPORT");
	row_button(s, "System report", "Copies the lines above, for asking for help.", "Copy", copy_report, NULL);
	note_new(s, "STRATA is free software under the GNU GPL 3.0 or later, built on Debian. Every program's licence "
		    "is in /usr/share/doc/<program>/copyright.");
	return p;
}

static char *os_field(const char *key)
{
	char *f = read_file("/etc/os-release");
	if (!f)
		f = read_file("/usr/lib/os-release");
	char *v = NULL;
	char **lines = f ? g_strsplit(f, "\n", 0) : NULL;
	for (int i = 0; lines && lines[i] && !v; i++)
		if (g_str_has_prefix(lines[i], key) && lines[i][strlen(key)] == '=') {
			v = g_strdup(lines[i] + strlen(key) + 1);
			g_strdelimit(v, "\"", ' ');
			g_strstrip(v);
		}
	g_strfreev(lines);
	g_free(f);
	return v;
}

void about_shown(void)
{
	char *pretty = os_field("PRETTY_NAME"), *debian = read_file("/etc/debian_version");
	gtk_label_set_text(GTK_LABEL(about_vals[0]), pretty ? pretty : "STRATA");
	char *deb = g_strdup_printf("Debian %s", debian ? debian : "13");
	gtk_label_set_text(GTK_LABEL(about_vals[1]), deb);
	g_free(deb); g_free(pretty); g_free(debian);
	struct utsname u;
	uname(&u);
	char *k = g_strdup_printf("Linux %s (%s)", u.release, u.machine);
	gtk_label_set_text(GTK_LABEL(about_vals[2]), k);
	g_free(k);
	gtk_label_set_text(GTK_LABEL(about_vals[9]), u.nodename);

	char *cpu = read_file("/proc/cpuinfo"), *model = NULL;
	char *mp = cpu ? strstr(cpu, "model name") : NULL;
	if (mp && (mp = strchr(mp, ':')))
		model = g_strndup(mp + 2, strcspn(mp + 2, "\n"));
	char *c = g_strdup_printf("%s · %ld core%s", model ? model : "?", sysconf(_SC_NPROCESSORS_ONLN),
				  sysconf(_SC_NPROCESSORS_ONLN) == 1 ? "" : "s");
	gtk_label_set_text(GTK_LABEL(about_vals[3]), c);
	g_free(c); g_free(model); g_free(cpu);
	char *m = g_strdup_printf("%.1f GB", meminfo("MemTotal") / 1048576.0);
	gtk_label_set_text(GTK_LABEL(about_vals[4]), m);
	g_free(m);

	const char *lspci[] = { "lspci", "-mm", NULL };
	char *pci = run_capture(lspci, NULL), *gpu = NULL;
	char **lines = pci ? g_strsplit(pci, "\n", 0) : NULL;
	for (int i = 0; lines && lines[i] && !gpu; i++)
		if (strstr(lines[i], "\"VGA compatible controller\"") || strstr(lines[i], "\"Display controller\"")) {
			/* slot "class" "vendor" "device" ... */
			char **f = g_strsplit(lines[i], "\"", 0);
			if (g_strv_length(f) >= 7)
				gpu = g_strdup_printf("%s %s", f[3], f[5]);
			g_strfreev(f);
		}
	g_strfreev(lines);
	g_free(pci);
	gtk_label_set_text(GTK_LABEL(about_vals[5]), gpu ? gpu : "—");
	g_free(gpu);

	const char *ctl[] = { "strata-ctl", "state", NULL };
	char *st = run_capture(ctl, NULL);
	char *vt = st ? strstr(st, "visual tier: ") : NULL;
	if (vt) {
		vt += 13;
		vt[strcspn(vt, "\n")] = '\0';
		char *r = g_strdup_printf("visual mode %s", vt);
		gtk_label_set_text(GTK_LABEL(about_vals[6]), r);
		g_free(r);
	} else
		gtk_label_set_text(GTK_LABEL(about_vals[6]), "—");
	g_free(st);

	struct statvfs fs;
	if (statvfs("/", &fs) == 0) {
		double total = (double)fs.f_blocks * fs.f_frsize / 1e9, avail = (double)fs.f_bavail * fs.f_frsize / 1e9;
		char *dv = g_strdup_printf("%.1f GB free of %.1f GB", avail, total);
		gtk_label_set_text(GTK_LABEL(about_vals[7]), dv);
		g_free(dv);
	}
	const char *wl = g_getenv("WAYLAND_DISPLAY");
	char *sess = g_strdup_printf("Cross-Section (strata-wm %s) on Wayland%s", STRATA_VERSION, wl ? "" : " (not running)");
	gtk_label_set_text(GTK_LABEL(about_vals[8]), sess);
	g_free(sess);
	gtk_label_set_text(GTK_LABEL(about_vals[10]),
			   g_file_test("/sys/firmware/efi", G_FILE_TEST_IS_DIR) ? "UEFI" : "BIOS (legacy)");
}
