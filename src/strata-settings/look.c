// SPDX-License-Identifier: GPL-3.0-or-later
/* 05 APPEARANCE and 08 ACCESSIBILITY: both write [appearance] keys that
 * strata-themegen turns into GTK, Qt and terminal themes. */
#include <dirent.h>
#include <signal.h>
#include <string.h>

#include "settings.h"

static GtkWidget *theme_combo, *accent_seg, *text_scale[2], *cursor_combo[2], *hc_switch, *motion_switch[2];
static GtkWidget *reader_row, *reader_switch, *reader_install;
static guint text_timer, theme_timer;

static gboolean reload_later(gpointer d)
{
	(void)d;
	theme_timer = 0;
	settings_reload_theme();
	return G_SOURCE_REMOVE;
}

/* strata-themegen runs asynchronously: re-colour this window once it wrote
 * the GTK files. */
static void theme_changed(void)
{
	if (theme_timer)
		g_source_remove(theme_timer);
	theme_timer = g_timeout_add(700, reload_later, NULL);
}

/* ----------------------------------------------------------- appearance */

static void theme_set(GtkComboBox *cb, gpointer d)
{
	(void)d;
	const char *id = gtk_combo_box_get_active_id(cb);
	if (!id || !strcmp(id, S.cfg.theme))
		return;
	conf_set("appearance", "theme", id, CONF_THEME);
	conf_set("appearance", "theme-before-hc", "", 0);
	theme_changed();
	if (hc_switch)
		switch_set_quiet(hc_switch, !strcmp(id, "basalt-hc"));
}

static void accent_set(const char *id, gpointer d)
{
	(void)d;
	conf_set("appearance", "accent", !strcmp(id, "default") ? "" : id, CONF_THEME);
	theme_changed();
}

static gboolean text_apply(gpointer d)
{
	GtkRange *r = d;
	text_timer = 0;
	char v[16];
	g_ascii_formatd(v, sizeof v, "%.2f", gtk_range_get_value(r));
	conf_set("appearance", "text-scale", v, CONF_THEME);
	for (int i = 0; i < 2; i++)
		if (text_scale[i] && GTK_RANGE(text_scale[i]) != r) {
			g_signal_handlers_block_matched(text_scale[i], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, NULL);
			gtk_range_set_value(GTK_RANGE(text_scale[i]), gtk_range_get_value(r));
			g_signal_handlers_unblock_matched(text_scale[i], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, NULL);
		}
	theme_changed();
	return G_SOURCE_REMOVE;
}

static void text_set(GtkRange *r, gpointer d)
{
	(void)d;
	/* Apply when the slider rests: re-theming every step would be slow. */
	if (text_timer)
		g_source_remove(text_timer);
	text_timer = g_timeout_add(500, text_apply, r);
}

static void cursor_set(GtkComboBox *cb, gpointer d)
{
	(void)d;
	const char *id = gtk_combo_box_get_active_id(cb);
	if (!id || !strcmp(id, conf_get("appearance", "cursor-size", "24")))
		return;
	conf_set("appearance", "cursor-size", id, CONF_THEME);
	for (int i = 0; i < 2; i++)
		if (cursor_combo[i] && GTK_COMBO_BOX(cursor_combo[i]) != cb) {
			g_signal_handlers_block_matched(cursor_combo[i], G_SIGNAL_MATCH_FUNC, 0, 0, NULL, cursor_set, NULL);
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(cursor_combo[i]), id);
			g_signal_handlers_unblock_matched(cursor_combo[i], G_SIGNAL_MATCH_FUNC, 0, 0, NULL, cursor_set, NULL);
		}
}

static const char *const cursor_ids[] = { "24", "32", "48", "64", "96", NULL };
static const char *const cursor_labels[] = { "normal (24 px)", "large (32 px)", "larger (48 px)", "huge (64 px)",
					     "largest (96 px)", NULL };

GtkWidget *page_appearance(void)
{
	GtkWidget *p = page_new("APPEARANCE", "Colours and text size for the desktop and for GTK, Qt and terminal programs.");
	GtkWidget *s = section_new(p, "THEME");

	/* Themes: every *.theme in the data directories. */
	GPtrArray *ids = g_ptr_array_new_with_free_func(g_free), *names = g_ptr_array_new_with_free_func(g_free);
	for (const char *const *d = strata_data_dirs(); *d; d++) {
		char *dir = g_build_filename(*d, "themes", NULL);
		DIR *dh = opendir(dir);
		struct dirent *e;
		while (dh && (e = readdir(dh))) {
			if (!g_str_has_suffix(e->d_name, ".theme"))
				continue;
			char *id = g_strndup(e->d_name, strlen(e->d_name) - 6);
			gboolean dup = FALSE;
			for (guint i = 0; i < ids->len; i++)
				dup |= !strcmp(ids->pdata[i], id);
			struct strata_theme t;
			char err[128];
			if (!dup && strata_theme_load(&t, id, NULL, err, sizeof err) == 0) {
				g_ptr_array_add(ids, id);
				g_ptr_array_add(names, g_strdup(t.name));
				strata_theme_finish(&t);
			} else
				g_free(id);
		}
		if (dh)
			closedir(dh);
		g_free(dir);
	}
	g_ptr_array_add(ids, NULL);
	g_ptr_array_add(names, NULL);
	theme_combo = row_combo(s, "Theme", "Basalt is dark, Chalk is light, Basalt High Contrast is for low vision.",
				(const char *const *)ids->pdata, (const char *const *)names->pdata, S.cfg.theme, theme_set,
				NULL);
	g_ptr_array_free(ids, TRUE);
	g_ptr_array_free(names, TRUE);

	static const char *const acc[] = { "default", "signal", "ember", "ion", "moss", "flare", NULL };
	static const char *const accl[] = { "theme", "signal", "ember", "ion", "moss", "flare", NULL };
	accent_seg = segmented_new(acc, accl, S.cfg.accent[0] ? S.cfg.accent : "default", accent_set, NULL);
	row_new(s, "Accent colour", "Marks where you are: the selection, the focused window, the current level.",
		accent_seg);

	s = section_new(p, "TEXT AND POINTER");
	text_scale[0] = row_scale(s, "Text size", "Every text on the desktop and in programs; the Spine widens with it.",
				  0.75, 2.0, 0.05, S.cfg.text_scale, text_set, NULL);
	cursor_combo[0] = row_combo(s, "Pointer size", NULL, cursor_ids, cursor_labels,
				    conf_get("appearance", "cursor-size", "24"), cursor_set, NULL);
	note_new(s, "Programs that are already open take a new text size when they start again.");
	return p;
}

void appearance_shown(void)
{
	g_signal_handlers_block_matched(theme_combo, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, theme_set, NULL);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(theme_combo), S.cfg.theme);
	g_signal_handlers_unblock_matched(theme_combo, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, theme_set, NULL);
	segmented_set(accent_seg, S.cfg.accent[0] ? S.cfg.accent : "default");
}

/* -------------------------------------------------------- accessibility */

static gboolean hc_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	gboolean hc = !strcmp(S.cfg.theme, "basalt-hc");
	if (on && !hc) {
		conf_set("appearance", "theme-before-hc", S.cfg.theme, 0);
		conf_set("appearance", "theme", "basalt-hc", CONF_THEME);
	} else if (!on && hc) {
		char *prev = g_strdup(conf_get("appearance", "theme-before-hc", "basalt"));
		conf_set("appearance", "theme", *prev ? prev : "basalt", CONF_THEME);
		conf_set("appearance", "theme-before-hc", "", 0);
		g_free(prev);
	}
	theme_changed();
	return FALSE;
}

static gboolean motion_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	conf_set("performance", "reduce-motion", on ? "true" : "false", CONF_THEME);
	for (int i = 0; i < 2; i++)
		if (motion_switch[i] && GTK_SWITCH(motion_switch[i]) != sw)
			switch_set_quiet(motion_switch[i], on);
	return FALSE;
}

static GtkWidget *sticky_switch, *slow_switch, *slow_delay;

static gboolean sticky_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	conf_set("accessibility", "sticky-keys", on ? "true" : "false", CONF_RELOAD);
	return FALSE;
}

static gboolean slow_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	conf_set("accessibility", "slow-keys", on ? "true" : "false", CONF_RELOAD);
	gtk_widget_set_sensitive(slow_delay, on);
	return FALSE;
}

static guint slow_timer;

static gboolean slow_delay_apply(gpointer r)
{
	slow_timer = 0;
	char v[16];
	snprintf(v, sizeof v, "%d", (int)(gtk_range_get_value(GTK_RANGE(r)) + 0.5));
	conf_set("accessibility", "slow-keys-delay", v, CONF_RELOAD);
	return G_SOURCE_REMOVE;
}

static void slow_delay_set(GtkRange *r, gpointer d)
{
	(void)d;
	if (slow_timer) /* save when the slider rests, not on every step */
		g_source_remove(slow_timer);
	slow_timer = g_timeout_add(500, slow_delay_apply, r);
}

static gboolean reader_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	/* The shell starts Orca at login when this is on. */
	conf_set("accessibility", "screen-reader", on ? "true" : "false", 0);
	if (on) {
		const char *argv[] = { "orca", NULL };
		spawn_detached(argv);
	} else {
		const char *argv[] = { "pkill", "-x", "orca", NULL };
		spawn_detached(argv);
	}
	return FALSE;
}

static void reader_installed(gboolean ok, gpointer d)
{
	(void)d;
	if (ok)
		access_shown();
}

static void reader_install_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	static const char *const pk[] = { "orca", NULL };
	install_packages("Screen reader", pk, reader_installed, NULL);
}

GtkWidget *page_access(void)
{
	GtkWidget *p = page_new("ACCESSIBILITY", "Everything the desktop does can be done with the keyboard alone; Super+/ shows every shortcut.");
	GtkWidget *s = section_new(p, "SEEING");
	hc_switch = row_switch(s, "High contrast", "Black, white and strong colours; text contrast at least 7:1. Super+Alt+C.",
			       !strcmp(S.cfg.theme, "basalt-hc"), hc_set, NULL);
	text_scale[1] = row_scale(s, "Text size", "Super+Alt+= and Super+Alt+− change it from anywhere.", 0.75, 2.0,
				  0.05, S.cfg.text_scale, text_set, NULL);
	cursor_combo[1] = row_combo(s, "Pointer size", NULL, cursor_ids, cursor_labels,
				    conf_get("appearance", "cursor-size", "24"), cursor_set, NULL);
	reader_switch = gtk_switch_new();
	g_signal_connect(reader_switch, "state-set", G_CALLBACK(reader_set), NULL);
	reader_install = gtk_button_new_with_label("Install");
	g_signal_connect(reader_install, "clicked", G_CALLBACK(reader_install_clicked), NULL);
	GtkWidget *both = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_pack_start(GTK_BOX(both), reader_install, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(both), reader_switch, FALSE, FALSE, 0);
	reader_row = row_new(s, "Screen reader (Orca)", "Reads programs aloud. Super+Alt+S turns it on and off.", both);

	s = section_new(p, "TYPING");
	sticky_switch = row_switch(s, "Sticky keys", "Tap Shift, Ctrl or Alt, then the key, instead of holding both. "
				   "Pressing Shift five times turns this on or off.",
				   strata_parse_bool(conf_get("accessibility", "sticky-keys", "false"), false), sticky_set, NULL);
	bool slow = strata_parse_bool(conf_get("accessibility", "slow-keys", "false"), false);
	slow_switch = row_switch(s, "Slow keys", "A key counts only when held for a moment, so brushed keys type nothing.",
				 slow, slow_set, NULL);
	slow_delay = row_scale(s, "Hold for (ms)", NULL, 100, 1500, 50,
			       strata_parse_int(conf_get("accessibility", "slow-keys-delay", "300"), 300, 100, 1500),
			       slow_delay_set, NULL);
	gtk_widget_set_sensitive(slow_delay, slow);

	s = section_new(p, "MOTION");
	motion_switch[1] = row_switch(s, "Reduce motion", "No animations anywhere, whatever the visual mode. Super+Alt+M.",
				      S.cfg.reduce_motion, motion_set, NULL);
	return p;
}

void access_shown(void)
{
	switch_set_quiet(hc_switch, !strcmp(S.cfg.theme, "basalt-hc"));
	gboolean have = program_exists("orca");
	gtk_widget_set_visible(reader_install, !have);
	gtk_widget_set_visible(reader_switch, have);
	gtk_widget_set_no_show_all(reader_install, TRUE);
	gtk_widget_set_no_show_all(reader_switch, TRUE);
	row_set_sub(reader_row, have ? "Reads programs aloud. Super+Alt+S turns it on and off."
				     : "Not installed (about 60 MB with its voices).");
	if (have)
		switch_set_quiet(reader_switch, strata_parse_bool(conf_get("accessibility", "screen-reader", "false"), false));
	switch_set_quiet(motion_switch[1], S.cfg.reduce_motion);
	/* Five Shift taps change sticky keys behind Settings' back. */
	switch_set_quiet(sticky_switch, strata_parse_bool(conf_get("accessibility", "sticky-keys", "false"), false));
	switch_set_quiet(slow_switch, strata_parse_bool(conf_get("accessibility", "slow-keys", "false"), false));
}

/* The performance page shares the reduce-motion switch logic. */
GtkWidget *motion_switch_new(GtkWidget *section)
{
	motion_switch[0] = row_switch(section, "Reduce motion", "Turns off every animation; the visual mode still decides shading.",
				      S.cfg.reduce_motion, motion_set, NULL);
	return motion_switch[0];
}
