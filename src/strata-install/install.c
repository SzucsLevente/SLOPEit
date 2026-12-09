// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-install: the installer's window. Five questions (keyboard, disk,
 * you, check, install), one page each; the work is done by
 * strata-install-backend as root (pkexec), which reports progress as
 * "P <percent> <text>" lines.
 */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <pwd.h>
#include <string.h>

#include "strata.h"

#define BACKEND "/usr/lib/strata/strata-install-backend"

enum { P_WELCOME, P_KEYBOARD, P_DISK, P_YOU, P_CHECK, P_INSTALL, P_DONE, P_COUNT };
static const char *const step_names[] = { "WELCOME", "KEYBOARD", "DISK", "YOU", "CHECK", "INSTALL", "DONE" };

static struct {
	GtkWidget *win, *stack, *steps[P_COUNT], *back, *next, *error;
	int page;
	struct strata_config cfg;
	struct strata_theme theme;
	/* keyboard */
	GtkWidget *layout, *variant;
	/* disk */
	GtkWidget *disks, *mode_erase, *mode_free, *mode_part, *part_combo, *encrypt, *pass1, *pass2, *pass_box, *swap;
	GPtrArray *disk_lines; /* "DEVICE|BYTES|MODEL|TRAN|FREE" */
	/* you */
	GtkWidget *fullname, *login, *pw1, *pw2, *hostname, *tz, *autologin;
	gboolean login_edited, host_edited;
	/* check / install */
	GtkWidget *summary, *confirm, *bar, *status;
	GtkTextBuffer *log;
	gboolean installing, done_ok;
	char answers[256];
} I;

/* ------------------------------------------------------------------ helpers */

static char *run_backend(const char *const *args, int *status)
{
	/* STRATA_INSTALL_BACKEND: run the backend directly (tests, as root). */
	const char *direct = g_getenv("STRATA_INSTALL_BACKEND");
	GPtrArray *argv = g_ptr_array_new();
	if (!direct) {
		g_ptr_array_add(argv, "pkexec");
		g_ptr_array_add(argv, BACKEND);
	} else
		g_ptr_array_add(argv, (gpointer)direct);
	for (int i = 0; args[i]; i++)
		g_ptr_array_add(argv, (gpointer)args[i]);
	g_ptr_array_add(argv, NULL);
	char *out = NULL;
	int st = -1;
	g_spawn_sync(NULL, (char **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out,
		     NULL, &st, NULL);
	g_ptr_array_free(argv, TRUE);
	if (status)
		*status = st >= 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	return out;
}

static gboolean getpwnam_exists(const char *login)
{
	/* System accounts on the live system (daemon, _greetd ...) are taken. */
	return getpwnam(login) != NULL;
}

static char *human(guint64 bytes)
{
	return bytes >= 1000ULL * 1000 * 1000 * 1000 ? g_strdup_printf("%.1f TB", bytes / 1e12)
						      : g_strdup_printf("%.0f GB", bytes / 1e9);
}

static void set_error(const char *msg)
{
	gtk_label_set_text(GTK_LABEL(I.error), msg ? msg : "");
	gtk_widget_set_visible(I.error, msg && *msg);
}

static GtkWidget *page_box(const char *title, const char *text)
{
	GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_set_margin_start(b, 36);
	gtk_widget_set_margin_end(b, 36);
	gtk_widget_set_margin_top(b, 24);
	GtkWidget *t = gtk_label_new(title);
	gtk_style_context_add_class(gtk_widget_get_style_context(t), "strata-page-title");
	gtk_label_set_xalign(GTK_LABEL(t), 0);
	gtk_box_pack_start(GTK_BOX(b), t, FALSE, FALSE, 0);
	if (text) {
		GtkWidget *l = gtk_label_new(text);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
		gtk_label_set_max_width_chars(GTK_LABEL(l), 80);
		gtk_style_context_add_class(gtk_widget_get_style_context(l), "strata-sub");
		gtk_box_pack_start(GTK_BOX(b), l, FALSE, FALSE, 0);
	}
	return b;
}

static GtkWidget *labelled(GtkWidget *grid, int row, const char *label, GtkWidget *w)
{
	GtkWidget *l = gtk_label_new(label);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
	gtk_widget_set_hexpand(w, TRUE);
	gtk_grid_attach(GTK_GRID(grid), w, 1, row, 1, 1);
	return w;
}

static GtkWidget *secret_entry(void)
{
	GtkWidget *e = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(e), FALSE);
	gtk_entry_set_input_purpose(GTK_ENTRY(e), GTK_INPUT_PURPOSE_PASSWORD);
	return e;
}

/* ----------------------------------------------------------------- keyboard */

static void fill_from_evdev(GtkComboBoxText *cb, const char *section, const char *prefix)
{
	char *f = NULL;
	if (!g_file_get_contents("/usr/share/X11/xkb/rules/evdev.lst", &f, NULL, NULL))
		return;
	char **lines = g_strsplit(f, "\n", 0);
	gboolean in = FALSE;
	for (int i = 0; lines[i]; i++) {
		if (lines[i][0] == '!') {
			in = g_str_has_prefix(lines[i] + 2, section);
			continue;
		}
		char id[64], name[200];
		if (!in || sscanf(lines[i], " %63s %199[^\n]", id, name) != 2)
			continue;
		if (prefix) {
			if (!g_str_has_prefix(name, prefix))
				continue;
			gtk_combo_box_text_append(cb, id, name + strlen(prefix));
		} else
			gtk_combo_box_text_append(cb, id, name);
	}
	g_strfreev(lines);
	g_free(f);
}

static void layout_changed(GtkComboBox *cb, gpointer d)
{
	(void)d;
	const char *id = gtk_combo_box_get_active_id(cb);
	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(I.variant));
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(I.variant), "", "standard");
	if (id) {
		char *prefix = g_strdup_printf("%s: ", id);
		fill_from_evdev(GTK_COMBO_BOX_TEXT(I.variant), "variant", prefix);
		g_free(prefix);
	}
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(I.variant), "");
}

/* Try the layout right away: the live session takes it too. */
static void keyboard_try(void)
{
	const char *l = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.layout));
	const char *v = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.variant));
	if (!l)
		return;
	strata_config_write_user("keyboard", "layout", l);
	strata_config_write_user("keyboard", "variant", v ? v : "");
	const char *argv[] = { "strata-ctl", "reload", NULL };
	g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
		      NULL, NULL, NULL, NULL);
}

static void kb_try_cb(GtkComboBox *cb, gpointer d)
{
	(void)cb; (void)d;
	keyboard_try();
}

static GtkWidget *build_keyboard(void)
{
	GtkWidget *b = page_box("KEYBOARD", "Which keyboard do you type on? Try it in the field below.");
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g), 16);
	I.layout = labelled(g, 0, "Layout", gtk_combo_box_text_new());
	fill_from_evdev(GTK_COMBO_BOX_TEXT(I.layout), "layout", NULL);
	I.variant = labelled(g, 1, "Variant", gtk_combo_box_text_new());
	g_signal_connect(I.layout, "changed", G_CALLBACK(layout_changed), NULL);
	char **cur = g_strsplit(strata_config_get(&I.cfg, "keyboard", "layout", "us"), ",", 2);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(I.layout), cur[0]);
	g_strfreev(cur);
	g_signal_connect(I.layout, "changed", G_CALLBACK(kb_try_cb), NULL);
	g_signal_connect(I.variant, "changed", G_CALLBACK(kb_try_cb), NULL);
	GtkWidget *test = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(test), "type here: áéőü @ # €");
	labelled(g, 2, "Test", test);
	gtk_box_pack_start(GTK_BOX(b), g, FALSE, FALSE, 12);
	return b;
}

/* --------------------------------------------------------------------- disk */

static const char *disk_field(int i, int f, char *buf, size_t n)
{
	char **p = g_strsplit(I.disk_lines->pdata[i], "|", 5);
	g_strlcpy(buf, g_strv_length(p) > (guint)f ? p[f] : "", n);
	g_strfreev(p);
	return buf;
}

static int selected_disk(void)
{
	GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(I.disks));
	return r ? gtk_list_box_row_get_index(r) : -1;
}

static void disk_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer d)
{
	(void)lb; (void)d;
	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(I.part_combo));
	if (!row)
		return;
	char dev[64], fr[32];
	int i = gtk_list_box_row_get_index(row);
	disk_field(i, 0, dev, sizeof dev);
	guint64 free = g_ascii_strtoull(disk_field(i, 4, fr, sizeof fr), NULL, 10);
	char *fh = human(free), *t = g_strdup_printf("Use the free space (%s), keep everything else", fh);
	gtk_button_set_label(GTK_BUTTON(I.mode_free), t);
	g_free(fh);
	g_free(t);
	gtk_widget_set_sensitive(I.mode_free, free >= 12ULL * 1000 * 1000 * 1000);
	const char *args[] = { "parts", dev, NULL };
	char *out = run_backend(args, NULL);
	char **lines = g_strsplit(out ? out : "", "\n", 0);
	int n = 0;
	for (int k = 0; lines[k]; k++) {
		char **f = g_strsplit(lines[k], "|", 4);
		if (g_strv_length(f) == 4) {
			char *sz = human(g_ascii_strtoull(f[1], NULL, 10));
			char *l = g_strdup_printf("%s  ·  %s  ·  %s%s%s", f[0], sz, *f[2] ? f[2] : "empty",
						  *f[3] ? "  ·  " : "", f[3]);
			gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(I.part_combo), f[0], l);
			g_free(l);
			g_free(sz);
			n++;
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	g_free(out);
	gtk_combo_box_set_active(GTK_COMBO_BOX(I.part_combo), n ? 0 : -1);
	gtk_widget_set_sensitive(I.mode_part, n > 0);
	gtk_widget_set_sensitive(I.part_combo, n > 0);
	if (!gtk_widget_get_sensitive(I.mode_free) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.mode_free)))
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(I.mode_erase), TRUE);
}

static void encrypt_toggled(GtkToggleButton *t, gpointer d)
{
	(void)d;
	gtk_widget_set_visible(I.pass_box, gtk_toggle_button_get_active(t));
}

static void mode_toggled(GtkToggleButton *t, gpointer d)
{
	(void)t; (void)d;
	/* Encryption needs a separate /boot: not inside one existing partition. */
	gboolean part = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.mode_part));
	gtk_widget_set_sensitive(I.encrypt, !part);
	if (part)
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(I.encrypt), FALSE);
}

static void load_disks(void)
{
	const char *args[] = { "disks", NULL };
	int st;
	char *out = run_backend(args, &st);
	if (I.disk_lines)
		g_ptr_array_free(I.disk_lines, TRUE);
	I.disk_lines = g_ptr_array_new_with_free_func(g_free);
	GList *kids = gtk_container_get_children(GTK_CONTAINER(I.disks));
	for (GList *k = kids; k; k = k->next)
		gtk_widget_destroy(k->data);
	g_list_free(kids);
	char **lines = g_strsplit(out ? out : "", "\n", 0);
	for (int i = 0; lines[i]; i++) {
		char **f = g_strsplit(lines[i], "|", 5);
		if (g_strv_length(f) == 5) {
			g_ptr_array_add(I.disk_lines, g_strdup(lines[i]));
			char *sz = human(g_ascii_strtoull(f[1], NULL, 10));
			char *t = g_strdup_printf("%s   %s   %s%s%s", f[2], sz, f[0], *f[3] ? "  ·  " : "", f[3]);
			GtkWidget *l = gtk_label_new(t);
			gtk_label_set_xalign(GTK_LABEL(l), 0);
			gtk_widget_set_margin_top(l, 6);
			gtk_widget_set_margin_bottom(l, 6);
			gtk_list_box_insert(GTK_LIST_BOX(I.disks), l, -1);
			g_free(t);
			g_free(sz);
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	g_free(out);
	gtk_widget_show_all(I.disks);
	if (I.disk_lines->len == 0)
		set_error(st == 126 || st == 127 ? "The disks cannot be read without an administrator password."
						 : "No disk of 12 GB or more was found (the one STRATA runs from is not offered).");
	else
		gtk_list_box_select_row(GTK_LIST_BOX(I.disks), gtk_list_box_get_row_at_index(GTK_LIST_BOX(I.disks), 0));
}

static GtkWidget *build_disk(void)
{
	GtkWidget *b = page_box("DISK", "Where should STRATA go? It needs 12 GB; 20 GB or more leaves room for your files.");
	I.disks = gtk_list_box_new();
	gtk_style_context_add_class(gtk_widget_get_style_context(I.disks), "strata-list");
	g_signal_connect(I.disks, "row-selected", G_CALLBACK(disk_selected), NULL);
	gtk_box_pack_start(GTK_BOX(b), I.disks, FALSE, FALSE, 4);
	I.mode_erase = gtk_radio_button_new_with_label(NULL, "Erase the whole disk and use it for STRATA");
	I.mode_free = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(I.mode_erase), "Use the free space");
	I.mode_part = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(I.mode_erase), "Replace this partition (it is erased):");
	g_signal_connect(I.mode_part, "toggled", G_CALLBACK(mode_toggled), NULL);
	I.part_combo = gtk_combo_box_text_new();
	gtk_box_pack_start(GTK_BOX(b), I.mode_erase, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(b), I.mode_free, FALSE, FALSE, 0);
	GtkWidget *pr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(pr), I.mode_part, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(pr), I.part_combo, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(b), pr, FALSE, FALSE, 0);
	GtkWidget *note = gtk_label_new("STRATA does not shrink other systems' partitions. To keep Windows on the same disk, "
					"make free space first (Windows: Disk Management › Shrink Volume; or GParted).");
	gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
	gtk_label_set_xalign(GTK_LABEL(note), 0);
	gtk_style_context_add_class(gtk_widget_get_style_context(note), "strata-sub");
	gtk_box_pack_start(GTK_BOX(b), note, FALSE, FALSE, 4);
	I.encrypt = gtk_check_button_new_with_label("Encrypt the disk: without the passphrase nobody can read it, even with the disk in hand");
	g_signal_connect(I.encrypt, "toggled", G_CALLBACK(encrypt_toggled), NULL);
	gtk_box_pack_start(GTK_BOX(b), I.encrypt, FALSE, FALSE, 4);
	I.pass_box = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(I.pass_box), 8);
	gtk_grid_set_column_spacing(GTK_GRID(I.pass_box), 16);
	gtk_widget_set_margin_start(I.pass_box, 28);
	I.pass1 = labelled(I.pass_box, 0, "Passphrase", secret_entry());
	I.pass2 = labelled(I.pass_box, 1, "Again", secret_entry());
	GtkWidget *pn = gtk_label_new("Asked at every start. If it is lost, so are the files: write it down somewhere safe.");
	gtk_style_context_add_class(gtk_widget_get_style_context(pn), "strata-sub");
	gtk_label_set_xalign(GTK_LABEL(pn), 0);
	gtk_grid_attach(GTK_GRID(I.pass_box), pn, 0, 2, 2, 1);
	gtk_widget_set_no_show_all(I.pass_box, TRUE);
	gtk_box_pack_start(GTK_BOX(b), I.pass_box, FALSE, FALSE, 0);
	I.swap = gtk_check_button_new_with_label("Make hibernation possible (a swap file as large as the memory)");
	gtk_box_pack_start(GTK_BOX(b), I.swap, FALSE, FALSE, 4);
	return b;
}

/* ---------------------------------------------------------------------- you */

static char *ascii_word(const char *s, gboolean first_only)
{
	char *a = g_str_to_ascii(s, NULL);
	GString *o = g_string_new(NULL);
	for (const char *p = a; *p && o->len < 24; p++) {
		if (*p == ' ' && first_only)
			break;
		if (g_ascii_isalnum(*p))
			g_string_append_c(o, g_ascii_tolower(*p));
	}
	g_free(a);
	if (o->len && g_ascii_isdigit(o->str[0]))
		g_string_prepend_c(o, 'u');
	return g_string_free(o, FALSE);
}

static void name_changed(GtkEditable *e, gpointer d)
{
	(void)e; (void)d;
	char *login = ascii_word(gtk_entry_get_text(GTK_ENTRY(I.fullname)), TRUE);
	if (!I.login_edited) {
		g_signal_handlers_block_matched(I.login, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, GINT_TO_POINTER(1));
		gtk_entry_set_text(GTK_ENTRY(I.login), login);
		g_signal_handlers_unblock_matched(I.login, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, GINT_TO_POINTER(1));
	}
	if (!I.host_edited) {
		const char *l = gtk_entry_get_text(GTK_ENTRY(I.login));
		char *h = *l ? g_strdup_printf("%s-pc", l) : g_strdup("strata");
		g_signal_handlers_block_matched(I.hostname, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, GINT_TO_POINTER(2));
		gtk_entry_set_text(GTK_ENTRY(I.hostname), h);
		g_signal_handlers_unblock_matched(I.hostname, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, GINT_TO_POINTER(2));
		g_free(h);
	}
	g_free(login);
}

static void edited(GtkEditable *e, gpointer which)
{
	(void)e;
	if (GPOINTER_TO_INT(which) == 1)
		I.login_edited = TRUE;
	else
		I.host_edited = TRUE;
}

static GtkWidget *build_you(void)
{
	GtkWidget *b = page_box("YOU", "Your account on the installed system. You are its administrator: your password also "
				       "approves installing software and system changes.");
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 10);
	gtk_grid_set_column_spacing(GTK_GRID(g), 16);
	I.fullname = labelled(g, 0, "Your name", gtk_entry_new());
	I.login = labelled(g, 1, "User name", gtk_entry_new());
	I.pw1 = labelled(g, 2, "Password", secret_entry());
	I.pw2 = labelled(g, 3, "Again", secret_entry());
	I.hostname = labelled(g, 4, "Computer name", gtk_entry_new());
	gtk_entry_set_text(GTK_ENTRY(I.hostname), "strata");
	g_signal_connect(I.fullname, "changed", G_CALLBACK(name_changed), NULL);
	g_signal_connect(I.login, "changed", G_CALLBACK(edited), GINT_TO_POINTER(1));
	g_signal_connect(I.hostname, "changed", G_CALLBACK(edited), GINT_TO_POINTER(2));
	I.tz = labelled(g, 5, "Time zone", gtk_combo_box_text_new_with_entry());
	char *zones = NULL;
	const char *argv[] = { "timedatectl", "list-timezones", NULL };
	g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &zones, NULL,
		     NULL, NULL);
	if (!zones || !*zones) {
		/* No timedated (it is socket-activated; a broken bus): read tzdata. */
		g_free(zones);
		GString *z = g_string_new("UTC\n");
		char *tab = NULL;
		if (g_file_get_contents("/usr/share/zoneinfo/zone1970.tab", &tab, NULL, NULL)) {
			char **lines = g_strsplit(tab, "\n", 0);
			for (int i = 0; lines[i]; i++) {
				char **f = lines[i][0] == '#' ? NULL : g_strsplit(lines[i], "\t", 4);
				if (f && g_strv_length(f) >= 3)
					g_string_append_printf(z, "%s\n", f[2]);
				g_strfreev(f);
			}
			g_strfreev(lines);
			g_free(tab);
		}
		zones = g_string_free(z, FALSE);
	}
	char **zl = g_strsplit(zones, "\n", 0);
	for (int i = 0; zl[i]; i++)
		if (*zl[i])
			gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(I.tz), zl[i], zl[i]);
	g_strfreev(zl);
	g_free(zones);
	char *cur = NULL;
	if (g_file_get_contents("/etc/timezone", &cur, NULL, NULL))
		g_strstrip(cur);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(I.tz), cur && *cur ? cur : "UTC");
	g_free(cur);
	GtkEntryCompletion *c = gtk_entry_completion_new();
	gtk_entry_completion_set_model(c, gtk_combo_box_get_model(GTK_COMBO_BOX(I.tz)));
	gtk_entry_completion_set_text_column(c, 0);
	gtk_entry_set_completion(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(I.tz))), c);
	I.autologin = gtk_check_button_new_with_label("Start without asking for my password");
	gtk_grid_attach(GTK_GRID(g), I.autologin, 1, 6, 1, 1);
	gtk_box_pack_start(GTK_BOX(b), g, FALSE, FALSE, 12);
	return b;
}

/* -------------------------------------------------------------------- check */

static const char *mode_id(void)
{
	return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.mode_free)) ? "free"
	       : gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.mode_part)) ? "partition" : "erase";
}

static void build_summary(void)
{
	char dev[64], model[160], sz[32];
	int d = selected_disk();
	disk_field(d, 0, dev, sizeof dev);
	disk_field(d, 2, model, sizeof model);
	char *size = human(g_ascii_strtoull(disk_field(d, 1, sz, sizeof sz), NULL, 10));
	const char *mode = mode_id();
	const char *part = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.part_combo));
	char *where = !strcmp(mode, "erase") ? g_strdup_printf("Everything on %s (%s, %s) is deleted.", model, size, dev)
		      : !strcmp(mode, "free") ? g_strdup_printf("The free space of %s (%s) is used; nothing else changes.", model, dev)
					      : g_strdup_printf("Partition %s is erased; the rest of %s stays.", part, dev);
	const char *tz = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.tz));
	char *s = g_strdup_printf(
		"%s\n\nAccount: %s (%s), administrator%s\nComputer name: %s\nKeyboard: %s%s%s\nTime zone: %s\n"
		"Encryption: %s\nHibernation: %s\nBoot: %s\n\nInstalling takes 10 to 40 minutes on older computers.",
		where, gtk_entry_get_text(GTK_ENTRY(I.fullname)), gtk_entry_get_text(GTK_ENTRY(I.login)),
		gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.autologin)) ? ", starts without the password" : "",
		gtk_entry_get_text(GTK_ENTRY(I.hostname)), gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(I.layout)),
		*gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.variant)) ? ", " : "",
		*gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.variant)) ? gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.variant)) : "",
		tz ? tz : gtk_entry_get_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(I.tz)))),
		gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.encrypt)) ? "yes (LUKS2)" : "no",
		gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.swap)) ? "yes" : "no",
		g_file_test("/sys/firmware/efi", G_FILE_TEST_IS_DIR) ? "UEFI" : "BIOS");
	gtk_label_set_text(GTK_LABEL(I.summary), s);
	gtk_button_set_label(GTK_BUTTON(I.confirm), !strcmp(mode, "free") ? "I have a backup of anything important on this disk"
						     : "I have copied everything I need from it");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(I.confirm), FALSE);
	g_free(s);
	g_free(where);
	g_free(size);
}

static void confirm_toggled(GtkToggleButton *t, gpointer d)
{
	(void)d;
	if (I.page == P_CHECK)
		gtk_widget_set_sensitive(I.next, gtk_toggle_button_get_active(t));
}

static GtkWidget *build_check(void)
{
	GtkWidget *b = page_box("CHECK", "Nothing has changed on your disks yet.");
	I.summary = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(I.summary), 0);
	gtk_label_set_line_wrap(GTK_LABEL(I.summary), TRUE);
	gtk_label_set_selectable(GTK_LABEL(I.summary), TRUE);
	gtk_box_pack_start(GTK_BOX(b), I.summary, FALSE, FALSE, 8);
	I.confirm = gtk_check_button_new_with_label("");
	g_signal_connect(I.confirm, "toggled", G_CALLBACK(confirm_toggled), NULL);
	gtk_box_pack_start(GTK_BOX(b), I.confirm, FALSE, FALSE, 8);
	return b;
}

/* ------------------------------------------------------------------ install */

struct job {
	GSubprocess *p;
	GDataInputStream *in;
};

static void show_page(int p);

static void finished(GObject *src, GAsyncResult *res, gpointer d)
{
	struct job *j = d;
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	I.installing = FALSE;
	I.done_ok = g_subprocess_get_if_exited(j->p) && g_subprocess_get_exit_status(j->p) == 0;
	g_object_unref(j->in);
	g_object_unref(j->p);
	g_free(j);
	g_unlink(I.answers);
	show_page(P_DONE);
}

static void line_cb(GObject *src, GAsyncResult *res, gpointer d)
{
	struct job *j = d;
	char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, NULL, NULL);
	if (!line) {
		g_subprocess_wait_async(j->p, NULL, finished, j);
		return;
	}
	GtkTextIter end;
	gtk_text_buffer_get_end_iter(I.log, &end);
	if (g_str_has_prefix(line, "P ")) {
		char *rest = NULL;
		double pct = g_ascii_strtod(line + 2, &rest);
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(I.bar), CLAMP(pct / 100.0, 0, 1));
		gtk_label_set_text(GTK_LABEL(I.status), rest ? g_strstrip(rest) : "");
	} else if (g_str_has_prefix(line, "E ")) {
		gtk_label_set_text(GTK_LABEL(I.status), line + 2);
	}
	gtk_text_buffer_insert(I.log, &end, line, -1);
	gtk_text_buffer_insert(I.log, &end, "\n", 1);
	g_free(line);
	g_data_input_stream_read_line_async(j->in, G_PRIORITY_DEFAULT, NULL, line_cb, j);
}

static void start_install(void)
{
	char dev[64];
	disk_field(selected_disk(), 0, dev, sizeof dev);
	const char *part = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.part_combo));
	const char *tz = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.tz));
	const char *lang = g_getenv("LANG");
	GString *a = g_string_new(NULL);
	g_string_append_printf(a, "MODE=%s\nDISK=%s\nPART=%s\nENCRYPT=%s\n", mode_id(), dev, part ? part : "",
			       gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.encrypt)) ? "yes" : "no");
	g_string_append_printf(a, "FULLNAME=%s\nLOGIN=%s\nHOSTNAME=%s\nTIMEZONE=%s\nLOCALE=%s\n",
			       gtk_entry_get_text(GTK_ENTRY(I.fullname)), gtk_entry_get_text(GTK_ENTRY(I.login)),
			       gtk_entry_get_text(GTK_ENTRY(I.hostname)),
			       tz ? tz : gtk_entry_get_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(I.tz)))),
			       lang && strstr(lang, "UTF-8") ? lang : "en_US.UTF-8");
	g_string_append_printf(a, "KEYMAP=%s\nKEYVARIANT=%s\nAUTOLOGIN=%s\nSWAPFILE=%s\n",
			       gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.layout)),
			       gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.variant)),
			       gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.autologin)) ? "yes" : "no",
			       gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.swap)) ? "yes" : "no");
	snprintf(I.answers, sizeof I.answers, "%s/strata-install.answers", g_get_user_runtime_dir());
	if (!g_file_set_contents(I.answers, a->str, -1, NULL)) {
		g_string_free(a, TRUE);
		set_error("Could not write the answers file");
		return;
	}
	g_chmod(I.answers, 0600);
	g_string_free(a, TRUE);

	const char *direct = g_getenv("STRATA_INSTALL_BACKEND");
	const char *argv[] = { direct ? direct : "pkexec", direct ? "install" : BACKEND, direct ? I.answers : "install",
			       direct ? NULL : I.answers, NULL };
	GError *e = NULL;
	GSubprocess *p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
						  G_SUBPROCESS_FLAGS_STDERR_MERGE, &e);
	if (!p) {
		set_error(e->message);
		g_error_free(e);
		return;
	}
	/* Passwords on standard input only (never in a file or argv). */
	GOutputStream *in = g_subprocess_get_stdin_pipe(p);
	const char *pw = gtk_entry_get_text(GTK_ENTRY(I.pw1));
	g_output_stream_write_all(in, pw, strlen(pw), NULL, NULL, NULL);
	g_output_stream_write_all(in, "\n", 1, NULL, NULL, NULL);
	if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.encrypt))) {
		const char *pp = gtk_entry_get_text(GTK_ENTRY(I.pass1));
		g_output_stream_write_all(in, pp, strlen(pp), NULL, NULL, NULL);
		g_output_stream_write_all(in, "\n", 1, NULL, NULL, NULL);
	}
	g_output_stream_close(in, NULL, NULL);
	struct job *j = g_new0(struct job, 1);
	j->p = p;
	j->in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(p));
	I.installing = TRUE;
	g_data_input_stream_read_line_async(j->in, G_PRIORITY_DEFAULT, NULL, line_cb, j);
}

static GtkWidget *build_install(void)
{
	GtkWidget *b = page_box("INSTALL", "You can keep using this live system meanwhile; do not turn the computer off.");
	I.bar = gtk_progress_bar_new();
	gtk_box_pack_start(GTK_BOX(b), I.bar, FALSE, FALSE, 12);
	I.status = gtk_label_new("starting…");
	gtk_label_set_xalign(GTK_LABEL(I.status), 0);
	gtk_box_pack_start(GTK_BOX(b), I.status, FALSE, FALSE, 0);
	GtkWidget *tv = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_CHAR);
	gtk_style_context_add_class(gtk_widget_get_style_context(tv), "strata-log");
	I.log = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
	GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
	gtk_widget_set_size_request(sc, -1, 200);
	gtk_container_add(GTK_CONTAINER(sc), tv);
	GtkWidget *ex = gtk_expander_new("Details");
	gtk_container_add(GTK_CONTAINER(ex), sc);
	gtk_box_pack_start(GTK_BOX(b), ex, TRUE, TRUE, 8);
	return b;
}

static GtkWidget *done_title, *done_text;

static GtkWidget *build_done(void)
{
	GtkWidget *b = page_box("DONE", NULL);
	done_title = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(done_title), 0);
	gtk_box_pack_start(GTK_BOX(b), done_title, FALSE, FALSE, 8);
	done_text = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(done_text), 0);
	gtk_label_set_line_wrap(GTK_LABEL(done_text), TRUE);
	gtk_label_set_selectable(GTK_LABEL(done_text), TRUE);
	gtk_box_pack_start(GTK_BOX(b), done_text, FALSE, FALSE, 0);
	return b;
}

/* -------------------------------------------------------------- navigation */

static gboolean validate(int p)
{
	set_error(NULL);
	if (p == P_DISK) {
		if (selected_disk() < 0) {
			set_error("Choose a disk.");
			return FALSE;
		}
		if (!strcmp(mode_id(), "partition") && !gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.part_combo))) {
			set_error("Choose the partition to replace.");
			return FALSE;
		}
		if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(I.encrypt))) {
			const char *a = gtk_entry_get_text(GTK_ENTRY(I.pass1)), *b = gtk_entry_get_text(GTK_ENTRY(I.pass2));
			if (strlen(a) < 8) {
				set_error("The passphrase needs at least 8 characters.");
				return FALSE;
			}
			if (strcmp(a, b)) {
				set_error("The two passphrases are different.");
				return FALSE;
			}
		}
	} else if (p == P_YOU) {
		const char *login = gtk_entry_get_text(GTK_ENTRY(I.login)), *host = gtk_entry_get_text(GTK_ENTRY(I.hostname));
		const char *full = gtk_entry_get_text(GTK_ENTRY(I.fullname));
		if (!*full || strpbrk(full, ":,")) {
			set_error("Write your name (without ':' or ',').");
			return FALSE;
		}
		if (!g_regex_match_simple("^[a-z][-a-z0-9_]{0,31}$", login, 0, 0)) {
			set_error("The user name starts with a small letter and uses a-z, 0-9, - and _.");
			return FALSE;
		}
		if (!strcmp(login, "root") || !strcmp(login, "strata") || getpwnam_exists(login)) {
			set_error("That user name is reserved; choose another.");
			return FALSE;
		}
		if (strlen(gtk_entry_get_text(GTK_ENTRY(I.pw1))) < 6) {
			set_error("The password needs at least 6 characters.");
			return FALSE;
		}
		if (strcmp(gtk_entry_get_text(GTK_ENTRY(I.pw1)), gtk_entry_get_text(GTK_ENTRY(I.pw2)))) {
			set_error("The two passwords are different.");
			return FALSE;
		}
		if (!g_regex_match_simple("^[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?$", host, 0, 0)) {
			set_error("The computer name uses letters, digits and '-' (not first or last).");
			return FALSE;
		}
		const char *tz = gtk_combo_box_get_active_id(GTK_COMBO_BOX(I.tz));
		char *zf = g_build_filename("/usr/share/zoneinfo", tz ? tz : gtk_entry_get_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(I.tz)))), NULL);
		gboolean ok = g_file_test(zf, G_FILE_TEST_IS_REGULAR);
		g_free(zf);
		if (!ok) {
			set_error("Choose a time zone from the list (type a city).");
			return FALSE;
		}
	}
	return TRUE;
}

static void show_page(int p)
{
	I.page = p;
	gtk_stack_set_visible_child(GTK_STACK(I.stack), gtk_stack_get_child_by_name(GTK_STACK(I.stack), step_names[p]));
	for (int i = 0; i < P_COUNT; i++) {
		GtkStyleContext *c = gtk_widget_get_style_context(I.steps[i]);
		if (i == p)
			gtk_style_context_add_class(c, "strata-step-current");
		else
			gtk_style_context_remove_class(c, "strata-step-current");
	}
	gtk_widget_set_visible(I.back, p > P_WELCOME && p < P_INSTALL);
	gtk_widget_set_sensitive(I.next, TRUE);
	gtk_button_set_label(GTK_BUTTON(I.next), p == P_CHECK ? "Install" : p == P_DONE ? (I.done_ok ? "Restart now" : "Close")
								     : "Next");
	gtk_widget_set_visible(I.next, p != P_INSTALL);
	if (p == P_DISK && !I.disk_lines)
		load_disks();
	if (p == P_CHECK) {
		build_summary();
		gtk_widget_set_sensitive(I.next, FALSE);
	}
	if (p == P_INSTALL)
		start_install();
	if (p == P_DONE) {
		gtk_label_set_text(GTK_LABEL(done_title), I.done_ok ? "STRATA is installed." : "The installation stopped.");
		gtk_label_set_text(GTK_LABEL(done_text),
				   I.done_ok ? "Take out the USB stick or disc, then restart. Your account is ready; the first start "
					       "takes a little longer while STRATA learns which files to read ahead."
					     : gtk_label_get_text(GTK_LABEL(I.status)));
	}
}

static void next_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	if (I.page == P_DONE) {
		if (I.done_ok) {
			const char *argv[] = { "systemctl", "reboot", NULL };
			g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
		}
		gtk_widget_destroy(I.win);
		return;
	}
	if (validate(I.page))
		show_page(I.page + 1);
}

static void back_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	set_error(NULL);
	if (I.page > P_WELCOME)
		show_page(I.page - 1);
}

static gboolean delete_event(GtkWidget *w, GdkEvent *e, gpointer d)
{
	(void)w; (void)e; (void)d;
	/* Closing mid-install would leave a half-written disk. */
	return I.installing;
}

static void load_css(void)
{
	GtkCssProvider *theme = gtk_css_provider_new(), *own = gtk_css_provider_new();
	char *tpath = g_build_filename(g_get_user_config_dir(), "gtk-3.0", "strata.css", NULL);
	if (g_file_test(tpath, G_FILE_TEST_EXISTS))
		gtk_css_provider_load_from_path(theme, tpath, NULL);
	g_free(tpath);
	const uint32_t *c = I.theme.color;
#define HEX(r) ((c[r] >> 16) & 0xff), ((c[r] >> 8) & 0xff), (c[r] & 0xff)
	char *css = g_strdup_printf(
		".strata-steps { padding: 10px 24px; border-bottom: 1px solid #%02x%02x%02x; background-color: #%02x%02x%02x; }\n"
		".strata-step { font-family: \"%s\"; font-size: 9pt; letter-spacing: 1px; color: #%02x%02x%02x; margin-right: 18px; }\n"
		".strata-step-current { color: #%02x%02x%02x; box-shadow: inset 0 -2px #%02x%02x%02x; }\n"
		".strata-page-title { font-family: \"%s\"; font-size: 15pt; letter-spacing: 1px; }\n"
		".strata-sub { color: #%02x%02x%02x; }\n"
		".strata-error { color: #%02x%02x%02x; }\n"
		".strata-bottom { padding: 10px 24px; border-top: 1px solid #%02x%02x%02x; }\n"
		".strata-list row:selected { background-color: #%02x%02x%02x; color: #%02x%02x%02x; box-shadow: inset 3px 0 #%02x%02x%02x; }\n"
		"textview.strata-log, textview.strata-log text { font-family: \"%s\"; font-size: 9pt; }\n",
		HEX(STRATA_COLOR_LINE), HEX(STRATA_COLOR_VOID), I.theme.font_mono, HEX(STRATA_COLOR_MUTED),
		HEX(STRATA_COLOR_TEXT), HEX(STRATA_COLOR_ACCENT), I.theme.font_mono, HEX(STRATA_COLOR_MUTED),
		HEX(STRATA_COLOR_CRIT), HEX(STRATA_COLOR_LINE), HEX(STRATA_COLOR_RIDGE), HEX(STRATA_COLOR_TEXT),
		HEX(STRATA_COLOR_ACCENT), I.theme.font_mono);
#undef HEX
	gtk_css_provider_load_from_data(own, css, -1, NULL);
	g_free(css);
	GdkScreen *s = gdk_screen_get_default();
	gtk_style_context_add_provider_for_screen(s, GTK_STYLE_PROVIDER(theme), GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
	gtk_style_context_add_provider_for_screen(s, GTK_STYLE_PROVIDER(own), GTK_STYLE_PROVIDER_PRIORITY_USER + 2);
}

int main(int argc, char **argv)
{
	gtk_init(&argc, &argv);
	strata_config_load(&I.cfg);
	char err[256];
	if (strata_theme_load(&I.theme, I.cfg.theme, I.cfg.accent, err, sizeof err) < 0)
		strata_theme_load(&I.theme, "basalt", NULL, err, sizeof err);
	load_css();
	I.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(I.win), "Install STRATA");
	gtk_window_set_default_size(GTK_WINDOW(I.win), 860, 600);
	g_signal_connect(I.win, "delete-event", G_CALLBACK(delete_event), NULL);
	g_signal_connect(I.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
	GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *steps = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_style_context_add_class(gtk_widget_get_style_context(steps), "strata-steps");
	for (int i = 0; i < P_COUNT; i++) {
		char t[48];
		snprintf(t, sizeof t, "%d %s", i + 1, step_names[i]);
		I.steps[i] = gtk_label_new(t);
		gtk_style_context_add_class(gtk_widget_get_style_context(I.steps[i]), "strata-step");
		gtk_box_pack_start(GTK_BOX(steps), I.steps[i], FALSE, FALSE, 0);
	}
	gtk_box_pack_start(GTK_BOX(outer), steps, FALSE, FALSE, 0);
	I.stack = gtk_stack_new();
	GtkWidget *welcome = page_box("INSTALL STRATA",
		"This puts the system you are using now onto this computer's disk. Five short steps: keyboard, disk, "
		"your account, a last check, then the copy.\n\n"
		"You need a disk of 12 GB or more (20 GB is comfortable). Plug in the charger on a laptop. "
		"Nothing changes on your disks until you press Install on the CHECK page.");
	gtk_stack_add_named(GTK_STACK(I.stack), welcome, step_names[P_WELCOME]);
	gtk_stack_add_named(GTK_STACK(I.stack), build_keyboard(), step_names[P_KEYBOARD]);
	gtk_stack_add_named(GTK_STACK(I.stack), build_disk(), step_names[P_DISK]);
	gtk_stack_add_named(GTK_STACK(I.stack), build_you(), step_names[P_YOU]);
	gtk_stack_add_named(GTK_STACK(I.stack), build_check(), step_names[P_CHECK]);
	gtk_stack_add_named(GTK_STACK(I.stack), build_install(), step_names[P_INSTALL]);
	gtk_stack_add_named(GTK_STACK(I.stack), build_done(), step_names[P_DONE]);
	gtk_box_pack_start(GTK_BOX(outer), I.stack, TRUE, TRUE, 0);
	GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_style_context_add_class(gtk_widget_get_style_context(bottom), "strata-bottom");
	I.error = gtk_label_new("");
	gtk_style_context_add_class(gtk_widget_get_style_context(I.error), "strata-error");
	gtk_label_set_xalign(GTK_LABEL(I.error), 0);
	gtk_label_set_line_wrap(GTK_LABEL(I.error), TRUE);
	gtk_widget_set_no_show_all(I.error, TRUE);
	gtk_box_pack_start(GTK_BOX(bottom), I.error, TRUE, TRUE, 0);
	I.back = gtk_button_new_with_label("Back");
	I.next = gtk_button_new_with_label("Next");
	gtk_style_context_add_class(gtk_widget_get_style_context(I.next), "suggested-action");
	g_signal_connect(I.back, "clicked", G_CALLBACK(back_clicked), NULL);
	g_signal_connect(I.next, "clicked", G_CALLBACK(next_clicked), NULL);
	gtk_box_pack_end(GTK_BOX(bottom), I.next, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(bottom), I.back, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(outer), bottom, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(I.win), outer);
	gtk_widget_show_all(I.win);
	int start = P_WELCOME;
	for (int i = 1; i < argc; i++) /* --page NAME: tests jump to a page */
		if (!strcmp(argv[i], "--page") && i + 1 < argc)
			for (int k = 0; k < P_COUNT; k++)
				if (!g_ascii_strcasecmp(argv[i + 1], step_names[k]))
					start = k;
	show_page(start);
	gtk_main();
	return I.done_ok ? 0 : 1;
}
