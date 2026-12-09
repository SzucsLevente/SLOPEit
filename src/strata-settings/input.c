// SPDX-License-Identifier: GPL-3.0-or-later
/* 07 KEYBOARD & MOUSE: layouts, repeat, pointer, and the key bindings of
 * keys.conf (DESIGN.md §10). The compositor applies all of it on reload. */
#include <glib/gstdio.h>
#include <string.h>

#include "settings.h"

static GtkWidget *layout_combo, *variant_combo, *second_combo, *switch_combo, *switch_row, *caps_combo;
static GtkWidget *delay_scale, *rate_scale, *speed_scale, *tap_sw, *natural_sw, *keys_list, *keys_filter;
static gboolean loading;
static GPtrArray *layout_ids, *layout_names; /* from evdev.lst */
static guint reload_timer;

/* ----------------------------------------------------------------- xkb */

static void load_layouts(void)
{
	if (layout_ids)
		return;
	layout_ids = g_ptr_array_new_with_free_func(g_free);
	layout_names = g_ptr_array_new_with_free_func(g_free);
	char *f = NULL;
	if (!g_file_get_contents("/usr/share/X11/xkb/rules/evdev.lst", &f, NULL, NULL))
		return;
	char **lines = g_strsplit(f, "\n", 0);
	gboolean in = FALSE;
	for (int i = 0; lines[i]; i++) {
		if (lines[i][0] == '!') {
			in = g_str_has_prefix(lines[i], "! layout");
			continue;
		}
		char id[64], name[160];
		if (in && sscanf(lines[i], " %63s %159[^\n]", id, name) == 2) {
			g_ptr_array_add(layout_ids, g_strdup(id));
			g_ptr_array_add(layout_names, g_strdup(name));
		}
	}
	g_strfreev(lines);
	g_free(f);
}

/* Variants of LAYOUT: lines "  intl  us: English (US, intl., with dead keys)". */
static void fill_variants(const char *layout, const char *active)
{
	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(variant_combo));
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(variant_combo), "", "standard");
	char *f = NULL;
	if (layout && g_file_get_contents("/usr/share/X11/xkb/rules/evdev.lst", &f, NULL, NULL)) {
		char **lines = g_strsplit(f, "\n", 0);
		gboolean in = FALSE;
		char prefix[80];
		snprintf(prefix, sizeof prefix, "%s: ", layout);
		for (int i = 0; lines[i]; i++) {
			if (lines[i][0] == '!') {
				in = g_str_has_prefix(lines[i], "! variant");
				continue;
			}
			char id[64], rest[200];
			if (in && sscanf(lines[i], " %63s %199[^\n]", id, rest) == 2 && g_str_has_prefix(rest, prefix))
				gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(variant_combo), id, rest + strlen(prefix));
		}
		g_strfreev(lines);
		g_free(f);
	}
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(variant_combo), active ? active : "");
}

static gboolean reload_now(gpointer d)
{
	(void)d;
	reload_timer = 0;
	const char *argv[] = { "strata-ctl", "reload", NULL };
	spawn_detached(argv);
	return G_SOURCE_REMOVE;
}

static void reload_soon(void)
{
	if (reload_timer)
		g_source_remove(reload_timer);
	reload_timer = g_timeout_add(400, reload_now, NULL);
}

static void keyboard_save(void)
{
	if (loading)
		return;
	const char *l1 = gtk_combo_box_get_active_id(GTK_COMBO_BOX(layout_combo));
	const char *v1 = gtk_combo_box_get_active_id(GTK_COMBO_BOX(variant_combo));
	const char *l2 = gtk_combo_box_get_active_id(GTK_COMBO_BOX(second_combo));
	const char *sw = gtk_combo_box_get_active_id(GTK_COMBO_BOX(switch_combo));
	const char *caps = gtk_combo_box_get_active_id(GTK_COMBO_BOX(caps_combo));
	if (!l1)
		return;
	gboolean two = l2 && *l2;
	char *layout = two ? g_strdup_printf("%s,%s", l1, l2) : g_strdup(l1);
	char *variant = two ? g_strdup_printf("%s,", v1 ? v1 : "") : g_strdup(v1 ? v1 : "");
	GString *opt = g_string_new(caps && *caps ? caps : "");
	if (two && sw && *sw)
		g_string_append_printf(opt, "%s%s", opt->len ? "," : "", sw);
	conf_set("keyboard", "layout", layout, 0);
	conf_set("keyboard", "variant", variant, 0);
	conf_set("keyboard", "options", opt->str, 0);
	g_free(layout);
	g_free(variant);
	g_string_free(opt, TRUE);
	gtk_widget_set_visible(switch_row, two);
	reload_soon();
}

static void layout_changed(GtkComboBox *cb, gpointer d)
{
	(void)d;
	if (loading)
		return;
	loading = TRUE;
	fill_variants(gtk_combo_box_get_active_id(cb), "");
	loading = FALSE;
	keyboard_save();
}

static void kb_changed(GtkComboBox *cb, gpointer d)
{
	(void)cb; (void)d;
	keyboard_save();
}

static void number_changed(GtkRange *r, gpointer key)
{
	if (loading)
		return;
	char v[32];
	if (!strcmp(key, "accel"))
		g_ascii_formatd(v, sizeof v, "%.2f", gtk_range_get_value(r));
	else
		snprintf(v, sizeof v, "%d", (int)gtk_range_get_value(r));
	conf_set(!strcmp(key, "accel") ? "pointer" : "keyboard", key, v, 0);
	reload_soon();
}

static gboolean pointer_switch(GtkSwitch *sw, gboolean on, gpointer key)
{
	if (switch_setting(sw) || loading)
		return FALSE;
	conf_set("pointer", key, on ? "true" : "false", 0);
	reload_soon();
	return FALSE;
}

/* ------------------------------------------------------------- bindings */

static GKeyFile *defaults_kf(void)
{
	GKeyFile *kf = g_key_file_new();
	char path[4096];
	if (strata_find_data_file("defaults/keys.conf", path, sizeof path))
		g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
	return kf;
}

static char *user_keys_path(void)
{
	char path[4096];
	strata_config_path("keys.conf", path, sizeof path);
	return g_strdup(path);
}

static GKeyFile *user_kf(void)
{
	GKeyFile *kf = g_key_file_new();
	char *p = user_keys_path();
	g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
	g_free(p);
	return kf;
}

static void user_kf_save(GKeyFile *kf)
{
	char *p = user_keys_path();
	char *dir = g_path_get_dirname(p);
	g_mkdir_with_parents(dir, 0755);
	if (!g_key_file_has_group(kf, "bindings"))
		g_key_file_set_comment(kf, NULL, NULL, " Your key bindings (Settings > Keyboard & mouse); "
						       "\"Combo = none\" removes a default.", NULL);
	GError *e = NULL;
	if (!g_key_file_save_to_file(kf, p, &e)) {
		toast("Could not save the shortcut: %s", e->message);
		g_error_free(e);
	}
	g_free(dir);
	g_free(p);
	reload_soon();
}

static const char *describe(const char *action)
{
	static const struct { const char *a, *d; } names[] = {
		{ "lens", "open the lens" }, { "clipboard", "clipboard history" }, { "command", "run a command" },
		{ "context", "context panel" }, { "system", "system panel" }, { "notifications", "notifications" },
		{ "clear-notifications", "clear notifications" }, { "dnd", "do not disturb" }, { "help", "shortcut map" },
		{ "switch next", "switch window" }, { "switch prev", "switch window backwards" },
		{ "focus-app", "next window of the same program" }, { "focus-prev", "previous window" },
		{ "close", "close window" }, { "fill", "fill the level" }, { "pair left", "pair: left half" },
		{ "pair right", "pair: right half" }, { "swap", "swap the pair" }, { "float", "float" },
		{ "fullscreen", "fullscreen" }, { "level-up", "level up" }, { "level-down", "level down" },
		{ "carry-up", "carry window up" }, { "carry-down", "carry window down" },
		{ "spawn terminal", "terminal" }, { "spawn files", "files" }, { "spawn browser", "web browser" },
		{ "spawn settings", "settings" }, { "task-monitor", "tasks" }, { "session-menu", "session menu" },
		{ "lock", "lock the screen" }, { "screenshot", "screenshot" }, { "screenshot screen", "screenshot of the screen" },
		{ "screenshot window", "screenshot of the window" }, { "display-mode", "displays" },
		{ "visual-mode cycle", "next visual mode" }, { "screen-reader", "screen reader" },
		{ "high-contrast", "high contrast" }, { "reduce-motion", "reduce motion" },
		{ "text-size up", "larger text" }, { "text-size down", "smaller text" },
		{ "volume up", "volume up" }, { "volume down", "volume down" }, { "volume mute", "mute" },
		{ "brightness up", "brighter" }, { "brightness down", "darker" },
	};
	for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
		if (!strcmp(names[i].a, action))
			return names[i].d;
	return NULL;
}

/* A combo the user typed or pressed, normalised to keys.conf form. */
static char *combo_from_event(GdkEventKey *e)
{
	guint kv = gdk_keyval_to_lower(e->keyval);
	if (kv == GDK_KEY_Shift_L || kv == GDK_KEY_Shift_R || kv == GDK_KEY_Control_L || kv == GDK_KEY_Control_R ||
	    kv == GDK_KEY_Alt_L || kv == GDK_KEY_Alt_R || kv == GDK_KEY_Super_L || kv == GDK_KEY_Super_R ||
	    kv == GDK_KEY_Meta_L || kv == GDK_KEY_Meta_R || kv == GDK_KEY_ISO_Level3_Shift)
		return NULL;
	GString *c = g_string_new(NULL);
	if (e->state & (GDK_SUPER_MASK | GDK_MOD4_MASK)) g_string_append(c, "Super+");
	if (e->state & GDK_CONTROL_MASK) g_string_append(c, "Ctrl+");
	if (e->state & GDK_MOD1_MASK) g_string_append(c, "Alt+");
	if (e->state & GDK_SHIFT_MASK) g_string_append(c, "Shift+");
	g_string_append(c, gdk_keyval_name(kv));
	return g_string_free(c, FALSE);
}

static gboolean capture_key(GtkWidget *w, GdkEventKey *e, gpointer entry)
{
	(void)w;
	if (e->keyval == GDK_KEY_Escape || e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter ||
	    e->keyval == GDK_KEY_Tab)
		return FALSE;
	if (!(e->state & (GDK_SUPER_MASK | GDK_MOD4_MASK | GDK_CONTROL_MASK | GDK_MOD1_MASK)) &&
	    !(e->keyval >= GDK_KEY_F1 && e->keyval <= GDK_KEY_F35) && e->keyval != GDK_KEY_Print &&
	    !g_str_has_prefix(gdk_keyval_name(e->keyval) ? gdk_keyval_name(e->keyval) : "", "XF86"))
		return FALSE; /* plain typing goes into the entry */
	char *c = combo_from_event(e);
	if (c) {
		gtk_entry_set_text(GTK_ENTRY(entry), c);
		g_free(c);
	}
	return TRUE;
}

static void keys_fill(void);

static void binding_edit(GtkButton *b, gpointer d)
{
	(void)d;
	const char *old = g_object_get_data(G_OBJECT(b), "strata-combo");
	const char *action = g_object_get_data(G_OBJECT(b), "strata-action");
	GtkWidget *dlg = gtk_dialog_new_with_buttons("Change shortcut", S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
						     "Remove", 1, "Cancel", GTK_RESPONSE_CANCEL, "Save", GTK_RESPONSE_ACCEPT, NULL);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	gtk_container_set_border_width(GTK_CONTAINER(area), 16);
	gtk_box_set_spacing(GTK_BOX(area), 10);
	const char *desc = describe(action);
	char *t = g_strdup_printf("Press the new keys for “%s”, or type them (for example Super+Shift+W).\n"
				  "Shortcuts the desktop already uses cannot be pressed here: type them.",
				  desc ? desc : action);
	GtkWidget *l = gtk_label_new(t);
	g_free(t);
	gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_box_pack_start(GTK_BOX(area), l, FALSE, FALSE, 0);
	GtkWidget *entry = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(entry), old);
	gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
	g_signal_connect(entry, "key-press-event", G_CALLBACK(capture_key), entry);
	gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);
	gtk_widget_show_all(dlg);
	int r = gtk_dialog_run(GTK_DIALOG(dlg));
	char *combo = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
	gtk_widget_destroy(dlg);
	g_strstrip(combo);
	if (r == GTK_RESPONSE_ACCEPT || r == 1) {
		GKeyFile *def = defaults_kf(), *kf = user_kf();
		/* Drop the old combo: "none" if it is a default, else remove it. */
		if (g_key_file_has_key(def, "bindings", old, NULL))
			g_key_file_set_string(kf, "bindings", old, "none");
		else
			g_key_file_remove_key(kf, "bindings", old, NULL);
		if (r == GTK_RESPONSE_ACCEPT) {
			if (!*combo || !g_regex_match_simple("^((Super|Ctrl|Alt|Shift)\\+)*[A-Za-z0-9_]+$", combo, 0, 0)) {
				toast("“%s” is not a key combination like Super+Shift+W", combo);
				g_key_file_free(def);
				g_key_file_free(kf);
				g_free(combo);
				return;
			}
			g_key_file_set_string(kf, "bindings", combo, action);
			toast("%s: %s", combo, desc ? desc : action);
		} else
			toast("Shortcut %s removed", old);
		user_kf_save(kf);
		g_key_file_free(def);
		g_key_file_free(kf);
		keys_fill();
	}
	g_free(combo);
}

static void keys_reset(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	if (!confirm("Reset every shortcut?", "Your changes to the key bindings are removed; the defaults come back.", "Reset"))
		return;
	char *p = user_keys_path();
	g_unlink(p);
	g_free(p);
	reload_soon();
	keys_fill();
	toast("Shortcuts reset");
}

static void keys_fill(void)
{
	box_clear(keys_list);
	GKeyFile *def = defaults_kf(), *kf = user_kf();
	GHashTable *map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GKeyFile *files[2] = { def, kf };
	for (int f = 0; f < 2; f++) {
		gchar **keys = g_key_file_get_keys(files[f], "bindings", NULL, NULL);
		for (int i = 0; keys && keys[i]; i++) {
			char *v = g_key_file_get_string(files[f], "bindings", keys[i], NULL);
			if (v && !strcmp(g_strstrip(v), "none"))
				g_hash_table_remove(map, keys[i]), g_free(v);
			else if (v)
				g_hash_table_replace(map, g_strdup(keys[i]), v);
		}
		g_strfreev(keys);
	}
	const char *q = gtk_entry_get_text(GTK_ENTRY(keys_filter));
	char *qf = g_utf8_casefold(q, -1);
	GList *combos = g_list_sort(g_hash_table_get_keys(map), (GCompareFunc)g_strcmp0);
	for (GList *c = combos; c; c = c->next) {
		const char *action = g_hash_table_lookup(map, c->data);
		const char *desc = describe(action);
		char *label = g_strdup(desc ? desc : action);
		char *hay = g_utf8_casefold(label, -1), *hc = g_utf8_casefold(c->data, -1);
		gboolean show = !*qf || strstr(hay, qf) || strstr(hc, qf);
		g_free(hay);
		g_free(hc);
		if (show) {
			GtkWidget *b = gtk_button_new_with_label(c->data);
			g_object_set_data_full(G_OBJECT(b), "strata-combo", g_strdup(c->data), g_free);
			g_object_set_data_full(G_OBJECT(b), "strata-action", g_strdup(action), g_free);
			g_signal_connect(b, "clicked", G_CALLBACK(binding_edit), NULL);
			gtk_style_context_add_class(gtk_widget_get_style_context(b), "strata-value");
			GtkWidget *r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
			gtk_style_context_add_class(gtk_widget_get_style_context(r), "strata-row");
			GtkWidget *l = gtk_label_new(label);
			gtk_label_set_xalign(GTK_LABEL(l), 0);
			gtk_box_pack_start(GTK_BOX(r), l, TRUE, TRUE, 0);
			gtk_box_pack_end(GTK_BOX(r), b, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(keys_list), r, FALSE, FALSE, 0);
		}
		g_free(label);
	}
	g_list_free(combos);
	g_free(qf);
	g_hash_table_destroy(map);
	g_key_file_free(def);
	g_key_file_free(kf);
	gtk_widget_show_all(keys_list);
}

static void filter_changed(GtkSearchEntry *e, gpointer d)
{
	(void)e; (void)d;
	keys_fill();
}

/* ----------------------------------------------------------------- page */

GtkWidget *page_input(void)
{
	load_layouts();
	GtkWidget *p = page_new("KEYBOARD & MOUSE", NULL);
	GtkWidget *s = section_new(p, "KEYBOARD");
	g_ptr_array_add(layout_ids, NULL);
	g_ptr_array_add(layout_names, NULL);
	layout_combo = row_combo(s, "Layout", NULL, (const char *const *)layout_ids->pdata,
				 (const char *const *)layout_names->pdata, NULL, layout_changed, NULL);
	variant_combo = row_combo(s, "Variant", NULL, NULL, NULL, NULL, kb_changed, NULL);
	second_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(second_combo), "", "none");
	for (guint i = 0; layout_ids->pdata[i]; i++)
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(second_combo), layout_ids->pdata[i], layout_names->pdata[i]);
	g_signal_connect(second_combo, "changed", G_CALLBACK(kb_changed), NULL);
	row_new(s, "Second layout", "For writing in two languages.", second_combo);
	static const char *const swi[] = { "grp:alt_shift_toggle", "grp:win_space_toggle", "grp:ctrl_shift_toggle", NULL };
	static const char *const swl[] = { "Alt+Shift", "Super+Space", "Ctrl+Shift", NULL };
	switch_combo = row_combo(s, "Switch layouts with", NULL, swi, swl, NULL, kb_changed, NULL);
	switch_row = gtk_widget_get_parent(switch_combo);
	static const char *const ci[] = { "", "ctrl:nocaps", "caps:escape", "caps:backspace", "ctrl:swapcaps", NULL };
	static const char *const cl[] = { "Caps Lock", "another Ctrl", "Escape", "Backspace", "swap with Ctrl", NULL };
	caps_combo = row_combo(s, "Caps Lock key works as", NULL, ci, cl, NULL, kb_changed, NULL);
	delay_scale = row_scale(s, "Repeat delay (ms)", "How long a key is held before it repeats.", 150, 1000, 10, 400,
				number_changed, "repeat-delay");
	rate_scale = row_scale(s, "Repeat speed (per second)", NULL, 5, 60, 1, 30, number_changed, "repeat-rate");
	GtkWidget *test = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(test), "try typing here");
	row_new(s, "Test", NULL, test);

	s = section_new(p, "MOUSE AND TOUCHPAD");
	speed_scale = row_scale(s, "Pointer speed", NULL, -1, 1, 0.05, 0, number_changed, "accel");
	gtk_scale_set_draw_value(GTK_SCALE(speed_scale), FALSE);
	tap_sw = row_switch(s, "Tap to click", "Touchpads: a light tap is a click.", TRUE, pointer_switch, "tap-to-click");
	natural_sw = row_switch(s, "Natural scrolling", "Content follows the fingers, as on a phone.", FALSE, pointer_switch,
				"natural-scroll");

	s = section_new(p, "SHORTCUTS");
	GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	keys_filter = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(keys_filter), "find a shortcut");
	g_signal_connect(keys_filter, "search-changed", G_CALLBACK(filter_changed), NULL);
	gtk_box_pack_start(GTK_BOX(tools), keys_filter, TRUE, TRUE, 0);
	GtkWidget *reset = gtk_button_new_with_label("Reset all");
	g_signal_connect(reset, "clicked", G_CALLBACK(keys_reset), NULL);
	gtk_box_pack_end(GTK_BOX(tools), reset, FALSE, FALSE, 0);
	gtk_widget_set_margin_top(tools, 6);
	gtk_box_pack_start(GTK_BOX(s), tools, FALSE, FALSE, 0);
	keys_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(s), keys_list, FALSE, FALSE, 0);
	search_add("Shortcuts", "keys bindings hotkeys combination", tools);
	return p;
}

void input_shown(void)
{
	loading = TRUE;
	char **layouts = g_strsplit(conf_get("keyboard", "layout", "us"), ",", 2);
	char **variants = g_strsplit(conf_get("keyboard", "variant", ""), ",", 2);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(layout_combo), layouts[0] ? layouts[0] : "us");
	fill_variants(layouts[0], variants[0] ? variants[0] : "");
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(second_combo), layouts[0] && layouts[1] ? layouts[1] : "");
	gtk_widget_set_visible(switch_row, layouts[0] && layouts[1]);
	gtk_widget_set_no_show_all(switch_row, TRUE);
	g_strfreev(layouts);
	g_strfreev(variants);
	char **opts = g_strsplit(conf_get("keyboard", "options", ""), ",", 0);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(caps_combo), "");
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(switch_combo), "grp:alt_shift_toggle");
	for (int i = 0; opts[i]; i++) {
		if (g_str_has_prefix(opts[i], "grp:"))
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(switch_combo), opts[i]);
		else
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(caps_combo), opts[i]);
	}
	g_strfreev(opts);
	gtk_range_set_value(GTK_RANGE(delay_scale), strata_parse_int(conf_get("keyboard", "repeat-delay", "400"), 400, 150, 1000));
	gtk_range_set_value(GTK_RANGE(rate_scale), strata_parse_int(conf_get("keyboard", "repeat-rate", "30"), 30, 5, 60));
	gtk_range_set_value(GTK_RANGE(speed_scale), strata_parse_double(conf_get("pointer", "accel", "0"), 0, -1, 1));
	switch_set_quiet(tap_sw, strata_parse_bool(conf_get("pointer", "tap-to-click", "true"), true));
	switch_set_quiet(natural_sw, strata_parse_bool(conf_get("pointer", "natural-scroll", "false"), false));
	loading = FALSE;
	keys_fill();
}
