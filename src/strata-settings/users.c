// SPDX-License-Identifier: GPL-3.0-or-later
/* 11 USERS: your account, the other people on this computer, its name. */
#include <grp.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <string.h>
#include <unistd.h>

#include "settings.h"

static GtkWidget *me_name, *me_kind, *auto_sw, *others, *host_entry;
static gboolean users_loading;

static gboolean is_admin(const char *login)
{
	struct group *g = getgrnam("sudo");
	for (char **m = g ? g->gr_mem : NULL; m && *m; m++)
		if (!strcmp(*m, login))
			return TRUE;
	return FALSE;
}

static char *real_name(const struct passwd *pw)
{
	char *r = g_strdup(pw->pw_gecos ? pw->pw_gecos : "");
	r[strcspn(r, ",")] = '\0';
	return r;
}

static char *autologin_user(void)
{
	char *f = NULL;
	if (!g_file_get_contents("/etc/greetd/strata.toml", &f, NULL, NULL))
		return NULL;
	char *sec = strstr(f, "[initial_session]"), *u = sec ? strstr(sec, "user = \"") : NULL, *r = NULL;
	if (u) {
		u += 8;
		r = g_strndup(u, strcspn(u, "\""));
	}
	g_free(f);
	return r;
}

static void admin_result(int status, const char *out, gpointer msg)
{
	if (status == 0) {
		if (msg)
			toast("%s", (const char *)msg);
	} else {
		char *l = last_line(out);
		toast("Not changed: %s", status == 126 || status == 127 ? "an administrator password is needed" : l ? l : "failed");
		g_free(l);
	}
	users_shown();
}

/* ------------------------------------------------------ own password (PAM) */

struct pw_job {
	char user[64];
	char answers[3][256]; /* current, new, new again */
	int next;
	int result;
	char message[256];
};

static int pw_conv(int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
	struct pw_job *j = data;
	struct pam_response *r = calloc((size_t)n, sizeof *r);
	if (!r)
		return PAM_BUF_ERR;
	for (int i = 0; i < n; i++) {
		if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON) {
			/* pam_unix asks: current, new, retype (the current one is
			 * skipped when it is not needed). */
			const char *m = msg[i]->msg ? msg[i]->msg : "";
			int k = j->next < 3 ? j->next : 2;
			if (j->next == 0 && (strstr(m, "New") || strstr(m, "new")))
				k = 1, j->next = 1;
			r[i].resp = strdup(j->answers[k]);
			j->next = k + 1;
		} else if (msg[i]->msg_style == PAM_ERROR_MSG && msg[i]->msg) {
			g_strlcpy(j->message, msg[i]->msg, sizeof j->message);
		}
	}
	*resp = r;
	return PAM_SUCCESS;
}

static gboolean pw_done(gpointer data)
{
	struct pw_job *j = data;
	if (j->result == PAM_SUCCESS)
		toast("Password changed");
	else
		toast("Password not changed: %s", j->message[0] ? j->message
						   : j->result == PAM_AUTHTOK_ERR || j->result == PAM_AUTH_ERR ? "the current password is wrong"
						   : "it was refused (too short or too simple?)");
	explicit_bzero(j, sizeof *j);
	g_free(j);
	return G_SOURCE_REMOVE;
}

static gpointer pw_thread(gpointer data)
{
	struct pw_job *j = data;
	struct pam_conv conv = { pw_conv, j };
	pam_handle_t *h = NULL;
	int r = pam_start("passwd", j->user, &conv, &h);
	if (r == PAM_SUCCESS)
		r = pam_chauthtok(h, 0);
	if (h)
		pam_end(h, r);
	j->result = r;
	g_idle_add(pw_done, j);
	return NULL;
}

static void change_password(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	const char *lbl[] = { "Current password", "New password", "New password again" };
	const gboolean secret[] = { TRUE, TRUE, TRUE };
	char *v[3] = { 0 };
	if (!form_dialog("Change your password", "At least 8 characters; a short sentence is easy to remember and hard to guess.",
			 "Change", 3, lbl, secret, NULL, v))
		return;
	if (strcmp(v[1], v[2]))
		toast("The two new passwords are different");
	else if (strlen(v[1]) < 6)
		toast("The new password is too short");
	else {
		struct pw_job *j = g_new0(struct pw_job, 1);
		g_strlcpy(j->user, g_get_user_name(), sizeof j->user);
		for (int i = 0; i < 3; i++)
			g_strlcpy(j->answers[i], v[i], sizeof j->answers[i]);
		GThread *t = g_thread_try_new("passwd", pw_thread, j, NULL);
		if (t)
			g_thread_unref(t);
		toast("Changing the password…");
	}
	for (int i = 0; i < 3; i++)
		if (v[i]) {
			explicit_bzero(v[i], strlen(v[i]));
			g_free(v[i]);
		}
}

/* ------------------------------------------------------------- the others */

static gboolean auto_set(GtkSwitch *sw, gboolean on, gpointer d)
{
	(void)d;
	if (switch_setting(sw) || users_loading)
		return FALSE;
	const char *args[] = { "autologin", on ? g_get_user_name() : "off", NULL };
	admin_switch(sw, on, args, on ? "This account starts without the login screen" : "The login screen asks for the password");
	return TRUE;
}

static void user_action(GtkButton *b, gpointer action)
{
	const char *login = g_object_get_data(G_OBJECT(b), "strata-login");
	if (!strcmp(action, "admin-on") || !strcmp(action, "admin-off")) {
		const char *args[] = { "user-admin", login, !strcmp(action, "admin-on") ? "on" : "off", NULL };
		admin_run(args, NULL, NULL, admin_result, "Saved");
	} else if (!strcmp(action, "password")) {
		const char *lbl[] = { "New password", "Again" };
		const gboolean secret[] = { TRUE, TRUE };
		char *v[2] = { 0 };
		char *t = g_strdup_printf("A new password for %s. Tell them, and ask them to change it.", login);
		if (form_dialog("Reset password", t, "Reset", 2, lbl, secret, NULL, v)) {
			if (strcmp(v[0], v[1]) || !*v[0])
				toast("The two passwords are different or empty");
			else {
				const char *args[] = { "user-password", login, NULL };
				admin_run(args, v[0], NULL, admin_result, "Password reset");
			}
		}
		g_free(t);
		for (int i = 0; i < 2; i++)
			if (v[i]) {
				explicit_bzero(v[i], strlen(v[i]));
				g_free(v[i]);
			}
	} else if (!strcmp(action, "remove")) {
		GtkWidget *dlg = gtk_message_dialog_new(S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
							GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "Remove %s?", login);
		gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
							 "They can no longer log in. Their files can stay in /home for you to copy.");
		gtk_dialog_add_buttons(GTK_DIALOG(dlg), "Cancel", GTK_RESPONSE_CANCEL, "Remove with files", 2,
				       "Remove, keep files", 1, NULL);
		int r = gtk_dialog_run(GTK_DIALOG(dlg));
		gtk_widget_destroy(dlg);
		if (r == 1 || r == 2) {
			const char *args[] = { "user-del", login, r == 2 ? "remove-home" : "keep-home", NULL };
			admin_run(args, NULL, NULL, admin_result, "Account removed");
		}
	}
}

static GtkWidget *ubutton(const char *label, const char *login, const char *action)
{
	GtkWidget *b = gtk_button_new_with_label(label);
	g_object_set_data_full(G_OBJECT(b), "strata-login", g_strdup(login), g_free);
	g_signal_connect(b, "clicked", G_CALLBACK(user_action), (gpointer)action);
	return b;
}

static char *suggest_login(const char *full)
{
	/* "Ádám Kovács" -> "adam": ASCII-fold the first word, lowercase. */
	char *ascii = g_str_to_ascii(full, NULL);
	GString *s = g_string_new(NULL);
	for (const char *p = ascii; *p && *p != ' ' && s->len < 24; p++)
		if (g_ascii_isalnum(*p))
			g_string_append_c(s, g_ascii_tolower(*p));
	g_free(ascii);
	if (s->len && g_ascii_isdigit(s->str[0]))
		g_string_prepend_c(s, 'u');
	return g_string_free(s, FALSE);
}

static void name_changed(GtkEntry *name, gpointer login)
{
	if (g_object_get_data(G_OBJECT(login), "strata-edited"))
		return;
	char *l = suggest_login(gtk_entry_get_text(name));
	g_signal_handlers_block_matched(login, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, login);
	gtk_entry_set_text(GTK_ENTRY(login), l);
	g_signal_handlers_unblock_matched(login, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, login);
	g_free(l);
}

static void login_edited(GtkEditable *e, gpointer login)
{
	(void)e;
	g_object_set_data(G_OBJECT(login), "strata-edited", GINT_TO_POINTER(1));
}

static void add_person(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	GtkWidget *dlg = gtk_dialog_new_with_buttons("Add a person", S.win, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
						     "Cancel", GTK_RESPONSE_CANCEL, "Add", GTK_RESPONSE_ACCEPT, NULL);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	gtk_container_set_border_width(GTK_CONTAINER(area), 16);
	GtkWidget *g = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(g), 8);
	gtk_grid_set_column_spacing(GTK_GRID(g), 12);
	const char *labels[] = { "Full name", "User name", "Password", "Again" };
	GtkWidget *e[4];
	for (int i = 0; i < 4; i++) {
		GtkWidget *l = gtk_label_new(labels[i]);
		gtk_label_set_xalign(GTK_LABEL(l), 0);
		e[i] = gtk_entry_new();
		gtk_widget_set_hexpand(e[i], TRUE);
		gtk_entry_set_activates_default(GTK_ENTRY(e[i]), TRUE);
		if (i >= 2)
			gtk_entry_set_visibility(GTK_ENTRY(e[i]), FALSE);
		gtk_grid_attach(GTK_GRID(g), l, 0, i, 1, 1);
		gtk_grid_attach(GTK_GRID(g), e[i], 1, i, 1, 1);
	}
	g_signal_connect(e[0], "changed", G_CALLBACK(name_changed), e[1]);
	g_signal_connect(e[1], "changed", G_CALLBACK(login_edited), e[1]);
	GtkWidget *adm = gtk_check_button_new_with_label("Administrator: can install software and change the whole system");
	gtk_grid_attach(GTK_GRID(g), adm, 0, 4, 2, 1);
	gtk_box_pack_start(GTK_BOX(area), g, FALSE, FALSE, 0);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		const char *full = gtk_entry_get_text(GTK_ENTRY(e[0])), *login = gtk_entry_get_text(GTK_ENTRY(e[1]));
		const char *p1 = gtk_entry_get_text(GTK_ENTRY(e[2])), *p2 = gtk_entry_get_text(GTK_ENTRY(e[3]));
		if (!g_regex_match_simple("^[a-z][-a-z0-9_]{0,31}$", login, 0, 0))
			toast("User names start with a small letter and use a-z, 0-9, - and _");
		else if (strcmp(p1, p2) || !*p1)
			toast("The two passwords are different or empty");
		else {
			const char *args[] = { "user-add", login, full,
					       gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(adm)) ? "admin" : "standard", NULL };
			admin_run(args, p1, NULL, admin_result, "Account added");
		}
	}
	gtk_entry_set_text(GTK_ENTRY(e[2]), "");
	gtk_entry_set_text(GTK_ENTRY(e[3]), "");
	gtk_widget_destroy(dlg);
}

static void host_save(GtkButton *b, gpointer d)
{
	(void)b; (void)d;
	const char *args[] = { "hostname", gtk_entry_get_text(GTK_ENTRY(host_entry)), NULL };
	admin_run(args, NULL, NULL, admin_result, "Computer renamed");
}

GtkWidget *page_users(void)
{
	GtkWidget *p = page_new("USERS", NULL);
	GtkWidget *s = section_new(p, "YOU");
	me_name = row_value(s, "Name", "");
	me_kind = row_value(s, "Account", "");
	row_button(s, "Password", NULL, "Change…", change_password, NULL);
	auto_sw = row_switch(s, "Log in without the login screen",
			     "Only for a computer nobody else can reach: anyone at it gets your files.", FALSE, auto_set, NULL);
	s = section_new(p, "OTHER PEOPLE");
	others = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(s), others, FALSE, FALSE, 0);
	row_button(s, "Add a person", "Each person gets their own files and settings.", "Add…", add_person, NULL);
	s = section_new(p, "THIS COMPUTER");
	GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	host_entry = gtk_entry_new();
	gtk_entry_set_width_chars(GTK_ENTRY(host_entry), 20);
	GtkWidget *save = gtk_button_new_with_label("Rename");
	g_signal_connect(save, "clicked", G_CALLBACK(host_save), NULL);
	gtk_box_pack_start(GTK_BOX(hb), host_entry, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hb), save, FALSE, FALSE, 0);
	row_new(s, "Computer name", "How other computers and printers on the network see it.", hb);
	return p;
}

void users_shown(void)
{
	users_loading = TRUE;
	const char *me = g_get_user_name();
	struct passwd *pw = getpwnam(me);
	char *rn = pw ? real_name(pw) : g_strdup("");
	gtk_label_set_text(GTK_LABEL(me_name), *rn ? rn : me);
	g_free(rn);
	char *k = g_strdup_printf("%s  ·  %s", me, is_admin(me) ? "administrator" : "standard");
	gtk_label_set_text(GTK_LABEL(me_kind), k);
	g_free(k);
	char *al = autologin_user();
	switch_set_quiet(auto_sw, al && !strcmp(al, me));
	gtk_widget_set_sensitive(auto_sw, g_file_test("/etc/greetd/strata.toml", G_FILE_TEST_EXISTS));
	g_free(al);

	box_clear(others);
	int n = 0;
	setpwent();
	while ((pw = getpwent())) {
		if (pw->pw_uid < 1000 || pw->pw_uid >= 60000 || !strcmp(pw->pw_name, me) ||
		    g_str_has_suffix(pw->pw_shell ? pw->pw_shell : "", "nologin"))
			continue;
		char *r = real_name(pw);
		gboolean admin = is_admin(pw->pw_name);
		char *sub = g_strdup_printf("%s  ·  %s", pw->pw_name, admin ? "administrator" : "standard");
		GtkWidget *bx = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_box_pack_start(GTK_BOX(bx), ubutton(admin ? "Make standard" : "Make administrator", pw->pw_name,
						       admin ? "admin-off" : "admin-on"), FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(bx), ubutton("Reset password", pw->pw_name, "password"), FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(bx), ubutton("Remove", pw->pw_name, "remove"), FALSE, FALSE, 0);
		row_new(others, *r ? r : pw->pw_name, sub, bx);
		g_free(sub);
		g_free(r);
		n++;
	}
	endpwent();
	if (!n)
		note_new(others, "Only you use this computer.");
	gtk_widget_show_all(others);
	char host[256] = "";
	gethostname(host, sizeof host - 1);
	gtk_entry_set_text(GTK_ENTRY(host_entry), host);
	users_loading = FALSE;
}
