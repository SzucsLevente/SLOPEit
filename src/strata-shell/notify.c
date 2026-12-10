// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Notifications (org.freedesktop.Notifications 1.2) and toasts (DESIGN.md
 * §3.8): toasts slide out of the Spine's notification readout, stack upward
 * (at most three), stay 5 s (critical: until dismissed) and fold back into the
 * counter. The history lives in the System stratum.
 */
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#include "shell.h"

#define TOAST_W 360
#define MAX_TOASTS 3
#define MAX_HISTORY 50

static const char introspection[] =
	"<node><interface name='org.freedesktop.Notifications'>"
	"<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
	"<method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/>"
	"<arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/>"
	"<arg type='as' direction='in'/><arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
	"<arg type='u' direction='out'/></method>"
	"<method name='CloseNotification'><arg type='u' direction='in'/></method>"
	"<method name='GetServerInformation'><arg type='s' direction='out'/><arg type='s' direction='out'/>"
	"<arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
	"<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
	"<signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
	"</interface></node>";

static GDBusNodeInfo *node;

static struct note *find(uint32_t id)
{
	for (GList *l = shell->notes; l; l = l->next)
		if (((struct note *)l->data)->id == id)
			return l->data;
	return NULL;
}

static void emit(const char *signal, GVariant *params)
{
	if (shell->session_bus)
		g_dbus_connection_emit_signal(shell->session_bus, NULL, "/org/freedesktop/Notifications",
					      "org.freedesktop.Notifications", signal, params, NULL);
}

/* Remove HTML-ish markup and entities from bodies (we render plain text). */
static void plain(const char *in, char *out, size_t n)
{
	size_t o = 0;
	for (const char *p = in; *p && o + 1 < n; p++) {
		if (*p == '<') {
			const char *e = strchr(p, '>');
			if (e) { p = e; continue; }
		}
		if (*p == '&') {
			static const struct { const char *ent; char c; } ents[] = {
				{ "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
			bool done = false;
			for (size_t i = 0; i < sizeof ents / sizeof ents[0]; i++)
				if (!strncmp(p, ents[i].ent, strlen(ents[i].ent))) {
					out[o++] = ents[i].c;
					p += strlen(ents[i].ent) - 1;
					done = true;
					break;
				}
			if (done)
				continue;
		}
		out[o++] = *p;
	}
	out[o] = '\0';
}

/* ----------------------------------------------------------------- toasts */

static int toast_height(const struct note *n)
{
	char lines[3][256];
	int nl = n->body[0] ? 2 : 0;
	(void)lines;
	return 12 + 20 + 22 + nl * 18 + (n->nactions ? 34 : 0) + 8;
}

static void toast_draw(struct sui_surface *s, struct sd_canvas *c)
{
	struct note *n = s->data;
	int W = c->width, H = c->height, cut = scaled(c, shell->theme.chamfer), pad = scaled(c, 12);
	sd_clear(c);
	sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), 0, 0, W, H, cut);
	uint32_t edge = n->urgency == 2 ? col(STRATA_COLOR_CRIT) : col(STRATA_COLOR_LINE);
	sd_chamfer_outline(c, edge, 0, 0, W, H, cut, c->scale);
	struct fcft_font *mono = font_label(c), *ui = font_ui(c);
	int y = scaled(c, 8);
	char app[80];
	g_strlcpy(app, n->app[0] ? n->app : "NOTIFICATION", sizeof app);
	for (char *p = app; *p; p++)
		*p = (char)g_ascii_toupper(*p);
	int ax = pad, isz = scaled(c, 14);
	if (n->icon[0] && icons_draw(c, n->icon, pad, y + (scaled(c, 20) - isz) / 2, isz))
		ax += isz + scaled(c, 6);
	sd_text(c, mono, ax, sd_baseline(mono, y, scaled(c, 20)), n->urgency == 2 ? col(STRATA_COLOR_CRIT)
		: col(STRATA_COLOR_MUTED), app, W / 2);
	double is = 9 * c->scale;
	sd_icon(c, SD_ICON_CLOSE, W - pad - is, y + (scaled(c, 20) - is) / 2, is, 1.4 * c->scale, col(STRATA_COLOR_FAINT), 0);
	sd_text_right(c, mono, W - pad - (int)is - scaled(c, 10), sd_baseline(mono, y, scaled(c, 20)),
		      col(STRATA_COLOR_FAINT), "now", W / 4);
	y += scaled(c, 20);
	sd_text(c, ui, pad, sd_baseline(ui, y, scaled(c, 22)), col(STRATA_COLOR_TEXT), n->summary, W - 2 * pad);
	y += scaled(c, 22);
	if (n->body[0]) {
		char lines[2][256];
		int nl = wrap_text(ui, n->body, W - 2 * pad, lines, 2);
		for (int i = 0; i < nl; i++)
			sd_text(c, ui, pad, sd_baseline(ui, y + i * scaled(c, 18), scaled(c, 18)), col(STRATA_COLOR_MUTED),
				lines[i], W - 2 * pad);
		y += 2 * scaled(c, 18);
	}
	if (n->nactions) {
		y += scaled(c, 6);
		int x = pad;
		for (int i = 0; i < n->nactions; i++) {
			if (!strcmp(n->actions[i][0], "default"))
				continue;
			char t[80];
			snprintf(t, sizeof t, "[ %s ]", n->actions[i][1]);
			x += sd_text(c, mono, x, sd_baseline(mono, y, scaled(c, 24)), col(STRATA_COLOR_ACCENT), t, W - x - pad)
			     + scaled(c, 12);
		}
	}
}

static void restack(void)
{
	/* Toasts stack upward from the Spine's notification readout. */
	int mb = 60, i = 0;
	for (GList *l = shell->notes; l; l = l->next) {
		struct note *n = l->data;
		if (!n->toast)
			continue;
		if (i >= MAX_TOASTS) {
			sui_surface_destroy(n->toast);
			n->toast = NULL;
			continue;
		}
		sui_layer_set(n->toast, 2 | 4, TOAST_W, toast_height(n), 0, 0, 0, mb, 8, 0);
		sui_surface_commit_initial(n->toast);
		mb += toast_height(n) + 8;
		i++;
	}
}

static void toast_pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t b, double sc)
{
	(void)sc;
	if (ev != SUI_PTR_PRESS || b != BTN_LEFT)
		return;
	struct note *n = s->data;
	if (y < 28 && x > TOAST_W - 40) {
		notify_dismiss(n->id, 2);
		return;
	}
	if (n->nactions && y > s->height - 40) {
		/* Which button: measure like the drawing does (logical px, scale 1). */
		struct fcft_font *mono = sd_font(shell->theme.font_mono, (int)(shell->theme.label_size * shell->cfg.text_scale));
		int bx = 12;
		for (int i = 0; i < n->nactions; i++) {
			if (!strcmp(n->actions[i][0], "default"))
				continue;
			char t[80];
			snprintf(t, sizeof t, "[ %s ]", n->actions[i][1]);
			int w = sd_text_width(mono, t);
			if (x >= bx && x < bx + w) {
				notify_invoke(n->id, n->actions[i][0]);
				return;
			}
			bx += w + 12;
		}
	}
	notify_invoke(n->id, "default");
}

static void toast_closed(struct sui_surface *s)
{
	struct note *n = s->data;
	n->toast = NULL;
	sui_surface_destroy(s);
}

static const struct sui_surface_impl toast_impl = { .draw = toast_draw, .pointer = toast_pointer, .closed = toast_closed };

static gboolean toast_expire(gpointer data)
{
	struct note *n = find(GPOINTER_TO_UINT(data));
	if (!n)
		return G_SOURCE_REMOVE;
	n->timer = 0;
	if (n->toast) {
		sui_surface_destroy(n->toast);
		n->toast = NULL;
		restack();
	}
	if (n->transient) {
		notify_dismiss(n->id, 1);
	}
	return G_SOURCE_REMOVE;
}

static void show_toast(struct note *n, int timeout_ms)
{
	if (shell->dnd && n->urgency < 2)
		return;
	if (!n->toast) {
		n->toast = sui_layer_new(shell->app, shell->primary, 3, "strata-toast", &toast_impl, n);
		if (!n->toast)
			return;
	} else
		sui_surface_redraw(n->toast);
	restack();
	if (n->timer)
		g_source_remove(n->timer);
	n->timer = 0;
	if (n->urgency < 2 && timeout_ms != 0)
		n->timer = g_timeout_add((guint)(timeout_ms < 0 ? (n->urgency == 0 ? 4000 : 5000) : timeout_ms),
					 toast_expire, GUINT_TO_POINTER(n->id));
}

/* ---------------------------------------------------------------- public */

static void free_note(struct note *n)
{
	if (n->timer)
		g_source_remove(n->timer);
	if (n->toast)
		sui_surface_destroy(n->toast);
	g_free(n);
}

static void changed(void)
{
	shell->unread = (int)g_list_length(shell->notes);
	spine_update();
	system_update();
}

void notify_dismiss(uint32_t id, int reason)
{
	struct note *n = find(id);
	if (!n)
		return;
	shell->notes = g_list_remove(shell->notes, n);
	free_note(n);
	emit("NotificationClosed", g_variant_new("(uu)", id, (uint32_t)reason));
	restack();
	changed();
}

void notify_clear_all(void)
{
	while (shell->notes)
		notify_dismiss(((struct note *)shell->notes->data)->id, 2);
}

void notify_invoke(uint32_t id, const char *action)
{
	struct note *n = find(id);
	if (!n)
		return;
	bool has = false;
	for (int i = 0; i < n->nactions; i++)
		if (!strcmp(n->actions[i][0], action))
			has = true;
	if (has && n->local_cb) {
		void (*cb)(const char *, const char *) = n->local_cb;
		char arg[64], act[64];
		g_strlcpy(arg, n->local_arg, sizeof arg);
		g_strlcpy(act, action, sizeof act);
		notify_dismiss(id, 2);
		cb(act, arg);
		return;
	}
	if (has)
		emit("ActionInvoked", g_variant_new("(us)", id, action));
	notify_dismiss(id, 2);
}

void notify_set_dnd(bool on)
{
	shell->dnd = on;
	if (on)
		for (GList *l = shell->notes; l; l = l->next) {
			struct note *n = l->data;
			if (n->toast && n->urgency < 2) {
				sui_surface_destroy(n->toast);
				n->toast = NULL;
			}
		}
	restack();
	changed();
}

static uint32_t add(const char *app, uint32_t replaces, const char *icon, const char *summary, const char *body,
		    const char *const *actions, int urgency, bool transient, int timeout)
{
	struct note *n = replaces ? find(replaces) : NULL;
	if (!n) {
		n = g_new0(struct note, 1);
		n->id = ++shell->next_note_id;
		shell->notes = g_list_prepend(shell->notes, n);
		while (g_list_length(shell->notes) > MAX_HISTORY) {
			GList *last = g_list_last(shell->notes);
			free_note(last->data);
			shell->notes = g_list_delete_link(shell->notes, last);
		}
	}
	g_strlcpy(n->app, app, sizeof n->app);
	g_strlcpy(n->icon, icon ? icon : "", sizeof n->icon);
	plain(summary, n->summary, sizeof n->summary);
	plain(body, n->body, sizeof n->body);
	n->nactions = 0;
	n->local_cb = NULL;
	n->local_arg[0] = '\0';
	for (int i = 0; actions && actions[i] && actions[i + 1] && n->nactions < 8; i += 2) {
		snprintf(n->actions[n->nactions][0], 64, "%s", actions[i]);
		snprintf(n->actions[n->nactions][1], 64, "%s", actions[i + 1]);
		n->nactions++;
	}
	n->urgency = urgency;
	n->transient = transient;
	n->time = g_get_monotonic_time();
	n->wall = g_get_real_time() / G_USEC_PER_SEC;
	show_toast(n, timeout);
	changed();
	return n->id;
}

void notify_local(const char *app, const char *summary, const char *body, int urgency)
{
	add(app, 0, NULL, summary, body, NULL, urgency, false, -1);
}

void notify_local_full(const char *app, const char *icon, const char *summary, const char *body,
		       const char *const *actions, void (*cb)(const char *action, const char *arg), const char *arg)
{
	/* Toasts are created inside add(); set the callback on the note it returns. */
	uint32_t id = add(app, 0, icons_has(icon) ? icon : NULL, summary, body, actions, 1, false, 10000);
	struct note *n = find(id);
	if (n) {
		n->local_cb = cb;
		g_strlcpy(n->local_arg, arg ? arg : "", sizeof n->local_arg);
	}
}

static void method(GDBusConnection *conn, const char *sender, const char *path, const char *iface,
		   const char *name, GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
	(void)conn; (void)sender; (void)path; (void)iface; (void)data;
	if (!strcmp(name, "GetCapabilities")) {
		const char *caps[] = { "body", "actions", "persistence", NULL };
		g_dbus_method_invocation_return_value(inv, g_variant_new("(^as)", caps));
	} else if (!strcmp(name, "GetServerInformation")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(ssss)", "strata-shell", "STRATA", STRATA_VERSION, "1.2"));
	} else if (!strcmp(name, "CloseNotification")) {
		uint32_t id;
		g_variant_get(params, "(u)", &id);
		if (find(id))
			notify_dismiss(id, 3);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(name, "Notify")) {
		const char *app, *icon, *summary, *body;
		uint32_t replaces;
		int32_t timeout;
		const char **actions;
		GVariant *hints;
		g_variant_get(params, "(&su&s&s&s^a&s@a{sv}i)", &app, &replaces, &icon, &summary, &body, &actions, &hints, &timeout);
		guchar urgency = 1;
		gboolean transient = FALSE;
		g_variant_lookup(hints, "urgency", "y", &urgency);
		g_variant_lookup(hints, "transient", "b", &transient);
		/* Icon: app_icon when it is a name in the icon cache, else the icon of
		 * the sender's desktop entry. Inline image data is not shown. */
		const char *entry = NULL, *ic = NULL;
		g_variant_lookup(hints, "desktop-entry", "&s", &entry);
		if (icon[0] && icons_has(icon))
			ic = icon;
		else if (!(ic = icons_for_app(entry)))
			ic = icons_for_app(app);
		uint32_t id = add(app, replaces, ic, summary, body, actions, urgency > 2 ? 2 : urgency, transient, timeout);
		g_free(actions);
		g_variant_unref(hints);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", id));
	}
}

static const GDBusInterfaceVTable vtable = { method, NULL, NULL, { 0 } };

static void name_lost(GDBusConnection *c, const char *name, gpointer d)
{
	(void)c; (void)d;
	g_printerr("strata-shell: another program owns %s; notifications will not show\n", name);
}

void notify_init(void)
{
	if (!shell->session_bus)
		return;
	node = g_dbus_node_info_new_for_xml(introspection, NULL);
	g_dbus_connection_register_object(shell->session_bus, "/org/freedesktop/Notifications", node->interfaces[0],
					  &vtable, NULL, NULL, NULL);
	shell->notify_owner = g_bus_own_name_on_connection(shell->session_bus, "org.freedesktop.Notifications",
		G_BUS_NAME_OWNER_FLAGS_REPLACE | G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT, NULL, name_lost, NULL, NULL);
}
