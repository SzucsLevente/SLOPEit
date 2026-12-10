// SPDX-License-Identifier: GPL-3.0-or-later
/* 10 PRINTERS, 12 UPDATES, 13 SOFTWARE, and the install dialog other pages use. */
#include <string.h>
#include <sys/stat.h>

#include "settings.h"

static gboolean installed(const char *pkg)
{
	const char *argv[] = { "dpkg-query", "-W", "-f=${db:Status-Status}", pkg, NULL };
	char *out = run_capture(argv, NULL);
	gboolean ok = out && !strcmp(out, "installed");
	g_free(out);
	return ok;
}

static GtkWidget *log_view(GtkTextBuffer **buf, GtkWidget **bar)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	*bar = gtk_progress_bar_new();
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(*bar), TRUE);
	gtk_progress_bar_set_ellipsize(GTK_PROGRESS_BAR(*bar), PANGO_ELLIPSIZE_END);
	gtk_box_pack_start(GTK_BOX(box), *bar, FALSE, FALSE, 0);
	GtkWidget *tv = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_CHAR);
	gtk_style_context_add_class(gtk_widget_get_style_context(tv), "strata-log");
	*buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
	g_object_set_data(G_OBJECT(*buf), "strata-progress", *bar);
	GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
	gtk_widget_set_size_request(sc, -1, 160);
	gtk_container_add(GTK_CONTAINER(sc), tv);
	GtkWidget *ex = gtk_expander_new("Details");
	gtk_container_add(GTK_CONTAINER(ex), sc);
	gtk_box_pack_start(GTK_BOX(box), ex, TRUE, TRUE, 0);
	return box;
}

/* ------------------------------------------------------- install dialog */

struct inst {
	GtkWidget *dialog, *bar, *close;
	void (*done)(gboolean, gpointer);
	gpointer data;
};

static void inst_done(int status, const char *out, gpointer d)
{
	struct inst *in = d;
	gboolean ok = status == 0;
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(in->bar), ok ? 1.0 : 0.0);
	char *l = ok ? NULL : last_line(out);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(in->bar), ok ? "done" : status == 126 || status == 127
				  ? "not installed: an administrator password is needed" : l ? l : "failed");
	g_free(l);
	gtk_widget_set_sensitive(in->close, TRUE);
	if (in->done)
		in->done(ok, in->data);
	g_free(in);
}

static void install_with(const char *verb, const char *title, const char *const *packages,
			 void (*done)(gboolean, gpointer), gpointer data);

void install_packages(const char *title, const char *const *packages, void (*done)(gboolean, gpointer), gpointer data)
{
	install_with("apt-install", title, packages, done, data);
}

static void install_with(const char *verb, const char *title, const char *const *packages,
			 void (*done)(gboolean, gpointer), gpointer data)
{
	struct inst *in = g_new0(struct inst, 1);
	in->done = done;
	in->data = data;
	char *t = g_strdup_printf("Installing %s", title);
	in->dialog = gtk_dialog_new_with_buttons(t, S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, NULL, NULL);
	g_free(t);
	in->close = gtk_dialog_add_button(GTK_DIALOG(in->dialog), "Close", GTK_RESPONSE_CLOSE);
	gtk_widget_set_sensitive(in->close, FALSE);
	g_signal_connect(in->dialog, "response", G_CALLBACK(gtk_widget_destroy), NULL);
	GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(in->dialog));
	gtk_container_set_border_width(GTK_CONTAINER(area), 16);
	gtk_widget_set_size_request(in->dialog, 520, -1);
	GtkTextBuffer *buf;
	gtk_box_pack_start(GTK_BOX(area), log_view(&buf, &in->bar), TRUE, TRUE, 0);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(in->bar), "downloading…");
	gtk_widget_show_all(in->dialog);
	GPtrArray *args = g_ptr_array_new();
	g_ptr_array_add(args, (gpointer)verb);
	for (int i = 0; packages[i]; i++)
		g_ptr_array_add(args, (gpointer)packages[i]);
	g_ptr_array_add(args, NULL);
	admin_run((const char *const *)args->pdata, NULL, buf, inst_done, in);
	g_ptr_array_free(args, TRUE);
}

/* ================================================================ UPDATES */

static GtkWidget *upd_version, *upd_last, *upd_count, *upd_check, *upd_install, *sec_sw, *upd_log_box;
static GtkTextBuffer *upd_buf;
static GtkWidget *upd_bar;
static gboolean upd_busy;

static int count_upgradable(GString *names)
{
	const char *argv[] = { "apt", "list", "--upgradable", NULL };
	char *out = run_capture(argv, NULL);
	int n = 0;
	char **lines = out ? g_strsplit(out, "\n", 0) : NULL;
	for (int i = 0; lines && lines[i]; i++)
		if (strchr(lines[i], '/') && strstr(lines[i], "upgradable")) {
			if (names && n < 8)
				g_string_append_printf(names, "%s%.*s", n ? ", " : "", (int)strcspn(lines[i], "/"), lines[i]);
			n++;
		}
	g_strfreev(lines);
	g_free(out);
	return n;
}

static void upd_refresh_labels(void)
{
	struct stat st;
	if (stat("/var/lib/apt/lists", &st) == 0 && st.st_mtime > 0) {
		GDateTime *t = g_date_time_new_from_unix_local(st.st_mtime);
		char *s = g_date_time_format(t, "%-d %B %Y, %H:%M");
		gtk_label_set_text(GTK_LABEL(upd_last), s);
		g_free(s);
		g_date_time_unref(t);
	}
	GString *names = g_string_new(NULL);
	int n = count_upgradable(names);
	char *c = n ? g_strdup_printf("%d · %s%s", n, names->str, n > 8 ? ", …" : "") : g_strdup("none — up to date");
	gtk_label_set_text(GTK_LABEL(upd_count), c);
	g_free(c);
	g_string_free(names, TRUE);
	gtk_widget_set_sensitive(upd_install, n > 0 && !upd_busy);
	gtk_widget_set_sensitive(upd_check, !upd_busy);
}

static void upd_done(int status, const char *out, gpointer what)
{
	upd_busy = FALSE;
	if (status == 0)
		toast("%s", (const char *)what);
	else {
		char *l = last_line(out);
		toast("Updates: %s", status == 126 || status == 127 ? "an administrator password is needed" : l ? l : "failed");
		g_free(l);
	}
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(upd_bar), status == 0 ? 1.0 : 0.0);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(upd_bar), status == 0 ? "done" : "stopped");
	upd_refresh_labels();
}

static void upd_run(const char *verb, const char *msg)
{
	upd_busy = TRUE;
	gtk_text_buffer_set_text(upd_buf, "", 0);
	gtk_widget_show_all(upd_log_box);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(upd_bar), 0);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(upd_bar), "starting…");
	gtk_widget_set_sensitive(upd_install, FALSE);
	gtk_widget_set_sensitive(upd_check, FALSE);
	const char *args[] = { verb, NULL };
	admin_run(args, NULL, upd_buf, upd_done, (gpointer)msg);
}

static void check_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	upd_run("apt-update", "Checked for updates");
}

static void install_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	upd_run("apt-upgrade", "Updates installed");
}

static gboolean sec_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	const char *args[] = { "security-updates", on ? "on" : "off", NULL };
	admin_switch(sw, on, args, on ? "Security updates install by themselves every day" : "Security updates wait for you");
	return TRUE;
}

GtkWidget *page_updates(void)
{
	GtkWidget *p = page_new("UPDATES", "STRATA and every program on it update together, from Debian and from STRATA's own repository.");
	GtkWidget *s = section_new(p, "STATE");
	upd_version = row_value(s, "System", "");
	upd_last = row_value(s, "Last check", "never");
	upd_count = row_value(s, "Updates available", "");
	s = section_new(p, "ACTIONS");
	upd_check = row_button(s, "Check for updates", "Downloads the latest package lists (about 20 MB the first time, much less afterwards).", "Check now",
			       check_clicked, NULL);
	upd_install = row_button(s, "Install the updates", "Programs that are open keep running; restart them afterwards.",
				 "Install", install_clicked, NULL);
	upd_log_box = log_view(&upd_buf, &upd_bar);
	gtk_widget_set_no_show_all(upd_log_box, TRUE);
	gtk_box_pack_start(GTK_BOX(s), upd_log_box, FALSE, FALSE, 6);
	s = section_new(p, "AUTOMATIC");
	sec_sw = row_switch(s, "Install security updates automatically", "Once a day, in the background; off by default.",
			    FALSE, sec_set, NULL);
	return p;
}

void updates_shown(void)
{
	char *f = NULL, *v = NULL;
	if (g_file_get_contents("/etc/os-release", &f, NULL, NULL) || g_file_get_contents("/usr/lib/os-release", &f, NULL, NULL)) {
		char *p = strstr(f, "PRETTY_NAME=");
		if (p) {
			p += 12;
			v = g_strndup(p, strcspn(p, "\n"));
			g_strdelimit(v, "\"", ' ');
			g_strstrip(v);
		}
	}
	gtk_label_set_text(GTK_LABEL(upd_version), v ? v : "STRATA");
	g_free(v);
	g_free(f);
	char *au = NULL;
	gboolean on = g_file_get_contents("/etc/apt/apt.conf.d/20auto-upgrades", &au, NULL, NULL) &&
		      strstr(au, "Unattended-Upgrade \"1\"") && installed("unattended-upgrades");
	g_free(au);
	switch_set_quiet(sec_sw, on);
	upd_refresh_labels();
}

/* =============================================================== SOFTWARE */

static GtkWidget *soft_box;

static void soft_done(gboolean ok, gpointer d)
{
	(void)ok; (void)d;
	software_shown();
}

static void soft_remove_done(int status, const char *out, gpointer d)
{
	(void)d;
	if (status != 0) {
		char *l = last_line(out);
		toast("Not removed: %s", status == 126 || status == 127 ? "an administrator password is needed" : l ? l : "failed");
		g_free(l);
	} else
		toast("Removed");
	software_shown();
}

static void soft_clicked(GtkButton *b, gpointer d)
{
	(void)d;
	char **pk = g_object_get_data(G_OBJECT(b), "strata-packages");
	const char *name = g_object_get_data(G_OBJECT(b), "strata-name");
	gboolean remove = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "strata-remove"));
	if (!remove) {
		install_packages(name, (const char *const *)pk, soft_done, NULL);
		return;
	}
	char *t = g_strdup_printf("Remove %s?", name);
	if (confirm(t, "Your files and settings stay; installing it again brings it back.", "Remove")) {
		GPtrArray *a = g_ptr_array_new();
		g_ptr_array_add(a, "apt-remove");
		for (int i = 0; pk[i]; i++)
			g_ptr_array_add(a, pk[i]);
		g_ptr_array_add(a, NULL);
		admin_run((const char *const *)a->pdata, NULL, NULL, soft_remove_done, NULL);
		g_ptr_array_free(a, TRUE);
	}
	g_free(t);
}

static gboolean flathub_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw))
		return FALSE;
	const char *args[] = { "flathub", on ? "on" : "off", NULL };
	admin_switch(sw, on, args, on ? "Flathub added: its programs appear in the lens once installed" : "Flathub removed");
	return TRUE;
}

/* ------------------------------------------------ search (AppStream) */
/* appstreamcli searches Debian's catalogue of desktop applications (DEP-11,
 * fetched by apt once the appstream package is installed). One search is
 * one short process; nothing stays running. */

static GtkWidget *find_entry, *find_box;
static guint find_timer;
static GCancellable *find_cancel;

struct app_hit {
	char *id, *name, *summary, *pkg;
};

static void hit_free(gpointer p)
{
	struct app_hit *h = p;
	g_free(h->id);
	g_free(h->name);
	g_free(h->summary);
	g_free(h->pkg);
	g_free(h);
}

static void find_installed(gboolean ok, gpointer d)
{
	(void)d;
	if (ok)
		toast("Installed: the program is in the lens now");
	g_signal_emit_by_name(find_entry, "activate");
}

static void find_install_clicked(GtkButton *b, gpointer d)
{
	(void)d;
	const char *pkg = g_object_get_data(G_OBJECT(b), "strata-package");
	const char *name = g_object_get_data(G_OBJECT(b), "strata-name");
	const char *pk[] = { pkg, NULL };
	install_with("app-install", name, pk, find_installed, NULL);
}

/* Blocks separated by "---"; lines "Key: value". Only desktop applications. */
static GPtrArray *parse_hits(const char *out)
{
	GPtrArray *hits = g_ptr_array_new_with_free_func(hit_free);
	GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
	char **blocks = g_strsplit(out ? out : "", "\n---", 0);
	for (int b = 0; blocks[b] && hits->len < 15; b++) {
		struct app_hit h = { 0 };
		gboolean app = FALSE;
		char **lines = g_strsplit(blocks[b], "\n", 0);
		for (int i = 0; lines[i]; i++) {
			char *l = lines[i];
			if (g_str_has_prefix(l, "Identifier: ")) {
				app = strstr(l, "[desktop-application]") != NULL;
				h.id = g_strndup(l + 12, strcspn(l + 12, " "));
			} else if (g_str_has_prefix(l, "Name: ") && !h.name) {
				h.name = g_strdup(l + 6);
			} else if (g_str_has_prefix(l, "Summary: ") && !h.summary) {
				h.summary = g_strdup(l + 9);
			} else if (g_str_has_prefix(l, "Package: ") && !h.pkg) {
				h.pkg = g_strdup(g_strstrip(l + 9));
			}
		}
		g_strfreev(lines);
		if (app && h.name && h.pkg && !g_hash_table_contains(seen, h.pkg)) {
			struct app_hit *n = g_new(struct app_hit, 1);
			*n = h;
			g_ptr_array_add(hits, n);
			g_hash_table_add(seen, n->pkg);
		} else {
			g_free(h.id);
			g_free(h.name);
			g_free(h.summary);
			g_free(h.pkg);
		}
	}
	g_strfreev(blocks);
	g_hash_table_destroy(seen);
	return hits;
}

static gboolean have_catalogue(void)
{
	GDir *d = g_dir_open("/var/lib/apt/lists", 0, NULL);
	gboolean found = FALSE;
	const char *n;
	while (d && !found && (n = g_dir_read_name(d)))
		found = strstr(n, "_dep11_Components-") != NULL;
	if (d)
		g_dir_close(d);
	return found;
}

static void catalogue_done(int status, const char *out, gpointer d)
{
	(void)out; (void)d;
	toast(status == 0 ? "Catalogue downloaded" : "Could not download the catalogue");
	g_signal_emit_by_name(find_entry, "activate");
}

static void catalogue_clicked(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	const char *args[] = { "apt-update", NULL };
	admin_run(args, NULL, NULL, catalogue_done, NULL);
}

static void find_done(GObject *src, GAsyncResult *res, gpointer d)
{
	(void)d;
	char *out = NULL;
	GError *err = NULL;
	if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, &err)) {
		gboolean cancelled = g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED);
		g_error_free(err);
		if (cancelled)
			return;
	}
	box_clear(find_box);
	GPtrArray *hits = parse_hits(out);
	for (guint i = 0; i < hits->len; i++) {
		struct app_hit *h = hits->pdata[i];
		gboolean have = installed(h->pkg);
		GtkWidget *w;
		if (have) {
			w = gtk_label_new("installed");
			gtk_style_context_add_class(gtk_widget_get_style_context(w), "dim-label");
		} else {
			w = gtk_button_new_with_label("Install");
			g_object_set_data_full(G_OBJECT(w), "strata-package", g_strdup(h->pkg), g_free);
			g_object_set_data_full(G_OBJECT(w), "strata-name", g_strdup(h->name), g_free);
			g_signal_connect(w, "clicked", G_CALLBACK(find_install_clicked), NULL);
		}
		char *sub = g_strdup_printf("%s  ·  %s", h->summary ? h->summary : "", h->pkg);
		row_new(find_box, h->name, sub, w);
		g_free(sub);
	}
	if (!hits->len) {
		if (!have_catalogue()) {
			row_button(find_box, "No catalogue yet", "The list of programs comes with the package lists (about 10 MB).",
				   "Download", catalogue_clicked, NULL);
		} else {
			note_new(find_box, "Nothing found. Try a simpler word: “photo”, “office”, “chess”.");
		}
	}
	g_ptr_array_free(hits, TRUE);
	g_free(out);
	gtk_widget_show_all(find_box);
}

static gboolean find_run(gpointer d)
{
	(void)d;
	find_timer = 0;
	const char *q = gtk_entry_get_text(GTK_ENTRY(find_entry));
	if (find_cancel) {
		g_cancellable_cancel(find_cancel);
		g_clear_object(&find_cancel);
	}
	if (strlen(q) < 2) {
		box_clear(find_box);
		return G_SOURCE_REMOVE;
	}
	if (!program_exists("appstreamcli")) {
		box_clear(find_box);
		note_new(find_box, "Searching needs the appstream package.");
		gtk_widget_show_all(find_box);
		return G_SOURCE_REMOVE;
	}
	GError *err = NULL;
	GSubprocess *sp = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &err,
					   "appstreamcli", "search", "--no-color", q, NULL);
	if (!sp) {
		g_error_free(err);
		return G_SOURCE_REMOVE;
	}
	find_cancel = g_cancellable_new();
	g_subprocess_communicate_utf8_async(sp, NULL, find_cancel, find_done, NULL);
	g_object_unref(sp);
	return G_SOURCE_REMOVE;
}

static void find_changed(GtkEditable *e, gpointer d)
{
	(void)e; (void)d;
	if (find_timer)
		g_source_remove(find_timer);
	find_timer = g_timeout_add(400, find_run, NULL);
}

static void find_activate(GtkEntry *e, gpointer d)
{
	(void)e; (void)d;
	if (find_timer)
		g_source_remove(find_timer);
	find_timer = 0;
	find_run(NULL);
}

GtkWidget *page_software(void)
{
	GtkWidget *p = page_new("SOFTWARE", "Find any program in Debian's catalogue, or add optional parts of the system. Everything installs from Debian.");
	GtkWidget *col = g_object_get_data(G_OBJECT(p), "strata-column");
	GtkWidget *s = section_new(p, "FIND A PROGRAM");
	find_entry = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(find_entry), "photo editor, chess, spreadsheet…");
	g_signal_connect(find_entry, "search-changed", G_CALLBACK(find_changed), NULL);
	g_signal_connect(find_entry, "activate", G_CALLBACK(find_activate), NULL);
	gtk_box_pack_start(GTK_BOX(s), find_entry, FALSE, FALSE, 4);
	find_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(s), find_box, FALSE, FALSE, 0);
	soft_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(col), soft_box, FALSE, FALSE, 0);
	search_add("Install programs", "software apps firefox libreoffice gimp flatpak", soft_box);
	return p;
}

void software_shown(void)
{
	box_clear(soft_box);
	const char *path = g_getenv("STRATA_SOFTWARE_LIST");
	char *list = NULL;
	char fpath[4096];
	if (!path && strata_find_data_file("software.list", fpath, sizeof fpath))
		path = fpath;
	if (!path || !g_file_get_contents(path, &list, NULL, NULL)) {
		note_new(soft_box, "The list of optional software is missing (software.list).");
		gtk_widget_show_all(soft_box);
		return;
	}
	GtkWidget *sys = section_new(soft_box, "SYSTEM SUPPORT"), *apps = section_new(soft_box, "PROGRAMS");
	char **lines = g_strsplit(list, "\n", 0);
	for (int i = 0; lines[i]; i++) {
		if (lines[i][0] == '#' || !strchr(lines[i], '|'))
			continue;
		char **f = g_strsplit(lines[i], "|", 4);
		if (g_strv_length(f) < 4) {
			g_strfreev(f);
			continue;
		}
		char **pk = g_strsplit(g_strstrip(f[0]), " ", 0);
		gboolean all = TRUE;
		for (int k = 0; pk[k]; k++)
			all &= installed(pk[k]);
		GtkWidget *b = gtk_button_new_with_label(all ? "Remove" : "Install");
		g_object_set_data_full(G_OBJECT(b), "strata-packages", pk, (GDestroyNotify)g_strfreev);
		g_object_set_data_full(G_OBJECT(b), "strata-name", g_strdup(f[1]), g_free);
		g_object_set_data(G_OBJECT(b), "strata-remove", GINT_TO_POINTER(all));
		g_signal_connect(b, "clicked", G_CALLBACK(soft_clicked), NULL);
		char *sub = g_strdup_printf("%s%s", f[2], all ? "  ·  installed" : "");
		row_new(!strcmp(g_strstrip(f[3]), "apps") ? apps : sys, f[1], sub, b);
		g_free(sub);
		/* Flathub is a separate step once Flatpak is installed. */
		if (all && !strcmp(f[0], "flatpak")) {
			const char *argv[] = { "flatpak", "remotes", "--system", NULL };
			char *r = run_capture(argv, NULL);
			row_switch(sys, "Flathub", "Where Flatpak finds programs; needs about 500 MB per runtime.",
				   r && strstr(r, "flathub"), flathub_set, NULL);
			g_free(r);
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	g_free(list);
	gtk_widget_show_all(soft_box);
}

/* =============================================================== PRINTERS */

static GtkWidget *pr_box;

static void pr_done(int status, const char *out, gpointer msg)
{
	if (status == 0)
		toast("%s", (const char *)msg);
	else {
		char *l = last_line(out);
		toast("Printers: %s", status == 126 || status == 127 ? "an administrator password is needed" : l ? l : "failed");
		g_free(l);
	}
	printers_shown();
}

static void pr_action(GtkButton *b, gpointer action)
{
	const char *name = g_object_get_data(G_OBJECT(b), "strata-printer");
	if (!strcmp(action, "test")) {
		const char *argv[] = { "lp", "-d", name, "/usr/share/cups/data/testprint", NULL };
		int st;
		g_free(run_capture(argv, &st));
		if (st == 0)
			toast("Test page sent to %s", name);
		else
			toast("Could not send a test page to %s", name);
	} else if (!strcmp(action, "default")) {
		const char *args[] = { "printer-default", name, NULL };
		admin_run(args, NULL, NULL, pr_done, "Default printer set");
	} else if (!strcmp(action, "remove")) {
		char *t = g_strdup_printf("Remove the printer %s?", name);
		if (confirm(t, "Documents waiting to print on it are cancelled.", "Remove")) {
			const char *args[] = { "printer-remove", name, NULL };
			admin_run(args, NULL, NULL, pr_done, "Printer removed");
		}
		g_free(t);
	}
}

static GtkWidget *pr_button(const char *label, const char *name, const char *action)
{
	GtkWidget *b = gtk_button_new_with_label(label);
	g_object_set_data_full(G_OBJECT(b), "strata-printer", g_strdup(name), g_free);
	g_signal_connect(b, "clicked", G_CALLBACK(pr_action), (gpointer)action);
	return b;
}

struct find {
	GtkWidget *dialog, *list, *status, *name, *add;
	gboolean searched; /* the search finished; whoever ends last frees */
};

static void found(int status, const char *out, gpointer d)
{
	struct find *f = d;
	if (!f->dialog) { /* the dialog was closed first */
		g_free(f);
		return;
	}
	f->searched = TRUE;
	char **lines = g_strsplit(out ? out : "", "\n", 0);
	int n = 0;
	for (int i = 0; lines[i]; i++) {
		char *bar = strchr(lines[i], '|');
		if (!bar || !strstr(lines[i], "://"))
			continue;
		*bar = '\0';
		GtkWidget *l = gtk_label_new(bar + 1);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		gtk_list_box_insert(GTK_LIST_BOX(f->list), l, -1);
		g_object_set_data_full(G_OBJECT(gtk_widget_get_parent(l)), "strata-uri", g_strdup(lines[i]), g_free);
		g_object_set_data_full(G_OBJECT(gtk_widget_get_parent(l)), "strata-info", g_strdup(bar + 1), g_free);
		n++;
	}
	g_strfreev(lines);
	gtk_label_set_text(GTK_LABEL(f->status), status != 0 ? "Could not search (an administrator password is needed)."
						   : n ? "Choose the printer:" : "No printer found. Is it on and connected?");
	gtk_widget_show_all(f->list);
}

static void pick(GtkListBox *lb, GtkListBoxRow *row, gpointer d)
{
	(void)lb;
	struct find *f = d;
	if (!row)
		return;
	const char *info = g_object_get_data(G_OBJECT(row), "strata-info");
	GString *n = g_string_new(NULL);
	for (const char *p = info; *p && n->len < 40; p++)
		g_string_append_c(n, g_ascii_isalnum(*p) || *p == '-' ? *p : '_');
	gtk_entry_set_text(GTK_ENTRY(f->name), n->str);
	g_string_free(n, TRUE);
	gtk_widget_set_sensitive(f->add, TRUE);
}

static void add_printer(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	struct find *f = g_new0(struct find, 1);
	f->dialog = gtk_dialog_new_with_buttons("Add a printer", S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
					       "Cancel", GTK_RESPONSE_CANCEL, NULL);
	f->add = gtk_dialog_add_button(GTK_DIALOG(f->dialog), "Add", GTK_RESPONSE_ACCEPT);
	gtk_widget_set_sensitive(f->add, FALSE);
	GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(f->dialog));
	gtk_container_set_border_width(GTK_CONTAINER(area), 16);
	gtk_box_set_spacing(GTK_BOX(area), 8);
	gtk_widget_set_size_request(f->dialog, 480, 360);
	f->status = gtk_label_new("Looking for printers on the network and on USB…");
	gtk_label_set_xalign(GTK_LABEL(f->status), 0);
	gtk_box_pack_start(GTK_BOX(area), f->status, FALSE, FALSE, 0);
	f->list = gtk_list_box_new();
	g_signal_connect(f->list, "row-selected", G_CALLBACK(pick), f);
	GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
	gtk_container_add(GTK_CONTAINER(sc), f->list);
	gtk_box_pack_start(GTK_BOX(area), sc, TRUE, TRUE, 0);
	GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(hb), gtk_label_new("Name"), FALSE, FALSE, 0);
	f->name = gtk_entry_new();
	gtk_box_pack_start(GTK_BOX(hb), f->name, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(area), hb, FALSE, FALSE, 0);
	gtk_widget_show_all(f->dialog);
	const char *args[] = { "printer-devices", NULL };
	admin_run(args, NULL, NULL, found, f);
	int r = gtk_dialog_run(GTK_DIALOG(f->dialog));
	GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(f->list));
	if (r == GTK_RESPONSE_ACCEPT && row) {
		const char *add[] = { "printer-add", gtk_entry_get_text(GTK_ENTRY(f->name)),
				      g_object_get_data(G_OBJECT(row), "strata-uri"), NULL };
		admin_run(add, NULL, NULL, pr_done, "Printer added");
	}
	GtkWidget *dlg = f->dialog;
	f->dialog = NULL; /* a late search result finds no dialog and frees f */
	gtk_widget_destroy(dlg);
	if (f->searched)
		g_free(f);
}

static void pr_installed(gboolean ok, gpointer d)
{
	(void)d;
	if (ok)
		printers_shown();
}

static void pr_install(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	static const char *const pk[] = { "cups", "cups-filters", "ipp-usb", NULL };
	install_packages("Printing", pk, pr_installed, NULL);
}

GtkWidget *page_printers(void)
{
	GtkWidget *p = page_new("PRINTERS", NULL);
	GtkWidget *col = g_object_get_data(G_OBJECT(p), "strata-column");
	pr_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(col), pr_box, FALSE, FALSE, 0);
	search_add("Add a printer", "print printer cups", pr_box);
	return p;
}

void printers_shown(void)
{
	box_clear(pr_box);
	GtkWidget *s = section_new(pr_box, "PRINTERS");
	if (!program_exists("lpstat")) {
		row_button(s, "Printing is not installed", "CUPS runs only while something prints or a printer is set up.",
			   "Install", pr_install, NULL);
		gtk_widget_show_all(pr_box);
		return;
	}
	const char *ld[] = { "lpstat", "-d", NULL }, *le[] = { "lpstat", "-e", NULL };
	char *def = run_capture(ld, NULL), *names = run_capture(le, NULL);
	char *dname = def && strchr(def, ':') ? g_strstrip(g_strdup(strchr(def, ':') + 1)) : NULL;
	char **list = g_strsplit(names ? names : "", "\n", 0);
	int n = 0;
	for (int i = 0; list[i]; i++) {
		if (!*g_strstrip(list[i]))
			continue;
		const char *lp[] = { "lpstat", "-p", list[i], NULL };
		char *st = run_capture(lp, NULL);
		char *state = st ? g_strstrip(g_strndup(st, strcspn(st, "\n"))) : g_strdup("");
		gboolean is_def = dname && !strcmp(dname, list[i]);
		char *sub = g_strdup_printf("%s%s", is_def ? "default  ·  " : "", strstr(state, "idle") ? "ready"
					    : strstr(state, "printing") ? "printing" : strstr(state, "disabled") ? "paused" : state);
		GtkWidget *bx = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_box_pack_start(GTK_BOX(bx), pr_button("Test page", list[i], "test"), FALSE, FALSE, 0);
		if (!is_def)
			gtk_box_pack_start(GTK_BOX(bx), pr_button("Make default", list[i], "default"), FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(bx), pr_button("Remove", list[i], "remove"), FALSE, FALSE, 0);
		row_new(s, list[i], sub, bx);
		g_free(sub);
		g_free(state);
		g_free(st);
		n++;
	}
	if (!n)
		note_new(s, "No printer yet. Network printers that print without drivers often appear by themselves.");
	row_button(s, "Add a printer", "Network (IPP Everywhere, AirPrint) and USB printers.", "Add…", add_printer, NULL);
	note_new(s, "Older printers may need a driver: Gutenprint or HPLIP in Software.");
	g_strfreev(list);
	g_free(names);
	g_free(def);
	g_free(dname);
	gtk_widget_show_all(pr_box);
}
