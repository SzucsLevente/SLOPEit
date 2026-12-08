// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-greet: the login screen, a greetd greeter. greetd runs
 * "strata-wm --greeter" as the _greetd user; strata-wm starts this program
 * and exits when it does, after which greetd starts the chosen session.
 *
 * greetd IPC: each message is a 32-bit native-endian length and a JSON
 * object. Replies are read from the main loop, never blocking it: after a
 * wrong password pam_unix makes greetd wait about two seconds.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <glib-unix.h>
#include <pwd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "auth.h"

static struct auth auth;
static int sock = -1;
static bool started;

static enum {
	ST_IDLE,       /* waiting for the user */
	ST_CREATING,   /* create_session sent */
	ST_PROMPT,     /* greetd asked something the user must type */
	ST_ANSWERING,  /* a response was sent */
	ST_STARTING,   /* start_session sent */
	ST_CANCELLING, /* cancel_session sent after a failure */
} state;

static char answer[256]; /* the typed password, kept for greetd's first secret prompt */
static bool asking_name;  /* no listed users: the field asks for a user name first */

/* ------------------------------------------------------------------- JSON */

static void json_str(GString *out, const char *s)
{
	g_string_append_c(out, '"');
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p == '"' || *p == '\\')
			g_string_append_printf(out, "\\%c", *p);
		else if (*p < 0x20)
			g_string_append_printf(out, "\\u%04x", *p);
		else
			g_string_append_c(out, (char)*p);
	}
	g_string_append_c(out, '"');
}

/* Decode a JSON string starting at *P (on the opening quote). */
static bool parse_string(const char **p, char *out, size_t n)
{
	const char *s = *p + 1;
	size_t o = 0;
	while (*s && *s != '"') {
		unsigned c = (unsigned char)*s++;
		if (c == '\\') {
			char e = *s++;
			switch (e) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'u': {
				char hex[5] = { 0 };
				for (int i = 0; i < 4 && *s; i++)
					hex[i] = *s++;
				gunichar u = (gunichar)strtoul(hex, NULL, 16);
				char buf[8];
				int len = g_unichar_to_utf8(u, buf);
				for (int i = 0; i < len && o + 1 < n; i++)
					out[o++] = buf[i];
				continue;
			}
			default: c = (unsigned char)e; break;
			}
		}
		if (o + 1 < n)
			out[o++] = (char)c;
	}
	if (out && n)
		out[o] = '\0';
	if (*s != '"')
		return false;
	*p = s + 1;
	return true;
}

/* Move past one JSON value (string, number, literal, object or array). */
static void skip_value(const char **p)
{
	const char *s = *p;
	int depth = 0;
	while (*s) {
		if (*s == '"') {
			if (!parse_string(&s, NULL, 0))
				break;
			if (depth == 0)
				break;
			continue;
		}
		if (*s == '{' || *s == '[') {
			depth++;
		} else if (*s == '}' || *s == ']') {
			if (depth == 0)
				break;
			if (--depth == 0) {
				s++;
				break;
			}
		} else if (*s == ',' && depth == 0) {
			break;
		}
		s++;
	}
	*p = s;
}

/* Value of top-level string member KEY of a flat object, or "" (absent or null). */
static void json_get(const char *json, const char *key, char *out, size_t n)
{
	out[0] = '\0';
	const char *s = strchr(json, '{');
	if (!s)
		return;
	s++;
	char k[64];
	for (;;) {
		while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t' || *s == '\r')
			s++;
		if (*s != '"' || !parse_string(&s, k, sizeof k))
			return;
		while (*s == ' ' || *s == ':')
			s++;
		if (!strcmp(k, key)) {
			if (*s == '"')
				parse_string(&s, out, n);
			return;
		}
		skip_value(&s);
	}
}

/* -------------------------------------------------------------------- IPC */

static bool send_msg(GString *json)
{
	uint32_t len = (uint32_t)json->len;
	bool ok = write(sock, &len, sizeof len) == sizeof len && write(sock, json->str, json->len) == (ssize_t)json->len;
	explicit_bzero(json->str, json->len); /* may hold a password */
	g_string_free(json, TRUE);
	if (!ok)
		auth_message(&auth, "Lost the connection to greetd", true);
	return ok;
}

static void send_create(const char *user)
{
	GString *j = g_string_new("{\"type\":\"create_session\",\"username\":");
	json_str(j, user);
	g_string_append_c(j, '}');
	state = ST_CREATING;
	send_msg(j);
}

static void send_response(const char *response)
{
	GString *j = g_string_new("{\"type\":\"post_auth_message_response\",\"response\":");
	if (response)
		json_str(j, response);
	else
		g_string_append(j, "null");
	g_string_append_c(j, '}');
	state = ST_ANSWERING;
	send_msg(j);
}

static void send_start(void)
{
	const char *cmd = strata_config_get(&auth.cfg, "greeter", "session", "strata-session");
	GString *j = g_string_new("{\"type\":\"start_session\",\"cmd\":[\"/bin/sh\",\"-c\",");
	json_str(j, cmd);
	g_string_append(j, "],\"env\":[]}");
	state = ST_STARTING;
	send_msg(j);
}

static void send_cancel(void)
{
	state = ST_CANCELLING;
	send_msg(g_string_new("{\"type\":\"cancel_session\"}"));
}

static void remember_user(void)
{
	char *path = g_build_filename(g_get_home_dir(), ".strata-last-user", NULL);
	g_file_set_contents(path, auth.user, -1, NULL); /* best effort */
	g_free(path);
}

static void back_to_idle(void)
{
	state = ST_IDLE;
	auth.busy = false;
	auth.secret = !asking_name;
	g_strlcpy(auth.prompt, asking_name ? "user name" : "password", sizeof auth.prompt);
	explicit_bzero(answer, sizeof answer);
	auth_redraw(&auth);
}

static void handle(const char *json)
{
	char type[32], sub[32], text[512];
	json_get(json, "type", type, sizeof type);
	if (!strcmp(type, "success")) {
		if (state == ST_STARTING) {
			/* greetd starts the session once the greeter exits. */
			started = true;
			remember_user();
			g_main_loop_quit(auth.loop);
		} else if (state == ST_CANCELLING) {
			back_to_idle();
		} else {
			send_start(); /* authenticated (or no password needed) */
		}
		return;
	}
	if (!strcmp(type, "error")) {
		json_get(json, "error_type", sub, sizeof sub);
		json_get(json, "description", text, sizeof text);
		bool auth_err = !strcmp(sub, "auth_error");
		if (auth_err) {
			auth.failures++;
			char m[128];
			if (auth.failures > 1)
				snprintf(m, sizeof m, "Wrong password (%d attempts)", auth.failures);
			else
				snprintf(m, sizeof m, "Wrong password");
			auth_message(&auth, m, true);
		} else {
			auth_message(&auth, text[0] ? text : "Login failed", true);
		}
		if (state == ST_CANCELLING || state == ST_STARTING)
			back_to_idle();
		else
			send_cancel();
		return;
	}
	if (!strcmp(type, "auth_message")) {
		json_get(json, "auth_message_type", sub, sizeof sub);
		json_get(json, "auth_message", text, sizeof text);
		g_strstrip(text);
		if (!strcmp(sub, "secret") || !strcmp(sub, "visible")) {
			if (answer[0] && !strcmp(sub, "secret")) {
				/* The password typed before Enter answers the first prompt. */
				char a[sizeof answer];
				memcpy(a, answer, sizeof a);
				explicit_bzero(answer, sizeof answer);
				send_response(a);
				explicit_bzero(a, sizeof a);
				return;
			}
			/* Something else (a one-time code, a new password): ask. */
			state = ST_PROMPT;
			auth.busy = false;
			auth.secret = !strcmp(sub, "secret");
			size_t l = strlen(text);
			while (l && text[l - 1] == ':')
				text[--l] = '\0';
			g_strlcpy(auth.prompt, text[0] ? text : "answer", sizeof auth.prompt);
			auth_message(&auth, "", false);
			return;
		}
		/* info or error text from PAM: show it, acknowledge it */
		auth_message(&auth, text, !strcmp(sub, "error"));
		send_response(NULL);
	}
}

static gboolean readable(gint fd, GIOCondition cond, gpointer data)
{
	(void)data;
	uint32_t len = 0;
	/* A reply and the hang-up can arrive together: read what is there first. */
	if (!(cond & G_IO_IN) || read(fd, &len, sizeof len) != sizeof len || len == 0 || len > 65536) {
		auth_message(&auth, "greetd closed the connection", true);
		auth.busy = true;
		return G_SOURCE_REMOVE;
	}
	char *buf = g_malloc(len + 1);
	size_t got = 0;
	while (got < len) {
		ssize_t r = read(fd, buf + got, len - got);
		if (r <= 0 && errno != EINTR)
			break;
		if (r > 0)
			got += (size_t)r;
	}
	buf[got] = '\0';
	if (got == len)
		handle(buf);
	g_free(buf);
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------ users */

static int user_cmp(const void *a, const void *b)
{
	return strcmp(((const struct auth_user *)a)->name, ((const struct auth_user *)b)->name);
}

static void load_users(void)
{
	struct passwd *pw;
	setpwent();
	while ((pw = getpwent()) && auth.nusers < AUTH_MAX_USERS) {
		/* People, not system accounts: regular UID range, a login shell. */
		if (pw->pw_uid < 1000 || pw->pw_uid >= 60000 || !pw->pw_shell ||
		    g_str_has_suffix(pw->pw_shell, "nologin") || g_str_has_suffix(pw->pw_shell, "false"))
			continue;
		int i = auth.nusers++;
		g_strlcpy(auth.users[i].name, pw->pw_name, sizeof auth.users[i].name);
		g_strlcpy(auth.users[i].real, pw->pw_gecos ? pw->pw_gecos : "", sizeof auth.users[i].real);
		auth.users[i].real[strcspn(auth.users[i].real, ",")] = '\0';
	}
	endpwent();
	qsort(auth.users, (size_t)auth.nusers, sizeof auth.users[0], user_cmp);

	char *last = NULL, *path = g_build_filename(g_get_home_dir(), ".strata-last-user", NULL);
	g_file_get_contents(path, &last, NULL, NULL);
	g_free(path);
	auth.sel = 0;
	for (int i = 0; last && i < auth.nusers; i++)
		if (!strcmp(auth.users[i].name, g_strstrip(last)))
			auth.sel = i;
	g_free(last);
	if (auth.nusers > 0) {
		g_strlcpy(auth.user, auth.users[auth.sel].name, sizeof auth.user);
		g_strlcpy(auth.real, auth.users[auth.sel].real, sizeof auth.real);
	}
	auth.show_users = true;
	asking_name = auth.nusers == 0;
}

/* ------------------------------------------------------------------- flow */

static void submit(struct auth *a)
{
	if (state == ST_PROMPT) {
		char t[sizeof a->text];
		memcpy(t, a->text, sizeof t);
		auth_clear(a);
		a->busy = true;
		auth_redraw(a);
		send_response(t);
		explicit_bzero(t, sizeof t);
		return;
	}
	if (state != ST_IDLE)
		return;
	if (asking_name) {
		if (a->len == 0)
			return;
		g_strlcpy(a->user, a->text, sizeof a->user);
		a->real[0] = '\0';
		auth_clear(a);
		asking_name = false;
		back_to_idle();
		return;
	}
	if (!a->user[0])
		return;
	memcpy(answer, a->text, a->len < sizeof answer - 1 ? a->len : sizeof answer - 1);
	auth_clear(a);
	a->busy = true;
	a->message[0] = '\0';
	a->failed = false;
	auth_redraw(a);
	send_create(a->user);
}

static void user_changed(struct auth *a)
{
	(void)a;
	a->failures = 0;
	if (state == ST_PROMPT)
		send_cancel();
}

static void create_surfaces(void)
{
	struct sui_output *o;
	wl_list_for_each(o, sui_app_outputs(auth.app), link) {
		struct sui_surface *s = sui_layer_new(auth.app, o, 3, "strata-greeter", &auth_surface_impl, &auth);
		if (!s)
			continue;
		sui_layer_set(s, 1 | 2 | 4 | 8, 0, 0, -1, 0, 0, 0, 0, 1);
		sui_surface_commit_initial(s);
	}
}

static gboolean on_signal(gpointer data)
{
	(void)data;
	g_main_loop_quit(auth.loop);
	return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
	if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		printf("Usage: strata-greet\nThe STRATA login screen; greetd runs it through \"strata-wm --greeter\".\n");
		return 0;
	}
	mlock(answer, sizeof answer);
	const char *path = getenv("GREETD_SOCK");
	if (!path || !*path) {
		fprintf(stderr, "strata-greet: GREETD_SOCK is not set (run it from greetd)\n");
		return 1;
	}
	sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	g_strlcpy(sa.sun_path, path, sizeof sa.sun_path);
	if (sock < 0 || connect(sock, (struct sockaddr *)&sa, sizeof sa) < 0) {
		fprintf(stderr, "strata-greet: cannot connect to greetd at %s: %s\n", path, strerror(errno));
		return 1;
	}
	GMainLoop *loop = g_main_loop_new(NULL, FALSE);
	load_users();
	if (!auth_init(&auth, loop))
		return 1;
	auth.submit = submit;
	auth.user_changed = user_changed;
	back_to_idle();
	g_unix_fd_add(sock, G_IO_IN | G_IO_HUP | G_IO_ERR, readable, NULL);
	g_unix_signal_add(SIGTERM, on_signal, NULL);
	g_unix_signal_add(SIGINT, on_signal, NULL);
	create_surfaces();
	g_main_loop_run(loop);
	auth_finish(&auth);
	close(sock);
	g_main_loop_unref(loop);
	return started ? 0 : 1;
}
