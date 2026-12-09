// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-polkit-agent: answers polkit's "is this really an administrator?"
 * for the graphical session. When Settings (pkexec strata-admin), a package
 * tool or any program asks polkit for a privileged action, this shows one
 * card over the desktop: what is being asked, whose password, a password
 * field. The password goes only to polkit's setuid helper, through
 * PolkitAgentSession; this process never checks it itself.
 *
 * Requests are queued and shown one at a time.
 */
#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE
#define _GNU_SOURCE
#include <glib-unix.h>
#include <polkitagent/polkitagent.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "strata.h"
#include "ui.h"

#define MAX_IDS 16

struct request {
	GTask *task;
	char *cookie;
	char message[256];
	PolkitIdentity *ids[MAX_IDS];
	char id_names[MAX_IDS][160];
	int nids, sel;
	PolkitAgentSession *session;
	bool waiting;      /* polkit asked for the password: Enter sends it */
	bool cancelled;
	char prompt[64];
	char error[200];
	GCancellable *cancellable;
	gulong cancel_id;
};

static struct {
	struct sui_app *app;
	struct strata_config cfg;
	struct strata_theme theme;
	struct sui_surface *surface;
	GQueue queue;         /* struct request *, head is shown */
	char text[256];       /* typed password, mlock'ed */
	size_t len;
} G;

static void request_start(struct request *r);

/* ------------------------------------------------------------------ style */

static int sc(const struct sd_canvas *c, double v) { return (int)(v * c->scale + 0.5); }
static uint32_t col(enum strata_color_role r) { return G.theme.color[r]; }
static struct fcft_font *font(const struct sd_canvas *c, bool mono, int px)
{
	double ts = G.cfg.text_scale > 0 ? G.cfg.text_scale : 1.0;
	return sd_font(mono ? G.theme.font_mono : G.theme.font_sans, (int)(px * ts * c->scale + 0.5));
}

static void clear_text(void)
{
	explicit_bzero(G.text, sizeof G.text);
	G.len = 0;
}

static struct request *current(void) { return g_queue_peek_head(&G.queue); }

/* ------------------------------------------------------------------- draw */

#define CARD_W 480
#define CARD_H 268

static void draw(struct sui_surface *s, struct sd_canvas *c)
{
	struct request *r = current();
	sd_fill(c, (col(STRATA_COLOR_VOID) & 0x00ffffff) | 0xc0000000u, 0, 0, c->width, c->height);
	if (!r)
		return;
	int W = s->width, H = s->height;
	int cw = CARD_W < W - 32 ? CARD_W : W - 32;
	int x0 = (W - cw) / 2, y0 = (H - CARD_H) / 2;
	int X = sc(c, x0), Y = sc(c, y0), CW = sc(c, cw), CH = sc(c, CARD_H), pad = sc(c, 20);
	sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), X, Y, CW, CH, sc(c, 12));
	sd_chamfer_outline(c, col(STRATA_COLOR_ACCENT), X, Y, CW, CH, sc(c, 12), c->scale);

	struct fcft_font *lab = font(c, true, G.theme.label_size), *ui = font(c, false, G.theme.font_size);
	struct fcft_font *big = font(c, false, G.theme.lens_size);
	int y = Y + sc(c, 14);
	sd_text(c, lab, X + pad, sd_baseline(lab, y, sc(c, 22)), col(STRATA_COLOR_MUTED), "ADMINISTRATOR PASSWORD", CW);
	if (g_queue_get_length(&G.queue) > 1) {
		char n[32];
		snprintf(n, sizeof n, "1 of %u", g_queue_get_length(&G.queue));
		sd_text_right(c, lab, X + CW - pad, sd_baseline(lab, y, sc(c, 22)), col(STRATA_COLOR_FAINT), n, CW / 3);
	}
	y += sc(c, 30);

	/* The request, wrapped to two lines. */
	const char *m = r->message;
	for (int line = 0; line < 2 && *m; line++) {
		char buf[256];
		size_t n = strlen(m), fit = n;
		while (fit > 0 && sd_text_width(ui, (snprintf(buf, sizeof buf, "%.*s", (int)fit, m), buf)) > CW - 2 * pad)
			fit--;
		if (fit < n && line == 0) { /* break at a space */
			size_t sp = fit;
			while (sp > 0 && m[sp] != ' ')
				sp--;
			if (sp > 0)
				fit = sp;
		}
		snprintf(buf, sizeof buf, "%.*s", (int)fit, m);
		sd_text(c, ui, X + pad, sd_baseline(ui, y, sc(c, 22)), col(STRATA_COLOR_TEXT), buf, CW - 2 * pad);
		m += fit;
		while (*m == ' ')
			m++;
		y += sc(c, 22);
	}
	y += sc(c, 8);

	/* Whose password. */
	char who[220];
	snprintf(who, sizeof who, "%s%s", r->nids > 1 ? "↑↓  " : "", r->nids ? r->id_names[r->sel] : "?");
	sd_text(c, lab, X + pad, sd_baseline(lab, y, sc(c, 22)), col(STRATA_COLOR_MUTED), who, CW - 2 * pad);
	y += sc(c, 30);

	/* The field. */
	int fh = sc(c, 44), fx = X + pad, fw = CW - 2 * pad;
	uint32_t edge = r->error[0] ? col(STRATA_COLOR_CRIT) : col(STRATA_COLOR_ACCENT);
	sd_chamfer_fill(c, col(STRATA_COLOR_BASE), fx, y, fw, fh, sc(c, 8));
	sd_chamfer_outline(c, edge, fx, y, fw, fh, sc(c, 8), c->scale);
	double is = 15 * c->scale;
	sd_icon(c, SD_ICON_LOCK, fx + sc(c, 14), y + (fh - is) / 2, is, 1.5 * c->scale, edge, 0);
	int tx = fx + sc(c, 42), cx = tx;
	if (G.len == 0) {
		sd_text(c, big, tx + sc(c, 8), sd_baseline(big, y, fh), col(STRATA_COLOR_FAINT),
			r->waiting ? (r->prompt[0] ? r->prompt : "password") : "checking…", fw - sc(c, 60));
	} else {
		glong n = g_utf8_strlen(G.text, (gssize)G.len);
		double rr = 3.5 * c->scale, step = 13 * c->scale;
		int maxd = (int)((fw - sc(c, 60)) / step);
		for (glong i = 0; i < n && i < maxd; i++)
			sd_disc(c, tx + rr + i * step, y + fh / 2.0, rr, col(STRATA_COLOR_TEXT));
		cx = tx + (int)((n < maxd ? n : maxd) * step);
	}
	if (r->waiting)
		sd_fill(c, col(STRATA_COLOR_ACCENT), cx + sc(c, 2), y + sc(c, 12), sc(c, 2), fh - sc(c, 24));
	y += fh + sc(c, 8);
	if (r->error[0])
		sd_text(c, ui, X + pad, sd_baseline(ui, y, sc(c, 22)), col(STRATA_COLOR_CRIT), r->error, CW - 2 * pad);
	sd_text(c, lab, X + pad, sd_baseline(lab, Y + CH - sc(c, 34), sc(c, 26)), col(STRATA_COLOR_FAINT),
		"⏎  authenticate    esc  cancel", CW - 2 * pad);
}

static void redraw(void)
{
	if (G.surface)
		sui_surface_redraw(G.surface);
}

/* --------------------------------------------------------------- requests */

static void request_free(struct request *r)
{
	if (r->session) {
		g_signal_handlers_disconnect_by_data(r->session, r);
		g_object_unref(r->session);
	}
	if (r->cancel_id)
		g_cancellable_disconnect(r->cancellable, r->cancel_id);
	g_clear_object(&r->cancellable);
	for (int i = 0; i < r->nids; i++)
		g_object_unref(r->ids[i]);
	g_free(r->cookie);
	g_free(r);
}

static void request_finish(struct request *r, bool ok)
{
	/* One line per request in the session log (the journal, through strata-wm). */
	fprintf(stderr, "strata-polkit-agent: %s\n", ok ? "authentication granted" : "authentication cancelled");
	if (ok)
		g_task_return_boolean(r->task, TRUE);
	else
		g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication was cancelled");
	g_object_unref(r->task);
	bool was_current = current() == r;
	g_queue_remove(&G.queue, r);
	request_free(r);
	clear_text();
	if (!was_current)
		return;
	if (current()) {
		request_start(current());
	} else if (G.surface) {
		sui_surface_destroy(G.surface);
		G.surface = NULL;
	}
}

static void on_request(PolkitAgentSession *s, const char *prompt, gboolean echo_on, gpointer data)
{
	(void)s; (void)echo_on;
	struct request *r = data;
	r->waiting = true;
	/* PAM's prompt is usually "Password: ": show it as the placeholder. */
	g_strlcpy(r->prompt, prompt ? prompt : "", sizeof r->prompt);
	g_strstrip(r->prompt);
	size_t l = strlen(r->prompt);
	while (l && r->prompt[l - 1] == ':')
		r->prompt[--l] = '\0';
	for (char *p = r->prompt; *p; p++)
		*p = (char)g_ascii_tolower(*p);
	redraw();
}

static void on_error(PolkitAgentSession *s, const char *text, gpointer data)
{
	(void)s;
	struct request *r = data;
	g_strlcpy(r->error, text ? text : "", sizeof r->error);
	redraw();
}

static void session_begin(struct request *r);

static void on_completed(PolkitAgentSession *s, gboolean gained, gpointer data)
{
	(void)s;
	struct request *r = data;
	if (gained) {
		request_finish(r, true);
		return;
	}
	if (r->cancelled) {
		request_finish(r, false);
		return;
	}
	/* Wrong password: ask again with a fresh session (polkit's helper
	 * handles one conversation per session). */
	if (!r->error[0])
		g_strlcpy(r->error, "Wrong password", sizeof r->error);
	clear_text();
	session_begin(r);
	redraw();
}

static void session_begin(struct request *r)
{
	if (r->session) {
		g_signal_handlers_disconnect_by_data(r->session, r);
		g_object_unref(r->session);
	}
	r->waiting = false;
	r->session = polkit_agent_session_new(r->ids[r->sel], r->cookie);
	g_signal_connect(r->session, "request", G_CALLBACK(on_request), r);
	g_signal_connect(r->session, "show-error", G_CALLBACK(on_error), r);
	g_signal_connect(r->session, "completed", G_CALLBACK(on_completed), r);
	polkit_agent_session_initiate(r->session);
}

static void cancel(struct request *r)
{
	r->cancelled = true;
	if (r->session)
		polkit_agent_session_cancel(r->session); /* emits "completed" (not gained) */
	else
		request_finish(r, false);
}

static gboolean cancelled_idle(gpointer data)
{
	struct request *r = data;
	if (g_queue_find(&G.queue, r))
		cancel(r);
	return G_SOURCE_REMOVE;
}

static void on_cancelled(GCancellable *c, gpointer data)
{
	(void)c;
	g_idle_add(cancelled_idle, data); /* not from inside the cancellable's handler */
}

/* --------------------------------------------------------------- surface */

static void key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s;
	struct request *r = current();
	if (!r)
		return;
	switch (sym) {
	case XKB_KEY_Escape:
		cancel(r);
		return;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		if (r->waiting && r->session) {
			r->waiting = false;
			r->error[0] = '\0';
			polkit_agent_session_response(r->session, G.text);
			clear_text();
		}
		break;
	case XKB_KEY_BackSpace:
		if (mods & SUI_CTRL)
			clear_text();
		else if (G.len) {
			char *prev = g_utf8_find_prev_char(G.text, G.text + G.len);
			size_t at = prev ? (size_t)(prev - G.text) : 0;
			explicit_bzero(G.text + at, G.len - at);
			G.len = at;
		}
		break;
	case XKB_KEY_Up:
	case XKB_KEY_Down:
		if (r->nids > 1) {
			r->sel = (r->sel + (sym == XKB_KEY_Down ? 1 : r->nids - 1)) % r->nids;
			r->error[0] = '\0';
			clear_text();
			session_begin(r);
		}
		break;
	default:
		if (!r->waiting || (mods & (SUI_CTRL | SUI_ALT | SUI_SUPER)) || !utf8[0] || (unsigned char)utf8[0] < 0x20 ||
		    utf8[0] == 0x7f)
			return;
		size_t n = strlen(utf8);
		if (G.len + n < sizeof G.text) {
			memcpy(G.text + G.len, utf8, n);
			G.len += n;
			G.text[G.len] = '\0';
		}
		break;
	}
	redraw();
}

static void closed(struct sui_surface *s)
{
	sui_surface_destroy(s);
	G.surface = NULL;
}

static const struct sui_surface_impl impl = { .draw = draw, .key = key, .closed = closed };

static void request_start(struct request *r)
{
	if (!G.surface) {
		G.surface = sui_layer_new(G.app, NULL, 3, "strata-polkit", &impl, NULL);
		if (G.surface) {
			sui_layer_set(G.surface, 1 | 2 | 4 | 8, 0, 0, -1, 0, 0, 0, 0, 1);
			sui_surface_commit_initial(G.surface);
		}
	}
	session_begin(r);
	redraw();
}

/* ---------------------------------------------------------------- listener */

typedef struct { PolkitAgentListener parent; } StrataListener;
typedef struct { PolkitAgentListenerClass parent_class; } StrataListenerClass;
GType strata_listener_get_type(void);
G_DEFINE_TYPE(StrataListener, strata_listener, POLKIT_AGENT_TYPE_LISTENER)

static void identity_name(PolkitIdentity *id, char *out, size_t n)
{
	if (POLKIT_IS_UNIX_USER(id)) {
		uid_t uid = (uid_t)polkit_unix_user_get_uid(POLKIT_UNIX_USER(id));
		struct passwd *pw = getpwuid(uid);
		if (pw) {
			char real[128] = "";
			g_strlcpy(real, pw->pw_gecos ? pw->pw_gecos : "", sizeof real);
			real[strcspn(real, ",")] = '\0';
			if (real[0])
				snprintf(out, n, "as %s (%s)", real, pw->pw_name);
			else
				snprintf(out, n, "as %s", pw->pw_name);
			return;
		}
		snprintf(out, n, "as user %u", (unsigned)uid);
		return;
	}
	char *s = polkit_identity_to_string(id);
	snprintf(out, n, "as %s", s);
	g_free(s);
}

static void initiate(PolkitAgentListener *l, const gchar *action_id, const gchar *message, const gchar *icon_name,
		     PolkitDetails *details, const gchar *cookie, GList *identities, GCancellable *cancellable,
		     GAsyncReadyCallback callback, gpointer user_data)
{
	(void)action_id; (void)icon_name; (void)details;
	struct request *r = g_new0(struct request, 1);
	r->task = g_task_new(l, cancellable, callback, user_data);
	r->cookie = g_strdup(cookie);
	g_strlcpy(r->message, message && *message ? message : "An application needs administrator rights", sizeof r->message);
	uid_t me = getuid();
	for (GList *i = identities; i && r->nids < MAX_IDS; i = i->next) {
		PolkitIdentity *id = i->data;
		if (!POLKIT_IS_UNIX_USER(id))
			continue; /* polkitd already expands groups into their members */
		int k = r->nids++;
		r->ids[k] = g_object_ref(id);
		identity_name(id, r->id_names[k], sizeof r->id_names[k]);
		/* Ask for the person's own password when they are an administrator. */
		if ((uid_t)polkit_unix_user_get_uid(POLKIT_UNIX_USER(id)) == me)
			r->sel = k;
	}
	if (r->nids == 0) {
		g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "No user to authenticate as");
		g_object_unref(r->task);
		g_free(r->cookie);
		g_free(r);
		return;
	}
	if (cancellable) {
		r->cancellable = g_object_ref(cancellable);
		r->cancel_id = g_cancellable_connect(cancellable, G_CALLBACK(on_cancelled), r, NULL);
	}
	fprintf(stderr, "strata-polkit-agent: authentication requested for %s (%d identit%s)\n", action_id, r->nids,
		r->nids == 1 ? "y" : "ies");
	g_queue_push_tail(&G.queue, r);
	if (current() == r)
		request_start(r);
	else
		redraw(); /* "1 of 2" */
}

static gboolean initiate_finish(PolkitAgentListener *l, GAsyncResult *res, GError **error)
{
	(void)l;
	return g_task_propagate_boolean(G_TASK(res), error);
}

static void strata_listener_init(StrataListener *self) { (void)self; }

static void strata_listener_class_init(StrataListenerClass *klass)
{
	PolkitAgentListenerClass *k = POLKIT_AGENT_LISTENER_CLASS(klass);
	k->initiate_authentication = initiate;
	k->initiate_authentication_finish = initiate_finish;
}

/* ------------------------------------------------------------------- main */

static struct {
	PolkitAgentListener *listener;
	PolkitSubject *subject;
	gpointer handle;
} reg;

static void polkit_appeared(GDBusConnection *c, const char *name, const char *owner, gpointer d)
{
	(void)c; (void)name; (void)d;
	if (reg.handle)
		polkit_agent_listener_unregister(reg.handle); /* a new polkitd: register again */
	GError *e = NULL;
	reg.handle = polkit_agent_listener_register(reg.listener, POLKIT_AGENT_REGISTER_FLAGS_NONE, reg.subject,
						    "/org/strata/PolicyKit1/AuthenticationAgent", NULL, &e);
	if (reg.handle)
		fprintf(stderr, "strata-polkit-agent: registered with polkit (%s)\n", owner);
	else {
		fprintf(stderr, "strata-polkit-agent: cannot register with polkit: %s\n", e ? e->message : "?");
		g_clear_error(&e);
	}
}

static void polkit_vanished(GDBusConnection *c, const char *name, gpointer d)
{
	(void)c; (void)name; (void)d;
	/* Requests in flight are gone with polkitd: close the card. */
	while (current())
		request_finish(current(), false);
}

static gboolean on_signal(gpointer data)
{
	g_main_loop_quit(data);
	return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
	(void)argc; (void)argv;
	mlock(&G, sizeof G);
	strata_config_load(&G.cfg);
	char err[256];
	if (strata_theme_load(&G.theme, G.cfg.theme, G.cfg.accent, err, sizeof err) < 0 &&
	    strata_theme_load(&G.theme, "basalt", NULL, err, sizeof err) < 0) {
		fprintf(stderr, "strata-polkit-agent: %s\n", err);
		return 1;
	}
	sd_init();
	GMainLoop *loop = g_main_loop_new(NULL, FALSE);
	G.app = sui_app_new(loop);
	if (!G.app) {
		fprintf(stderr, "strata-polkit-agent: cannot connect to the Wayland compositor\n");
		return 1;
	}
	g_queue_init(&G.queue);

	/* Register for this login session. Started from the compositor, the
	 * process may live in the user's service manager rather than in the
	 * session scope, so the session id from the environment comes first. */
	GError *e = NULL;
	PolkitSubject *subject = NULL;
	const char *sid = getenv("XDG_SESSION_ID");
	if (sid && *sid)
		subject = polkit_unix_session_new(sid);
	else
		subject = polkit_unix_session_new_for_process_sync((gint)getpid(), NULL, &e);
	if (!subject) {
		fprintf(stderr, "strata-polkit-agent: no login session: %s\n", e ? e->message : "?");
		return 1;
	}
	reg.listener = g_object_new(strata_listener_get_type(), NULL);
	reg.subject = subject;
	/* Register whenever polkitd is there: it forgets its agents when it
	 * restarts (an upgrade), so the session would otherwise lose its
	 * password prompts until the next login. AUTO_START starts it (it is
	 * D-Bus activated). */
	guint watch = g_bus_watch_name(G_BUS_TYPE_SYSTEM, "org.freedesktop.PolicyKit1", G_BUS_NAME_WATCHER_FLAGS_AUTO_START,
				       polkit_appeared, polkit_vanished, NULL, NULL);
	g_unix_signal_add(SIGTERM, on_signal, loop);
	g_unix_signal_add(SIGINT, on_signal, loop);
	g_main_loop_run(loop);
	g_bus_unwatch_name(watch);
	if (reg.handle)
		polkit_agent_listener_unregister(reg.handle);
	g_object_unref(reg.listener);
	g_object_unref(subject);
	clear_text();
	sui_app_destroy(G.app);
	sd_finish();
	return 0;
}
