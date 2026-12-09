// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "settings.h"

struct settings S;

/* ------------------------------------------------------------- search index */

struct hit {
	char *label, *keywords;
	int page;
	GtkWidget *row;
};
static GPtrArray *index_rows; /* struct hit * */
static int building_page = -1;

void search_add(const char *label, const char *keywords, GtkWidget *row)
{
	if (!index_rows)
		index_rows = g_ptr_array_new();
	struct hit *h = g_new0(struct hit, 1);
	h->label = g_utf8_casefold(label, -1);
	h->keywords = g_utf8_casefold(keywords ? keywords : "", -1);
	h->page = building_page;
	h->row = row;
	g_ptr_array_add(index_rows, h);
	g_object_set_data_full(G_OBJECT(row), "strata-label", g_strdup(label), g_free);
}

const char *current_page_id(void)
{
	return S.current >= 0 ? pages[S.current].id : "";
}

/* ----------------------------------------------------------------- layout */

GtkWidget *page_new(const char *title, const char *subtitle)
{
	GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_margin_start(col, 28);
	gtk_widget_set_margin_end(col, 28);
	gtk_widget_set_margin_top(col, 18);
	gtk_widget_set_margin_bottom(col, 28);
	GtkWidget *t = gtk_label_new(title);
	gtk_style_context_add_class(gtk_widget_get_style_context(t), "strata-page-title");
	gtk_label_set_xalign(GTK_LABEL(t), 0);
	gtk_box_pack_start(GTK_BOX(col), t, FALSE, FALSE, 0);
	if (subtitle) {
		GtkWidget *st = gtk_label_new(subtitle);
		gtk_style_context_add_class(gtk_widget_get_style_context(st), "strata-sub");
		gtk_label_set_xalign(GTK_LABEL(st), 0);
		gtk_label_set_line_wrap(GTK_LABEL(st), TRUE);
		gtk_box_pack_start(GTK_BOX(col), st, FALSE, FALSE, 4);
	}
	gtk_container_add(GTK_CONTAINER(scroll), col);
	g_object_set_data(G_OBJECT(scroll), "strata-column", col);
	return scroll;
}

static GtkWidget *column_of(GtkWidget *page)
{
	GtkWidget *c = g_object_get_data(G_OBJECT(page), "strata-column");
	return c ? c : page;
}

GtkWidget *section_new(GtkWidget *page, const char *title)
{
	GtkWidget *col = column_of(page);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *t = gtk_label_new(title);
	gtk_style_context_add_class(gtk_widget_get_style_context(t), "strata-section");
	gtk_label_set_xalign(GTK_LABEL(t), 0);
	gtk_box_pack_start(GTK_BOX(box), t, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	GtkWidget *rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(box), rows, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(col), box, FALSE, FALSE, 0);
	g_object_set_data(G_OBJECT(rows), "strata-title", (gpointer)title);
	return rows;
}

GtkWidget *row_new(GtkWidget *section, const char *label, const char *sub, GtkWidget *control)
{
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_style_context_add_class(gtk_widget_get_style_context(row), "strata-row");
	GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
	GtkWidget *l = gtk_label_new(label);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
	gtk_box_pack_start(GTK_BOX(left), l, FALSE, FALSE, 0);
	GtkWidget *sl = gtk_label_new(sub ? sub : "");
	gtk_style_context_add_class(gtk_widget_get_style_context(sl), "strata-sub");
	gtk_label_set_xalign(GTK_LABEL(sl), 0);
	gtk_label_set_line_wrap(GTK_LABEL(sl), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(sl), 60);
	gtk_box_pack_start(GTK_BOX(left), sl, FALSE, FALSE, 0);
	gtk_widget_set_no_show_all(sl, sub == NULL || !*sub);
	g_object_set_data(G_OBJECT(row), "strata-sub", sl);
	g_object_set_data(G_OBJECT(row), "strata-main", l);
	gtk_box_pack_start(GTK_BOX(row), left, TRUE, TRUE, 0);
	if (control) {
		gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
		gtk_box_pack_end(GTK_BOX(row), control, FALSE, FALSE, 0);
		g_object_set_data(G_OBJECT(row), "strata-control", control);
	}
	gtk_box_pack_start(GTK_BOX(section), row, FALSE, FALSE, 0);
	const char *sect = g_object_get_data(G_OBJECT(section), "strata-title");
	if (building_page >= 0)
		search_add(label, sect, row);
	return row;
}

void row_set_sub(GtkWidget *row, const char *sub)
{
	GtkWidget *sl = g_object_get_data(G_OBJECT(row), "strata-sub");
	if (!sl)
		return;
	gtk_label_set_text(GTK_LABEL(sl), sub ? sub : "");
	gtk_widget_set_no_show_all(sl, FALSE);
	gtk_widget_set_visible(sl, sub && *sub);
}

GtkWidget *row_switch(GtkWidget *section, const char *label, const char *sub, gboolean on,
		      gboolean (*changed)(GtkSwitch *, gboolean, gpointer), gpointer data)
{
	GtkWidget *sw = gtk_switch_new();
	gtk_switch_set_active(GTK_SWITCH(sw), on);
	if (changed)
		g_signal_connect(sw, "state-set", G_CALLBACK(changed), data);
	row_new(section, label, sub, sw);
	return sw;
}

GtkWidget *row_combo(GtkWidget *section, const char *label, const char *sub, const char *const *ids,
		     const char *const *labels, const char *active, void (*changed)(GtkComboBox *, gpointer),
		     gpointer data)
{
	GtkWidget *cb = gtk_combo_box_text_new();
	for (int i = 0; ids && ids[i]; i++)
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(cb), ids[i], labels ? labels[i] : ids[i]);
	if (active)
		gtk_combo_box_set_active_id(GTK_COMBO_BOX(cb), active);
	if (changed)
		g_signal_connect(cb, "changed", G_CALLBACK(changed), data);
	row_new(section, label, sub, cb);
	return cb;
}

GtkWidget *row_scale(GtkWidget *section, const char *label, const char *sub, double min, double max, double step,
		     double value, void (*changed)(GtkRange *, gpointer), gpointer data)
{
	GtkWidget *sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, min, max, step);
	gtk_range_set_value(GTK_RANGE(sc), value);
	gtk_widget_set_size_request(sc, 220, -1);
	gtk_scale_set_value_pos(GTK_SCALE(sc), GTK_POS_LEFT);
	if (changed)
		g_signal_connect(sc, "value-changed", G_CALLBACK(changed), data);
	row_new(section, label, sub, sc);
	return sc;
}

GtkWidget *row_button(GtkWidget *section, const char *label, const char *sub, const char *button,
		      void (*clicked)(GtkButton *, gpointer), gpointer data)
{
	GtkWidget *b = gtk_button_new_with_label(button);
	if (clicked)
		g_signal_connect(b, "clicked", G_CALLBACK(clicked), data);
	row_new(section, label, sub, b);
	return b;
}

GtkWidget *row_value(GtkWidget *section, const char *label, const char *value)
{
	GtkWidget *v = gtk_label_new(value ? value : "");
	gtk_style_context_add_class(gtk_widget_get_style_context(v), "strata-value");
	gtk_label_set_selectable(GTK_LABEL(v), TRUE);
	gtk_label_set_xalign(GTK_LABEL(v), 1);
	gtk_label_set_ellipsize(GTK_LABEL(v), PANGO_ELLIPSIZE_MIDDLE);
	gtk_label_set_max_width_chars(GTK_LABEL(v), 48);
	row_new(section, label, NULL, v);
	return v;
}

GtkWidget *note_new(GtkWidget *section, const char *text)
{
	GtkWidget *l = gtk_label_new(text);
	gtk_style_context_add_class(gtk_widget_get_style_context(l), "strata-sub");
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
	gtk_widget_set_margin_top(l, 4);
	gtk_widget_set_margin_bottom(l, 4);
	gtk_box_pack_start(GTK_BOX(section), l, FALSE, FALSE, 0);
	return l;
}

/* AUTO  FULL  LITE  STILL: linked toggle buttons, one active. */
struct seg {
	void (*changed)(const char *, gpointer);
	gpointer data;
	gboolean busy;
};

static void seg_toggled(GtkToggleButton *b, gpointer data)
{
	GtkWidget *box = data;
	struct seg *sg = g_object_get_data(G_OBJECT(box), "strata-seg");
	if (sg->busy || !gtk_toggle_button_get_active(b))
		return;
	sg->busy = TRUE;
	GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
	for (GList *k = kids; k; k = k->next)
		if (k->data != b)
			gtk_toggle_button_set_active(k->data, FALSE);
	g_list_free(kids);
	sg->busy = FALSE;
	if (sg->changed)
		sg->changed(g_object_get_data(G_OBJECT(b), "strata-id"), sg->data);
}

static gboolean seg_guard(GtkWidget *w, GdkEventButton *e, gpointer d)
{
	(void)e; (void)d;
	/* An active segment cannot be switched off by clicking it again. */
	return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w));
}

GtkWidget *segmented_new(const char *const *ids, const char *const *labels, const char *active,
			 void (*changed)(const char *id, gpointer), gpointer data)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_style_context_add_class(gtk_widget_get_style_context(box), "linked");
	gtk_style_context_add_class(gtk_widget_get_style_context(box), "strata-seg");
	struct seg *sg = g_new0(struct seg, 1);
	sg->changed = changed;
	sg->data = data;
	g_object_set_data_full(G_OBJECT(box), "strata-seg", sg, g_free);
	for (int i = 0; ids[i]; i++) {
		GtkWidget *b = gtk_toggle_button_new_with_label(labels ? labels[i] : ids[i]);
		g_object_set_data(G_OBJECT(b), "strata-id", (gpointer)ids[i]);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), active && !strcmp(active, ids[i]));
		g_signal_connect(b, "toggled", G_CALLBACK(seg_toggled), box);
		g_signal_connect(b, "button-press-event", G_CALLBACK(seg_guard), NULL);
		gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
	}
	return box;
}

void segmented_set(GtkWidget *box, const char *id)
{
	struct seg *sg = g_object_get_data(G_OBJECT(box), "strata-seg");
	sg->busy = TRUE;
	GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
	for (GList *k = kids; k; k = k->next)
		gtk_toggle_button_set_active(k->data, id && !strcmp(g_object_get_data(G_OBJECT(k->data), "strata-id"), id));
	g_list_free(kids);
	sg->busy = FALSE;
}

void box_clear(GtkWidget *box)
{
	GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
	for (GList *k = kids; k; k = k->next)
		gtk_widget_destroy(k->data);
	g_list_free(kids);
}

/* ---------------------------------------------------------------- feedback */

static gboolean toast_hide(gpointer d)
{
	(void)d;
	S.toast_timer = 0;
	gtk_revealer_set_reveal_child(GTK_REVEALER(S.toast), FALSE);
	return G_SOURCE_REMOVE;
}

void toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	char *msg = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	gtk_label_set_text(GTK_LABEL(S.toast_label), msg);
	g_free(msg);
	gtk_revealer_set_reveal_child(GTK_REVEALER(S.toast), TRUE);
	if (S.toast_timer)
		g_source_remove(S.toast_timer);
	S.toast_timer = g_timeout_add_seconds(6, toast_hide, NULL);
}

gboolean confirm(const char *title, const char *text, const char *yes)
{
	GtkWidget *d = gtk_message_dialog_new(S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
					      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", title);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", text);
	gtk_dialog_add_buttons(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL, yes, GTK_RESPONSE_ACCEPT, NULL);
	gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
	gboolean ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
	gtk_widget_destroy(d);
	return ok;
}

gboolean form_dialog(const char *title, const char *text, const char *ok, int n, const char *const *labels,
		     const gboolean *secret, const char *const *initial, char **values)
{
	GtkWidget *d = gtk_dialog_new_with_buttons(title, S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
						   "Cancel", GTK_RESPONSE_CANCEL, ok, GTK_RESPONSE_ACCEPT, NULL);
	gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
	GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
	gtk_container_set_border_width(GTK_CONTAINER(area), 16);
	gtk_box_set_spacing(GTK_BOX(area), 10);
	if (text) {
		GtkWidget *l = gtk_label_new(text);
		gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
		gtk_label_set_max_width_chars(GTK_LABEL(l), 50);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		gtk_box_pack_start(GTK_BOX(area), l, FALSE, FALSE, 0);
	}
	GtkWidget *grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
	GtkWidget *entries[8];
	for (int i = 0; i < n && i < 8; i++) {
		GtkWidget *l = gtk_label_new(labels[i]);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		entries[i] = gtk_entry_new();
		gtk_widget_set_hexpand(entries[i], TRUE);
		gtk_entry_set_activates_default(GTK_ENTRY(entries[i]), TRUE);
		if (secret && secret[i]) {
			gtk_entry_set_visibility(GTK_ENTRY(entries[i]), FALSE);
			gtk_entry_set_input_purpose(GTK_ENTRY(entries[i]), GTK_INPUT_PURPOSE_PASSWORD);
		}
		if (initial && initial[i])
			gtk_entry_set_text(GTK_ENTRY(entries[i]), initial[i]);
		gtk_grid_attach(GTK_GRID(grid), l, 0, i, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), entries[i], 1, i, 1, 1);
	}
	gtk_box_pack_start(GTK_BOX(area), grid, FALSE, FALSE, 0);
	gtk_widget_show_all(d);
	gboolean accepted = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
	for (int i = 0; i < n && i < 8; i++) {
		values[i] = accepted ? g_strdup(gtk_entry_get_text(GTK_ENTRY(entries[i]))) : NULL;
		/* Wipe secrets from the entry before it is destroyed. */
		if (secret && secret[i])
			gtk_entry_set_text(GTK_ENTRY(entries[i]), "");
	}
	gtk_widget_destroy(d);
	return accepted;
}

/* ------------------------------------------------------------ configuration */

const char *conf_get(const char *section, const char *key, const char *fallback)
{
	return strata_config_get(&S.cfg, section, key, fallback);
}

void conf_set(const char *section, const char *key, const char *value, unsigned flags)
{
	if (strata_config_write_user(section, key, value) < 0) {
		toast("Could not save the setting (%s)", g_strerror(errno));
		return;
	}
	strata_config_finish(&S.cfg);
	strata_config_load(&S.cfg);
	/* The compositor re-reads on reload; the shell follows the file itself. */
	if (flags & CONF_THEME) {
		const char *argv[] = { "sh", "-c", "strata-themegen --quiet apply; strata-ctl reload >/dev/null 2>&1", NULL };
		spawn_detached(argv);
	} else if (flags & CONF_RELOAD) {
		const char *argv[] = { "strata-ctl", "reload", NULL };
		spawn_detached(argv);
	}
}

/* ----------------------------------------------------------------- programs */

gboolean program_exists(const char *name)
{
	char *p = g_find_program_in_path(name);
	gboolean ok = p != NULL;
	g_free(p);
	return ok;
}

char *run_capture(const char *const *argv, int *status)
{
	char *out = NULL;
	int st = -1;
	if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out,
			  NULL, &st, NULL)) {
		g_free(out);
		out = NULL;
	}
	if (status)
		*status = st >= 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	return out;
}

void spawn_detached(const char *const *argv)
{
	g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
		      NULL, NULL, NULL, NULL);
}

/* The last non-empty line of OUT (error messages come last), or NULL. */
char *last_line(const char *out)
{
	if (!out)
		return NULL;
	char **lines = g_strsplit(out, "\n", 0);
	char *r = NULL;
	for (int i = (int)g_strv_length(lines) - 1; i >= 0 && !r; i--)
		if (*g_strstrip(lines[i]))
			r = g_strdup(lines[i]);
	g_strfreev(lines);
	return r;
}

struct sw_job {
	GtkSwitch *sw;
	gboolean state;
	char *msg;
};

gboolean switch_setting(GtkSwitch *sw)
{
	return g_object_get_data(G_OBJECT(sw), "strata-quiet") != NULL;
}

void switch_set_quiet(GtkWidget *sw, gboolean on)
{
	g_object_set_data(G_OBJECT(sw), "strata-quiet", GINT_TO_POINTER(1));
	gtk_switch_set_active(GTK_SWITCH(sw), on);
	gtk_switch_set_state(GTK_SWITCH(sw), on);
	g_object_set_data(G_OBJECT(sw), "strata-quiet", NULL);
}

static void sw_done(int status, const char *out, gpointer data)
{
	struct sw_job *j = data;
	if (status == 0) {
		switch_set_quiet(GTK_WIDGET(j->sw), j->state);
		if (j->msg)
			toast("%s", j->msg);
	} else {
		switch_set_quiet(GTK_WIDGET(j->sw), !j->state);
		/* 126: polkit refused or the dialog was cancelled. */
		if (status == 126 || status == 127)
			toast("Not changed: an administrator password is needed");
		else {
			char *last = last_line(out);
			toast("Not changed: %s", last ? last : "the change failed");
			g_free(last);
		}
	}
	gtk_widget_set_sensitive(GTK_WIDGET(j->sw), TRUE);
	g_object_unref(j->sw);
	g_free(j->msg);
	g_free(j);
}

void admin_switch(GtkSwitch *sw, gboolean state, const char *const *args, const char *done_msg)
{
	struct sw_job *j = g_new0(struct sw_job, 1);
	j->sw = g_object_ref(sw);
	j->state = state;
	j->msg = g_strdup(done_msg);
	gtk_widget_set_sensitive(GTK_WIDGET(sw), FALSE);
	admin_run(args, NULL, NULL, sw_done, j);
}

struct admin_job {
	GSubprocess *proc;
	GDataInputStream *in;
	GString *out;
	GtkTextBuffer *log;
	admin_done done;
	gpointer data;
};

static void admin_line(GObject *src, GAsyncResult *res, gpointer data);

static void admin_finished(GObject *src, GAsyncResult *res, gpointer data)
{
	struct admin_job *j = data;
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	int st = g_subprocess_get_if_exited(j->proc) ? g_subprocess_get_exit_status(j->proc) : -1;
	if (j->done)
		j->done(st, j->out->str, j->data);
	g_object_unref(j->in);
	g_object_unref(j->proc);
	if (j->log)
		g_object_unref(j->log);
	g_string_free(j->out, TRUE);
	g_free(j);
}

static void admin_line(GObject *src, GAsyncResult *res, gpointer data)
{
	struct admin_job *j = data;
	gsize len = 0;
	char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, &len, NULL);
	if (!line) {
		g_subprocess_wait_async(j->proc, NULL, admin_finished, j);
		return;
	}
	/* apt's status-fd lines ("pmstatus:pkg:42.0:Unpacking ...") become a
	 * readable progress line; everything else is shown as it is. */
	char *shown = line;
	if (g_str_has_prefix(line, "pmstatus:") || g_str_has_prefix(line, "dlstatus:")) {
		char **f = g_strsplit(line, ":", 4);
		if (f[0] && f[1] && f[2] && f[3]) {
			double pct = g_ascii_strtod(f[2], NULL);
			shown = g_strdup_printf("%3.0f %%  %s", pct, f[3]);
			/* A progress bar attached to the log buffer follows apt. */
			GtkWidget *bar = j->log ? g_object_get_data(G_OBJECT(j->log), "strata-progress") : NULL;
			if (bar) {
				gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), pct / 100.0);
				gtk_progress_bar_set_text(GTK_PROGRESS_BAR(bar), f[3]);
			}
			g_free(line);
			line = shown;
		}
		g_strfreev(f);
	}
	g_string_append(j->out, line);
	g_string_append_c(j->out, '\n');
	if (j->log) {
		GtkTextIter end;
		gtk_text_buffer_get_end_iter(j->log, &end);
		gtk_text_buffer_insert(j->log, &end, line, -1);
		gtk_text_buffer_insert(j->log, &end, "\n", 1);
	}
	g_free(line);
	g_data_input_stream_read_line_async(j->in, G_PRIORITY_DEFAULT, NULL, admin_line, j);
}

void admin_run(const char *const *args, const char *stdin_text, GtkTextBuffer *log, admin_done done, gpointer data)
{
	/* STRATA_ADMIN replaces "pkexec /usr/libexec/strata/strata-admin" in
	 * tests, which run as root without polkit. */
	GPtrArray *argv = g_ptr_array_new();
	const char *override = g_getenv("STRATA_ADMIN");
	if (override && *override) {
		g_ptr_array_add(argv, (gpointer)override);
	} else {
		g_ptr_array_add(argv, "pkexec");
		g_ptr_array_add(argv, "/usr/libexec/strata/strata-admin");
	}
	for (int i = 0; args[i]; i++)
		g_ptr_array_add(argv, (gpointer)args[i]);
	g_ptr_array_add(argv, NULL);
	GError *err = NULL;
	GSubprocess *p = g_subprocess_newv((const char *const *)argv->pdata,
					   G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
					   G_SUBPROCESS_FLAGS_STDERR_MERGE, &err);
	g_ptr_array_free(argv, TRUE);
	if (!p) {
		if (done)
			done(127, err->message, data);
		g_error_free(err);
		return;
	}
	GOutputStream *in = g_subprocess_get_stdin_pipe(p);
	if (stdin_text) {
		g_output_stream_write_all(in, stdin_text, strlen(stdin_text), NULL, NULL, NULL);
		g_output_stream_write_all(in, "\n", 1, NULL, NULL, NULL);
	}
	g_output_stream_close(in, NULL, NULL);
	struct admin_job *j = g_new0(struct admin_job, 1);
	j->proc = p;
	j->in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(p));
	j->out = g_string_new(NULL);
	j->log = log ? g_object_ref(log) : NULL;
	j->done = done;
	j->data = data;
	g_data_input_stream_read_line_async(j->in, G_PRIORITY_DEFAULT, NULL, admin_line, j);
}

/* ----------------------------------------------------------------- window */

static void show_page(int i)
{
	if (i < 0 || i >= npages)
		return;
	if (S.current >= 0 && S.current != i && pages[S.current].hidden)
		pages[S.current].hidden();
	S.current = i;
	gtk_stack_set_visible_child(S.stack, pages[i].widget);
	gtk_list_box_select_row(S.side, GTK_LIST_BOX_ROW(pages[i].side_row));
	if (pages[i].shown)
		pages[i].shown();
}

static void side_selected(GtkListBox *box, GtkListBoxRow *row, gpointer d)
{
	(void)box; (void)d;
	if (!row)
		return;
	int i = gtk_list_box_row_get_index(row);
	if (i != S.current || gtk_stack_get_visible_child(S.stack) != pages[i].widget) {
		if (gtk_entry_get_text_length(GTK_ENTRY(S.search)))
			gtk_entry_set_text(GTK_ENTRY(S.search), "");
		show_page(i);
	}
}

static gboolean unflash(gpointer w)
{
	gtk_style_context_remove_class(gtk_widget_get_style_context(w), "strata-flash");
	g_object_unref(w);
	return G_SOURCE_REMOVE;
}

static void result_activated(GtkListBox *box, GtkListBoxRow *row, gpointer d)
{
	(void)box; (void)d;
	struct hit *h = g_object_get_data(G_OBJECT(row), "strata-hit");
	gtk_entry_set_text(GTK_ENTRY(S.search), "");
	if (h->page >= 0)
		show_page(h->page);
	if (h->row) {
		GtkWidget *c = g_object_get_data(G_OBJECT(h->row), "strata-control");
		gtk_widget_grab_focus(c ? c : h->row);
		gtk_style_context_add_class(gtk_widget_get_style_context(h->row), "strata-flash");
		g_timeout_add(1500, unflash, g_object_ref(h->row));
	}
}

static gboolean matches(const struct hit *h, char **words)
{
	const char *ptitle = h->page >= 0 ? pages[h->page].title : "";
	char *pt = g_utf8_casefold(ptitle, -1);
	gboolean ok = TRUE;
	for (char **w = words; *w && ok; w++)
		if (**w && !strstr(h->label, *w) && !strstr(h->keywords, *w) && !strstr(pt, *w))
			ok = FALSE;
	g_free(pt);
	return ok;
}

static void search_changed(GtkSearchEntry *e, gpointer d)
{
	(void)d;
	const char *q = gtk_entry_get_text(GTK_ENTRY(e));
	if (!*q) {
		if (S.current >= 0)
			gtk_stack_set_visible_child(S.stack, pages[S.current].widget);
		return;
	}
	box_clear(S.results);
	char *cf = g_utf8_casefold(q, -1);
	char **words = g_strsplit(cf, " ", 0);
	int n = 0;
	/* Page titles and keywords first, then rows. */
	for (int i = 0; i < npages && n < 40; i++) {
		char *t = g_utf8_casefold(pages[i].title, -1), *k = g_utf8_casefold(pages[i].keywords, -1);
		gboolean ok = TRUE;
		for (char **w = words; *w && ok; w++)
			if (**w && !strstr(t, *w) && !strstr(k, *w))
				ok = FALSE;
		g_free(t);
		g_free(k);
		if (!ok)
			continue;
		struct hit *h = g_new0(struct hit, 1);
		h->page = i;
		char lbl[96];
		snprintf(lbl, sizeof lbl, "%02d  %s", i + 1, pages[i].title);
		GtkWidget *l = gtk_label_new(lbl);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		gtk_style_context_add_class(gtk_widget_get_style_context(l), "strata-hit-page");
		gtk_list_box_insert(GTK_LIST_BOX(S.results), l, -1);
		GtkWidget *row = gtk_widget_get_parent(l);
		g_object_set_data_full(G_OBJECT(row), "strata-hit", h, g_free);
		n++;
	}
	for (guint i = 0; index_rows && i < index_rows->len && n < 40; i++) {
		struct hit *h = index_rows->pdata[i];
		if (!matches(h, words) || !gtk_widget_get_mapped(gtk_widget_get_toplevel(h->row)))
			continue;
		const char *label = g_object_get_data(G_OBJECT(h->row), "strata-label");
		char *text = g_strdup_printf("%s  ›  %s", h->page >= 0 ? pages[h->page].title : "", label ? label : "");
		GtkWidget *l = gtk_label_new(text);
		g_free(text);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		gtk_list_box_insert(GTK_LIST_BOX(S.results), l, -1);
		g_object_set_data(G_OBJECT(gtk_widget_get_parent(l)), "strata-hit", h);
		n++;
	}
	if (n == 0) {
		GtkWidget *l = gtk_label_new("nothing found");
		gtk_style_context_add_class(gtk_widget_get_style_context(l), "strata-sub");
		gtk_list_box_insert(GTK_LIST_BOX(S.results), l, -1);
		gtk_widget_set_sensitive(gtk_widget_get_parent(l), FALSE);
	}
	g_strfreev(words);
	g_free(cf);
	gtk_widget_show_all(S.results);
	gtk_stack_set_visible_child_name(S.stack, "search");
}

static void search_activate(GtkEntry *e, gpointer d)
{
	(void)e; (void)d;
	GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(S.results), 0);
	if (first && gtk_widget_get_sensitive(GTK_WIDGET(first)))
		result_activated(GTK_LIST_BOX(S.results), first, NULL);
}

static guint digit_timer;

static gboolean digit_jump(gpointer d)
{
	(void)d;
	digit_timer = 0;
	int n = atoi(S.digits);
	S.digits[0] = '\0';
	if (n >= 1 && n <= npages)
		show_page(n - 1);
	return G_SOURCE_REMOVE;
}

/* DESIGN.md §3.10: typing a page number outside a text field jumps there. */
static gboolean key_press(GtkWidget *w, GdkEventKey *e, gpointer d)
{
	(void)d;
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(w));
	if ((e->state & GDK_CONTROL_MASK) && (e->keyval == GDK_KEY_f || e->keyval == GDK_KEY_F)) {
		gtk_widget_grab_focus(S.search);
		return TRUE;
	}
	if (e->keyval == GDK_KEY_Escape && gtk_entry_get_text_length(GTK_ENTRY(S.search))) {
		gtk_entry_set_text(GTK_ENTRY(S.search), "");
		return TRUE;
	}
	if (focus && (GTK_IS_ENTRY(focus) || GTK_IS_TEXT_VIEW(focus) || GTK_IS_SPIN_BUTTON(focus)))
		return FALSE;
	if (e->keyval >= GDK_KEY_0 && e->keyval <= GDK_KEY_9 && !(e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK))) {
		size_t l = strlen(S.digits);
		if (l >= 2)
			l = 0;
		S.digits[l] = (char)('0' + (e->keyval - GDK_KEY_0));
		S.digits[l + 1] = '\0';
		if (digit_timer)
			g_source_remove(digit_timer);
		digit_timer = 0;
		if (l + 1 == 2 || S.digits[0] > '1') /* "06", "6"; "1" may become "12" */
			digit_jump(NULL);
		else
			digit_timer = g_timeout_add(700, digit_jump, NULL);
		return TRUE;
	}
	/* Any other printable key starts a search. */
	if (e->length > 0 && g_unichar_isprint(gdk_keyval_to_unicode(e->keyval)) &&
	    !(e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) && e->keyval != GDK_KEY_space) {
		gtk_widget_grab_focus(S.search);
		return gtk_widget_event(S.search, (GdkEvent *)e);
	}
	return FALSE;
}

static GtkCssProvider *css_theme, *css_own;

/* Colours come from the STRATA theme; the GTK theme file written by
 * strata-themegen is loaded too, so Settings re-colours itself at once. */
static void load_css(void)
{
	if (!css_own) {
		css_own = gtk_css_provider_new();
		css_theme = gtk_css_provider_new();
		GdkScreen *scr = gdk_screen_get_default();
		gtk_style_context_add_provider_for_screen(scr, GTK_STYLE_PROVIDER(css_theme), GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
		gtk_style_context_add_provider_for_screen(scr, GTK_STYLE_PROVIDER(css_own), GTK_STYLE_PROVIDER_PRIORITY_USER + 2);
	}
	char *tpath = g_build_filename(g_get_user_config_dir(), "gtk-3.0", "strata.css", NULL);
	if (g_file_test(tpath, G_FILE_TEST_EXISTS))
		gtk_css_provider_load_from_path(css_theme, tpath, NULL);
	g_free(tpath);
	const uint32_t *c = S.theme.color;
#define HEX(r) ((c[r] >> 16) & 0xff), ((c[r] >> 8) & 0xff), (c[r] & 0xff)
	char *css = g_strdup_printf(
		".strata-side { background-color: #%02x%02x%02x; border-right: 1px solid #%02x%02x%02x; }\n"
		".strata-side row { padding: 7px 14px 7px 11px; border-left: 3px solid transparent; font-family: \"%s\"; }\n"
		".strata-side row:selected { background-color: #%02x%02x%02x; color: #%02x%02x%02x; border-left-color: #%02x%02x%02x; }\n"
		".strata-top { padding: 8px 12px; border-bottom: 1px solid #%02x%02x%02x; }\n"
		".strata-page-title { font-family: \"%s\"; font-size: 15pt; letter-spacing: 1px; margin-bottom: 4px; }\n"
		".strata-section { font-family: \"%s\"; font-size: 9pt; letter-spacing: 1px; color: #%02x%02x%02x; margin-top: 22px; }\n"
		".strata-sub { color: #%02x%02x%02x; font-size: 9.5pt; }\n"
		".strata-value { color: #%02x%02x%02x; font-family: \"%s\"; }\n"
		".strata-row { padding: 6px 0; min-height: 34px; border-bottom: 1px solid alpha(#%02x%02x%02x, 0.5); }\n"
		".strata-flash { background-color: #%02x%02x%02x; box-shadow: inset 3px 0 #%02x%02x%02x; }\n"
		".strata-hit-page { font-family: \"%s\"; }\n"
		".strata-toast { background-color: #%02x%02x%02x; border-top: 1px solid #%02x%02x%02x; padding: 8px 16px; }\n"
		".strata-warn { color: #%02x%02x%02x; }\n"
		".strata-crit { color: #%02x%02x%02x; }\n"
		".strata-ok { color: #%02x%02x%02x; }\n"
		"textview.strata-log, textview.strata-log text { font-family: \"%s\"; font-size: 9pt; }\n",
		HEX(STRATA_COLOR_VOID), HEX(STRATA_COLOR_LINE), S.theme.font_mono,
		HEX(STRATA_COLOR_RIDGE), HEX(STRATA_COLOR_TEXT), HEX(STRATA_COLOR_ACCENT),
		HEX(STRATA_COLOR_LINE), S.theme.font_mono, S.theme.font_mono, HEX(STRATA_COLOR_MUTED),
		HEX(STRATA_COLOR_MUTED), HEX(STRATA_COLOR_MUTED), S.theme.font_mono, HEX(STRATA_COLOR_LINE),
		HEX(STRATA_COLOR_RIDGE), HEX(STRATA_COLOR_ACCENT), S.theme.font_mono,
		HEX(STRATA_COLOR_RIDGE), HEX(STRATA_COLOR_ACCENT), HEX(STRATA_COLOR_WARN), HEX(STRATA_COLOR_CRIT),
		HEX(STRATA_COLOR_OK), S.theme.font_mono);
#undef HEX
	gtk_css_provider_load_from_data(css_own, css, -1, NULL);
	g_free(css);
}

void settings_reload_theme(void)
{
	char err[256];
	struct strata_theme t;
	if (strata_theme_load(&t, S.cfg.theme, S.cfg.accent, err, sizeof err) == 0) {
		strata_theme_finish(&S.theme);
		S.theme = t;
	}
	load_css();
}

static void build_window(void)
{
	S.win = GTK_WINDOW(gtk_application_window_new(S.gapp));
	gtk_window_set_title(S.win, "Settings");
	gtk_window_set_default_size(S.win, 920, 620);
	gtk_window_set_icon_name(S.win, "preferences-system");
	GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	/* Search row: the lens scoped to "#" (DESIGN.md §3.9). */
	GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_style_context_add_class(gtk_widget_get_style_context(top), "strata-top");
	S.search = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(S.search), "search settings…");
	gtk_widget_set_hexpand(S.search, TRUE);
	g_signal_connect(S.search, "search-changed", G_CALLBACK(search_changed), NULL);
	g_signal_connect(S.search, "activate", G_CALLBACK(search_activate), NULL);
	gtk_box_pack_start(GTK_BOX(top), S.search, TRUE, TRUE, 0);
	GtkWidget *hint = gtk_label_new("Super+,  ·  Ctrl+F  ·  type a page number");
	gtk_style_context_add_class(gtk_widget_get_style_context(hint), "strata-sub");
	gtk_box_pack_end(GTK_BOX(top), hint, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), top, FALSE, FALSE, 0);

	GtkWidget *mid = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	S.side = GTK_LIST_BOX(gtk_list_box_new());
	gtk_style_context_add_class(gtk_widget_get_style_context(GTK_WIDGET(S.side)), "strata-side");
	gtk_list_box_set_selection_mode(S.side, GTK_SELECTION_BROWSE);
	GtkWidget *side_scroll = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(side_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(side_scroll), GTK_WIDGET(S.side));
	gtk_style_context_add_class(gtk_widget_get_style_context(side_scroll), "strata-side");
	gtk_widget_set_size_request(side_scroll, 210, -1);
	gtk_box_pack_start(GTK_BOX(mid), side_scroll, FALSE, FALSE, 0);

	S.stack = GTK_STACK(gtk_stack_new());
	gtk_stack_set_transition_type(S.stack, GTK_STACK_TRANSITION_TYPE_NONE);
	gtk_widget_set_hexpand(GTK_WIDGET(S.stack), TRUE);
	gtk_box_pack_start(GTK_BOX(mid), GTK_WIDGET(S.stack), TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(outer), mid, TRUE, TRUE, 0);

	for (int i = 0; i < npages; i++) {
		char t[64];
		snprintf(t, sizeof t, "%02d  %s", i + 1, pages[i].title);
		GtkWidget *l = gtk_label_new(t);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		gtk_list_box_insert(S.side, l, -1);
		pages[i].side_row = gtk_widget_get_parent(l);
		building_page = i;
		pages[i].widget = pages[i].build();
		building_page = -1;
		gtk_stack_add_named(S.stack, pages[i].widget, pages[i].id);
	}
	GtkWidget *rs = gtk_scrolled_window_new(NULL, NULL);
	S.results = gtk_list_box_new();
	gtk_style_context_add_class(gtk_widget_get_style_context(S.results), "strata-side");
	g_signal_connect(S.results, "row-activated", G_CALLBACK(result_activated), NULL);
	gtk_container_add(GTK_CONTAINER(rs), S.results);
	gtk_stack_add_named(S.stack, rs, "search");
	g_signal_connect(S.side, "row-selected", G_CALLBACK(side_selected), NULL);

	S.toast = gtk_revealer_new();
	S.toast_label = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(S.toast_label), 0);
	gtk_label_set_line_wrap(GTK_LABEL(S.toast_label), TRUE);
	GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_style_context_add_class(gtk_widget_get_style_context(tb), "strata-toast");
	gtk_box_pack_start(GTK_BOX(tb), S.toast_label, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(S.toast), tb);
	gtk_box_pack_end(GTK_BOX(outer), S.toast, FALSE, FALSE, 0);

	gtk_container_add(GTK_CONTAINER(S.win), outer);
	g_signal_connect(S.win, "key-press-event", G_CALLBACK(key_press), NULL);
}

static int page_index(const char *id)
{
	for (int i = 0; id && i < npages; i++)
		if (!strcmp(pages[i].id, id))
			return i;
	return -1;
}

static int command_line(GApplication *app, GApplicationCommandLine *cl, gpointer d)
{
	(void)d;
	int argc;
	char **argv = g_application_command_line_get_arguments(cl, &argc);
	const char *page = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--page") && i + 1 < argc)
			page = argv[++i];
		else if (!strcmp(argv[i], "--connect") && i + 1 < argc) {
			g_free(S.connect_path);
			S.connect_path = g_strdup(argv[++i]);
			page = "network";
		} else if (!strcmp(argv[i], "--help")) {
			g_application_command_line_print(cl, "Usage: strata-settings [--page ID] [--connect CONNMAN-SERVICE]\nPages:");
			for (int k = 0; k < npages; k++)
				g_application_command_line_print(cl, " %s", pages[k].id);
			g_application_command_line_print(cl, "\n");
			g_strfreev(argv);
			return 0;
		}
	}
	if (!S.win) {
		build_window();
		gtk_widget_show_all(GTK_WIDGET(S.win));
		network_agent_register();
	}
	int i = page_index(page);
	show_page(i >= 0 ? i : S.current >= 0 ? S.current : 0);
	gtk_window_present(S.win);
	g_strfreev(argv);
	(void)app;
	return 0;
}

static void shutdown_cb(GApplication *app, gpointer d)
{
	(void)app; (void)d;
	if (S.current >= 0 && pages[S.current].hidden)
		pages[S.current].hidden();
	network_agent_unregister();
}

int main(int argc, char **argv)
{
	S.current = -1;
	strata_config_load(&S.cfg);
	char err[256];
	if (strata_theme_load(&S.theme, S.cfg.theme, S.cfg.accent, err, sizeof err) < 0 &&
	    strata_theme_load(&S.theme, "basalt", NULL, err, sizeof err) < 0) {
		g_printerr("strata-settings: %s\n", err);
		return 1;
	}
	S.system_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
	S.session_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	/* One window: a second "strata-settings --page x" goes to the running one. */
	S.gapp = gtk_application_new("org.strata.Settings", G_APPLICATION_HANDLES_COMMAND_LINE);
	g_signal_connect(S.gapp, "command-line", G_CALLBACK(command_line), NULL);
	g_signal_connect(S.gapp, "shutdown", G_CALLBACK(shutdown_cb), NULL);
	g_signal_connect_swapped(S.gapp, "startup", G_CALLBACK(load_css), NULL);
	int r = g_application_run(G_APPLICATION(S.gapp), argc, argv);
	g_object_unref(S.gapp);
	return r;
}
