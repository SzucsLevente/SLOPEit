// SPDX-License-Identifier: GPL-3.0-or-later
/* 03 DISPLAY and 04 SOUND. */
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

#include "settings.h"

/* ================================================================ DISPLAY */

struct out {
	char name[64], desc[160];
	gboolean enabled;
	int x, y, w, h;          /* current position and mode */
	double scale;
	char transform[16];
	GPtrArray *modes;        /* "WxH@R" ids, best first */
	GtkWidget *en_sw, *mode_cb, *scale_cb, *rot_cb, *pos_cb;
};

static GtkWidget *disp_box, *apply_button;
static struct out outs[8];
static int nouts;

static void out_clear(void)
{
	for (int i = 0; i < nouts; i++)
		if (outs[i].modes)
			g_ptr_array_free(outs[i].modes, TRUE);
	memset(outs, 0, sizeof outs);
	nouts = 0;
}

static void read_outputs(void)
{
	out_clear();
	const char *argv[] = { "wlr-randr", "--json", NULL };
	char *js = run_capture(argv, NULL);
	JsonParser *jp = json_parser_new();
	if (js && json_parser_load_from_data(jp, js, -1, NULL)) {
		JsonNode *root = json_parser_get_root(jp);
		JsonArray *arr = JSON_NODE_HOLDS_ARRAY(root) ? json_node_get_array(root) : NULL;
		for (guint i = 0; arr && i < json_array_get_length(arr) && nouts < 8; i++) {
			JsonObject *o = json_array_get_object_element(arr, i);
			struct out *u = &outs[nouts++];
			g_strlcpy(u->name, json_object_get_string_member_with_default(o, "name", "?"), sizeof u->name);
			g_strlcpy(u->desc, json_object_get_string_member_with_default(o, "description", ""), sizeof u->desc);
			u->enabled = json_object_get_boolean_member_with_default(o, "enabled", TRUE);
			u->scale = json_object_get_double_member_with_default(o, "scale", 1.0);
			g_strlcpy(u->transform, json_object_get_string_member_with_default(o, "transform", "normal"),
				  sizeof u->transform);
			if (json_object_has_member(o, "position")) {
				JsonObject *pos = json_object_get_object_member(o, "position");
				u->x = (int)json_object_get_int_member_with_default(pos, "x", 0);
				u->y = (int)json_object_get_int_member_with_default(pos, "y", 0);
			}
			u->modes = g_ptr_array_new_with_free_func(g_free);
			JsonArray *modes = json_object_has_member(o, "modes") ? json_object_get_array_member(o, "modes") : NULL;
			for (guint k = 0; modes && k < json_array_get_length(modes); k++) {
				JsonObject *m = json_array_get_object_element(modes, k);
				int w = (int)json_object_get_int_member_with_default(m, "width", 0);
				int h = (int)json_object_get_int_member_with_default(m, "height", 0);
				double r = json_object_get_double_member_with_default(m, "refresh", 0);
				char *id = g_strdup_printf("%dx%d@%.3f", w, h, r);
				gboolean dup = FALSE;
				for (guint j = 0; j < u->modes->len; j++)
					dup |= !strcmp(u->modes->pdata[j], id);
				if (dup)
					g_free(id);
				else
					g_ptr_array_add(u->modes, id);
				if (json_object_get_boolean_member_with_default(m, "current", FALSE)) {
					u->w = w;
					u->h = h;
				}
			}
		}
	}
	g_object_unref(jp);
	g_free(js);
}

static char *mode_label(const char *id)
{
	int w, h;
	double r;
	if (sscanf(id, "%dx%d@%lf", &w, &h, &r) == 3)
		return r > 0 ? g_strdup_printf("%d × %d  ·  %.0f Hz", w, h, r) : g_strdup_printf("%d × %d", w, h);
	return g_strdup(id);
}

static void changed_any(GtkWidget *w, gpointer d)
{
	(void)w; (void)d;
	gtk_widget_set_sensitive(apply_button, TRUE);
}

static gboolean changed_sw(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)on; (void)d;
	if (!switch_setting(sw))
		gtk_widget_set_sensitive(apply_button, TRUE);
	return FALSE;
}

static void build_outputs(void)
{
	box_clear(disp_box);
	if (nouts == 0) {
		GtkWidget *s = section_new(disp_box, "SCREENS");
		note_new(s, "No screen information: the compositor is not running (wlr-randr found nothing).");
		gtk_widget_show_all(disp_box);
		return;
	}
	for (int i = 0; i < nouts; i++) {
		struct out *u = &outs[i];
		char *title = g_strdup_printf("%s%s%s", u->name, u->desc[0] ? "  ·  " : "", u->desc);
		char *up = g_ascii_strup(title, -1);
		GtkWidget *s = section_new(disp_box, up);
		g_free(title);
		g_free(up);
		u->en_sw = row_switch(s, "Use this screen", NULL, u->enabled, changed_sw, NULL);
		gtk_widget_set_sensitive(u->en_sw, nouts > 1);
		u->mode_cb = gtk_combo_box_text_new();
		for (guint k = 0; k < u->modes->len; k++) {
			char *l = mode_label(u->modes->pdata[k]);
			gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(u->mode_cb), u->modes->pdata[k], l);
			g_free(l);
		}
		/* The current mode: first id starting with WxH. */
		char pre[32];
		snprintf(pre, sizeof pre, "%dx%d@", u->w, u->h);
		for (guint k = 0; k < u->modes->len; k++)
			if (g_str_has_prefix(u->modes->pdata[k], pre)) {
				gtk_combo_box_set_active_id(GTK_COMBO_BOX(u->mode_cb), u->modes->pdata[k]);
				break;
			}
		g_signal_connect(u->mode_cb, "changed", G_CALLBACK(changed_any), NULL);
		row_new(s, "Resolution", NULL, u->mode_cb);
		static const char *const sids[] = { "auto", "1", "1.25", "1.5", "1.75", "2", NULL };
		static const char *const slbl[] = { "automatic", "100 %", "125 %", "150 %", "175 %", "200 %", NULL };
		char sname[96];
		snprintf(sname, sizeof sname, "output:%s", u->name);
		u->scale_cb = row_combo(s, "Size of everything (scale)",
					"With software rendering only 100 % and 200 % are sharp and fast.", sids, slbl,
					conf_get(sname, "scale", "auto"), NULL, NULL);
		g_signal_connect(u->scale_cb, "changed", G_CALLBACK(changed_any), NULL);
		static const char *const rids[] = { "normal", "90", "180", "270", NULL };
		static const char *const rlbl[] = { "normal", "turned right (90°)", "upside down", "turned left (270°)", NULL };
		u->rot_cb = row_combo(s, "Rotation", NULL, rids, rlbl, u->transform, NULL, NULL);
		g_signal_connect(u->rot_cb, "changed", G_CALLBACK(changed_any), NULL);
		if (i > 0) {
			static const char *const pids[] = { "right", "left", "above", "below", "mirror", NULL };
			char a[5][80];
			snprintf(a[0], 80, "right of %s", outs[0].name);
			snprintf(a[1], 80, "left of %s", outs[0].name);
			snprintf(a[2], 80, "above %s", outs[0].name);
			snprintf(a[3], 80, "below %s", outs[0].name);
			snprintf(a[4], 80, "same picture as %s", outs[0].name);
			const char *plbl[] = { a[0], a[1], a[2], a[3], a[4], NULL };
			const char *cur = u->x == outs[0].x && u->y == outs[0].y ? "mirror" : u->x < outs[0].x ? "left"
					: u->y < outs[0].y ? "above" : u->y > outs[0].y && u->x == outs[0].x ? "below" : "right";
			u->pos_cb = row_combo(s, "Position", NULL, pids, plbl, cur, NULL, NULL);
			g_signal_connect(u->pos_cb, "changed", G_CALLBACK(changed_any), NULL);
		}
	}
	gtk_widget_show_all(disp_box);
	gtk_widget_set_sensitive(apply_button, FALSE);
}

/* Keys this page writes, with the values before an Apply, for Revert. */
static GPtrArray *saved; /* "section\nkey\nvalue" */

static void set_key(const char *sec, const char *key, const char *value)
{
	char *old = g_strdup_printf("%s\n%s\n%s", sec, key, conf_get(sec, key, ""));
	g_ptr_array_add(saved, old);
	conf_set(sec, key, value, 0);
}

static void revert(void)
{
	for (guint i = 0; i < saved->len; i++) {
		char **f = g_strsplit(saved->pdata[i], "\n", 3);
		conf_set(f[0], f[1], f[2] ? f[2] : "", 0);
		g_strfreev(f);
	}
	const char *argv[] = { "strata-ctl", "reload", NULL };
	g_free(run_capture(argv, NULL));
}

static int countdown;
static GtkWidget *keep_dialog;

static gboolean tick(gpointer d)
{
	GtkWidget *l = d;
	if (!keep_dialog)
		return G_SOURCE_REMOVE;
	if (--countdown <= 0) {
		gtk_dialog_response(GTK_DIALOG(keep_dialog), GTK_RESPONSE_REJECT);
		return G_SOURCE_REMOVE;
	}
	char *t = g_strdup_printf("The old settings come back in %d s unless you keep these.", countdown);
	gtk_label_set_text(GTK_LABEL(l), t);
	g_free(t);
	return G_SOURCE_CONTINUE;
}

static void apply_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	if (saved)
		g_ptr_array_free(saved, TRUE);
	saved = g_ptr_array_new_with_free_func(g_free);
	int on = 0;
	for (int i = 0; i < nouts; i++)
		on += gtk_switch_get_active(GTK_SWITCH(outs[i].en_sw));
	if (on == 0) {
		toast("At least one screen must stay on");
		return;
	}
	double lw0 = 0, lh0 = 0;
	for (int i = 0; i < nouts; i++) {
		struct out *u = &outs[i];
		char sec[96];
		snprintf(sec, sizeof sec, "output:%.63s", u->name);
		gboolean en = gtk_switch_get_active(GTK_SWITCH(u->en_sw));
		set_key(sec, "enabled", en ? "" : "false");
		const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(u->mode_cb));
		set_key(sec, "mode", mode ? mode : "");
		const char *scale = gtk_combo_box_get_active_id(GTK_COMBO_BOX(u->scale_cb));
		set_key(sec, "scale", scale && strcmp(scale, "auto") ? scale : "");
		const char *rot = gtk_combo_box_get_active_id(GTK_COMBO_BOX(u->rot_cb));
		set_key(sec, "transform", rot && strcmp(rot, "normal") ? rot : "");
		/* Logical size: the mode divided by the scale (current scale when automatic). */
		int w = u->w, h = u->h;
		double r;
		if (mode)
			sscanf(mode, "%dx%d@%lf", &w, &h, &r);
		double sc = scale && strcmp(scale, "auto") ? g_ascii_strtod(scale, NULL) : u->scale;
		if (rot && (!strcmp(rot, "90") || !strcmp(rot, "270"))) {
			int t = w;
			w = h;
			h = t;
		}
		double lw = w / (sc > 0 ? sc : 1), lh = h / (sc > 0 ? sc : 1);
		if (i == 0) {
			lw0 = lw;
			lh0 = lh;
			set_key(sec, "position", nouts > 1 ? "0,0" : "");
			continue;
		}
		const char *pos = gtk_combo_box_get_active_id(GTK_COMBO_BOX(u->pos_cb));
		char pv[48];
		if (!pos || !strcmp(pos, "right")) snprintf(pv, sizeof pv, "%d,0", (int)lround(lw0));
		else if (!strcmp(pos, "left")) snprintf(pv, sizeof pv, "%d,0", -(int)lround(lw));
		else if (!strcmp(pos, "above")) snprintf(pv, sizeof pv, "0,%d", -(int)lround(lh));
		else if (!strcmp(pos, "below")) snprintf(pv, sizeof pv, "0,%d", (int)lround(lh0));
		else snprintf(pv, sizeof pv, "0,0");
		set_key(sec, "position", pv);
	}
	const char *argv[] = { "strata-ctl", "reload", NULL };
	g_free(run_capture(argv, NULL));

	/* A mode the screen cannot show leaves it black: ask, and undo by itself. */
	keep_dialog = gtk_message_dialog_new(S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_QUESTION,
					     GTK_BUTTONS_NONE, "Keep these display settings?");
	countdown = 15;
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(keep_dialog),
						 "The old settings come back in 15 s unless you keep these.");
	GtkWidget *area = gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(keep_dialog));
	GList *kids = gtk_container_get_children(GTK_CONTAINER(area));
	GtkWidget *secondary = g_list_length(kids) > 1 ? g_list_nth_data(kids, 1) : NULL;
	g_list_free(kids);
	gtk_dialog_add_buttons(GTK_DIALOG(keep_dialog), "Revert", GTK_RESPONSE_REJECT, "Keep", GTK_RESPONSE_ACCEPT, NULL);
	guint t = secondary ? g_timeout_add_seconds(1, tick, secondary) : 0;
	int r = gtk_dialog_run(GTK_DIALOG(keep_dialog));
	gtk_widget_destroy(keep_dialog);
	keep_dialog = NULL;
	if (t && countdown > 0)
		g_source_remove(t);
	if (r != GTK_RESPONSE_ACCEPT) {
		revert();
		toast("Display settings reverted");
	} else
		toast("Display settings saved");
	display_shown();
}

/* ------------------------------------------------------------ night light */
/* The shell runs wlsunset from these keys and follows the file by itself. */

static GtkWidget *night_switch, *night_from, *night_to, *night_temp;
static guint night_timer;
static const char *const evening_ids[] = { "18:00", "19:00", "20:00", "21:00", "22:00", "23:00", NULL };
static const char *const morning_ids[] = { "05:00", "06:00", "07:00", "08:00", "09:00", NULL };

static void night_sensitive(bool on)
{
	gtk_widget_set_sensitive(night_from, on);
	gtk_widget_set_sensitive(night_to, on);
	gtk_widget_set_sensitive(night_temp, on);
}

static gboolean night_switch_off(gpointer d)
{
	(void)d;
	switch_set_quiet(night_switch, FALSE);
	return G_SOURCE_REMOVE;
}

static gboolean night_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	if (on && !program_exists("wlsunset")) {
		toast("Night light needs the wlsunset package");
		g_idle_add(night_switch_off, NULL); /* flip it back once GTK has finished this change */
		return FALSE;
	}
	conf_set("display", "night-light", on ? "true" : "false", 0);
	night_sensitive(on);
	return FALSE;
}

static void night_time_set(GtkComboBox *cb, gpointer key)
{
	const char *id = gtk_combo_box_get_active_id(cb);
	if (id)
		conf_set("display", key, id, 0);
}

static gboolean night_temp_apply(gpointer r)
{
	night_timer = 0;
	char v[16];
	snprintf(v, sizeof v, "%d", (int)(gtk_range_get_value(GTK_RANGE(r)) + 0.5));
	conf_set("display", "night-light-temperature", v, 0);
	return G_SOURCE_REMOVE;
}

static void night_temp_set(GtkRange *r, gpointer d)
{
	(void)d;
	if (night_timer)
		g_source_remove(night_timer);
	night_timer = g_timeout_add(500, night_temp_apply, r);
}

GtkWidget *page_display(void)
{
	GtkWidget *p = page_new("DISPLAY", "Screens are set up automatically; changes here are remembered per screen.");
	GtkWidget *col = g_object_get_data(G_OBJECT(p), "strata-column");
	disp_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(col), disp_box, FALSE, FALSE, 0);
	GtkWidget *s = section_new(p, "APPLY");
	apply_button = row_button(s, "Apply the changes", "You get 15 seconds to keep them; otherwise they are undone.",
				  "Apply", apply_clicked, NULL);
	note_new(s, "Super+P switches between one screen, both, and the same picture on both from anywhere.");

	s = section_new(p, "NIGHT LIGHT");
	bool on = strata_parse_bool(conf_get("display", "night-light", "false"), false);
	night_switch = row_switch(s, "Night light", "Warmer colours in the evening, easier on the eyes; fades in over half an hour.",
				  on, night_set, NULL);
	night_from = row_combo(s, "From", NULL, evening_ids, evening_ids, conf_get("display", "night-light-from", "20:00"),
			       night_time_set, "night-light-from");
	night_to = row_combo(s, "Until", NULL, morning_ids, morning_ids, conf_get("display", "night-light-to", "07:00"),
			     night_time_set, "night-light-to");
	night_temp = row_scale(s, "Warmth", "Lower is warmer (kelvin).", 2500, 5500, 100,
			       strata_parse_int(conf_get("display", "night-light-temperature", "4000"), 4000, 2500, 6000),
			       night_temp_set, NULL);
	gtk_range_set_inverted(GTK_RANGE(night_temp), TRUE);
	night_sensitive(on);
	return p;
}

void display_shown(void)
{
	read_outputs();
	build_outputs();
}

/* ================================================================== SOUND */

struct dev {
	char id[16], name[160];
	gboolean def;
};

static GtkWidget *sound_box;
static GtkWidget *vol[2], *mute[2], *devcb[2];
static gboolean sound_loading;

static int parse_devices(const char *status, const char *what, struct dev *d, int max)
{
	/* wpctl status:  " ├─ Sinks:" then " │  *   48. Built-in Audio Analog Stereo [vol: 0.40]" */
	int n = 0;
	char **lines = g_strsplit(status ? status : "", "\n", 0);
	gboolean in_audio = FALSE, in = FALSE;
	for (int i = 0; lines[i]; i++) {
		const char *l = lines[i];
		if (g_str_has_prefix(l, "Audio"))
			in_audio = TRUE;
		else if (g_str_has_prefix(l, "Video") || g_str_has_prefix(l, "Settings"))
			in_audio = FALSE;
		if (!in_audio)
			continue;
		if (strstr(l, "├─") || strstr(l, "└─")) {
			in = strstr(l, what) != NULL;
			continue;
		}
		if (!in || n >= max)
			continue;
		const char *p = l;
		while (*p && !g_ascii_isdigit(*p) && *p != '*')
			p++;
		gboolean def = *p == '*';
		while (*p && !g_ascii_isdigit(*p))
			p++;
		int id;
		char name[200];
		if (sscanf(p, "%d. %199[^\n]", &id, name) == 2) {
			char *br = strstr(name, " [vol:");
			if (br)
				*br = '\0';
			snprintf(d[n].id, sizeof d[n].id, "%d", id);
			g_strlcpy(d[n].name, g_strstrip(name), sizeof d[n].name);
			d[n].def = def;
			n++;
		}
	}
	g_strfreev(lines);
	return n;
}

static const char *const target[2] = { "@DEFAULT_AUDIO_SINK@", "@DEFAULT_AUDIO_SOURCE@" };

static void vol_changed(GtkRange *r, gpointer d)
{
	if (sound_loading)
		return;
	int i = GPOINTER_TO_INT(d);
	char v[16];
	g_ascii_formatd(v, sizeof v, "%.2f", gtk_range_get_value(r) / 100.0);
	const char *argv[] = { "wpctl", "set-volume", target[i], v, NULL };
	g_free(run_capture(argv, NULL));
}

static gboolean mute_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	if (switch_setting(sw) || sound_loading)
		return FALSE;
	const char *argv[] = { "wpctl", "set-mute", target[GPOINTER_TO_INT(d)], on ? "1" : "0", NULL };
	g_free(run_capture(argv, NULL));
	return FALSE;
}

static void dev_changed(GtkComboBox *cb, gpointer d)
{
	(void)d;
	const char *id = gtk_combo_box_get_active_id(cb);
	if (sound_loading || !id)
		return;
	const char *argv[] = { "wpctl", "set-default", id, NULL };
	g_free(run_capture(argv, NULL));
	sound_shown();
}

static void sound_installed(gboolean ok, gpointer d)
{
	(void)d;
	if (ok) {
		toast("Sound is installed: log out and in again to start it");
		sound_shown();
	}
}

static void sound_install(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	static const char *const pk[] = { "pipewire-audio", "wireplumber", NULL };
	install_packages("Sound", pk, sound_installed, NULL);
}

GtkWidget *page_sound(void)
{
	GtkWidget *p = page_new("SOUND", NULL);
	GtkWidget *col = g_object_get_data(G_OBJECT(p), "strata-column");
	sound_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(col), sound_box, FALSE, FALSE, 0);
	search_add("Volume", "sound speaker loud", sound_box);
	search_add("Microphone", "input record", sound_box);
	return p;
}

void sound_shown(void)
{
	box_clear(sound_box);
	if (!program_exists("wpctl")) {
		GtkWidget *s = section_new(sound_box, "SOUND");
		row_button(s, "Sound is not installed", "PipeWire plays and records sound (about 15 MB of memory while running).",
			   "Install", sound_install, NULL);
		gtk_widget_show_all(sound_box);
		return;
	}
	const char *st[] = { "wpctl", "status", NULL };
	char *status = run_capture(st, NULL);
	if (!status) {
		GtkWidget *s = section_new(sound_box, "SOUND");
		note_new(s, "The sound service is not running. Log out and in again to start it.");
		gtk_widget_show_all(sound_box);
		return;
	}
	sound_loading = TRUE;
	static const char *const titles[2] = { "OUTPUT", "INPUT" }, *const what[2] = { "Sinks:", "Sources:" };
	for (int i = 0; i < 2; i++) {
		GtkWidget *s = section_new(sound_box, titles[i]);
		struct dev d[16];
		int n = parse_devices(status, what[i], d, 16);
		devcb[i] = gtk_combo_box_text_new();
		const char *active = NULL;
		for (int k = 0; k < n; k++) {
			gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(devcb[i]), d[k].id, d[k].name);
			if (d[k].def)
				active = d[k].id;
		}
		if (active)
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(devcb[i]), active);
		g_signal_connect(devcb[i], "changed", G_CALLBACK(dev_changed), NULL);
		row_new(s, i ? "Microphone" : "Play sound through", n ? NULL : "nothing found", devcb[i]);
		const char *gv[] = { "wpctl", "get-volume", target[i], NULL };
		char *v = run_capture(gv, NULL);
		double level = 0;
		if (v)
			sscanf(v, "Volume: %lf", &level);
		vol[i] = row_scale(s, "Volume", NULL, 0, 150, 1, level * 100, vol_changed, GINT_TO_POINTER(i));
		gtk_scale_set_draw_value(GTK_SCALE(vol[i]), TRUE);
		gtk_scale_add_mark(GTK_SCALE(vol[i]), 100, GTK_POS_BOTTOM, NULL);
		mute[i] = row_switch(s, i ? "Microphone off" : "Mute", NULL, v && strstr(v, "MUTED"), mute_set, GINT_TO_POINTER(i));
		g_free(v);
	}
	note_new(sound_box, "Above 100 % sound may distort; small laptop speakers sometimes need it.");
	g_free(status);
	sound_loading = FALSE;
	gtk_widget_show_all(sound_box);
}
