// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <dirent.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "auth.h"

static struct auth *A; /* one auth screen per process */

/* ------------------------------------------------------------------ style */

static int sc(const struct sd_canvas *c, double v) { return (int)(v * c->scale + 0.5); }
static uint32_t col(enum strata_color_role r) { return A->theme.color[r]; }

static struct fcft_font *font(const struct sd_canvas *c, bool mono, int px)
{
	double ts = A->cfg.text_scale > 0 ? A->cfg.text_scale : 1.0;
	return sd_font(mono ? A->theme.font_mono : A->theme.font_sans, (int)(px * ts * c->scale + 0.5));
}

struct geom {
	bool compact;
	int clock_px, clock_y, date_y;
	int fx, fy, fw, fh;
	int msg_y, info_y;
	int users_y, user_rh, users_shown, first_user;
	int power_y, power_x, power_w;
};

static void layout(int W, int H, struct geom *g)
{
	g->compact = H < 700;
	g->clock_px = g->compact ? 56 : 80;
	g->fw = W - 64 < 460 ? W - 64 : 460;
	g->fh = 48;
	g->fx = (W - g->fw) / 2;
	g->fy = (int)(H * (g->compact ? 0.44 : 0.48));
	g->clock_y = g->fy - (g->compact ? 150 : 210);
	g->date_y = g->clock_y + g->clock_px + 10;
	g->msg_y = g->fy + g->fh + 12;
	g->info_y = g->msg_y + 24;
	g->power_y = H - 48;
	g->power_w = 100;
	g->power_x = W - 20 - 3 * g->power_w;
	g->users_y = g->info_y + 34;
	g->user_rh = 30;
	g->users_shown = 0;
	g->first_user = 0;
	if (A->show_users && A->nusers > 1) {
		int fit = (g->power_y - 16 - g->users_y) / g->user_rh;
		g->users_shown = A->nusers < fit ? A->nusers : fit;
		if (g->users_shown > 5)
			g->users_shown = 5;
		if (g->users_shown > 0 && A->sel >= g->users_shown)
			g->first_user = A->sel - g->users_shown + 1;
	}
}

static const struct {
	const char *label, *method;
	enum sd_icon icon;
} power[3] = {
	{ "sleep", "Suspend", SD_ICON_SLEEP },
	{ "restart", "Reboot", SD_ICON_RESTART },
	{ "shut down", "PowerOff", SD_ICON_POWER },
};

/* ------------------------------------------------------------------- draw */

static void draw_centered(struct sd_canvas *c, struct fcft_font *f, int W, int y, int h, uint32_t color, const char *t)
{
	int w = sd_text_width(f, t);
	sd_text(c, f, (sc(c, W) - w) / 2, sd_baseline(f, sc(c, y), sc(c, h)), color, t, sc(c, W) - sc(c, 16));
}

static void draw(struct sui_surface *s, struct sd_canvas *c)
{
	int W = s->width, H = s->height;
	struct geom g;
	layout(W, H, &g);
	sd_fill(c, col(STRATA_COLOR_VOID), 0, 0, c->width, c->height);

	/* time and date */
	GDateTime *now = g_date_time_new_now_local();
	char *hm = g_date_time_format(now, strata_clock_12h(&A->cfg) ? "%-I:%M %p" : "%H:%M");
	char *date = g_date_time_format(now, "%A · %-d %B");
	char *up = g_utf8_strup(date, -1);
	g_strstrip(up);
	draw_centered(c, font(c, true, g.clock_px), W, g.clock_y, g.clock_px, col(STRATA_COLOR_TEXT), hm);
	draw_centered(c, font(c, true, A->theme.label_size + 2), W, g.date_y, 24, col(STRATA_COLOR_MUTED), up);
	g_free(hm);
	g_free(date);
	g_free(up);
	g_date_time_unref(now);

	/* the field: the lens input, reused (familiar on purpose) */
	int fx = sc(c, g.fx), fy = sc(c, g.fy), fw = sc(c, g.fw), fh = sc(c, g.fh), cut = sc(c, 10);
	uint32_t edge = A->failed ? col(STRATA_COLOR_CRIT) : A->focus == 0 ? col(STRATA_COLOR_ACCENT) : col(STRATA_COLOR_LINE);
	sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), fx, fy, fw, fh, cut);
	sd_chamfer_outline(c, edge, fx, fy, fw, fh, cut, c->scale * (A->failed ? 2 : 1));
	double is = 16 * c->scale;
	sd_icon(c, SD_ICON_LOCK, fx + sc(c, 16), fy + (fh - is) / 2, is, 1.5 * c->scale,
		A->failed ? col(STRATA_COLOR_CRIT) : col(STRATA_COLOR_ACCENT), 0);
	struct fcft_font *fi = font(c, false, A->theme.lens_size);
	int tx = fx + sc(c, 46), tmax = fw - sc(c, 46) - sc(c, 90), base = sd_baseline(fi, fy, fh);
	int cx = tx;
	if (A->len == 0) {
		sd_text(c, fi, tx + sc(c, 8), base, col(STRATA_COLOR_FAINT), A->prompt, tmax); /* clear of the cursor */
	} else if (A->secret) {
		/* one dot per character, never the length in bytes */
		glong n = g_utf8_strlen(A->text, (gssize)A->len);
		double r = 3.5 * c->scale, step = 13 * c->scale;
		int maxdots = (int)(tmax / step);
		for (glong i = 0; i < n && i < maxdots; i++)
			sd_disc(c, tx + r + i * step, fy + fh / 2.0, r, col(STRATA_COLOR_TEXT));
		cx = tx + (int)((n < maxdots ? n : maxdots) * step);
	} else {
		cx = tx + sd_text(c, fi, tx, base, col(STRATA_COLOR_TEXT), A->text, tmax);
	}
	if (A->focus == 0 && !A->busy)
		sd_fill(c, col(STRATA_COLOR_ACCENT), cx + sc(c, 2), fy + sc(c, 13), sc(c, 2), fh - sc(c, 26));
	struct fcft_font *lab = font(c, true, A->theme.label_size);
	sd_text_right(c, lab, fx + fw - sc(c, 16), sd_baseline(lab, fy, fh), col(STRATA_COLOR_FAINT),
		      A->busy ? "checking…" : "⏎", sc(c, 90));

	/* message (wrong password, PAM info) and status line */
	struct fcft_font *ui = font(c, false, A->theme.font_size);
	if (A->message[0])
		draw_centered(c, ui, W, g.msg_y, 22, A->failed ? col(STRATA_COLOR_CRIT) : col(STRATA_COLOR_MUTED), A->message);
	bool caps = sui_app_caps_lock(A->app);
	const char *layout_name = sui_app_layout_name(A->app);
	char info[256];
	int il = snprintf(info, sizeof info, "%s  ·  caps lock %s", A->real[0] ? A->real : A->user, caps ? "ON" : "off");
	if (layout_name && *layout_name && il > 0 && (size_t)il < sizeof info)
		snprintf(info + il, sizeof info - (size_t)il, "  ·  layout: %s", layout_name);
	draw_centered(c, lab, W, g.info_y, 22, caps ? col(STRATA_COLOR_WARN) : col(STRATA_COLOR_MUTED), info);

	/* greeter: users as lens rows */
	for (int i = 0; i < g.users_shown; i++) {
		int idx = g.first_user + i, y = sc(c, g.users_y + i * g.user_rh), rh = sc(c, g.user_rh);
		if (idx == A->sel) {
			sd_fill(c, col(STRATA_COLOR_RIDGE), fx, y, fw, rh);
			sd_fill(c, col(STRATA_COLOR_ACCENT), fx, y, sc(c, 3), rh);
		}
		const char *shown = A->users[idx].real[0] ? A->users[idx].real : A->users[idx].name;
		sd_text(c, ui, fx + sc(c, 16), sd_baseline(ui, y, rh), idx == A->sel ? col(STRATA_COLOR_TEXT) : col(STRATA_COLOR_MUTED),
			shown, fw - sc(c, 140));
		sd_text_right(c, lab, fx + fw - sc(c, 12), sd_baseline(lab, y, rh), col(STRATA_COLOR_FAINT), A->users[idx].name,
			      sc(c, 120));
	}
	if (g.users_shown > 0 && A->nusers > 1)
		draw_centered(c, lab, W, g.users_y + g.users_shown * g.user_rh + 4, 20, col(STRATA_COLOR_FAINT),
			      "↑↓ user   tab power");

	/* bottom: machine status left, power right */
	sd_fill(c, col(STRATA_COLOR_LINE), 0, sc(c, g.power_y - 10), c->width, c->scale > 0 ? c->scale : 1);
	int x = sc(c, 20), py = sc(c, g.power_y), ph = sc(c, 36);
	if (A->net[0]) {
		sd_icon(c, SD_ICON_NETWORK, x, py + (ph - is) / 2, is, 1.5 * c->scale, col(STRATA_COLOR_MUTED), 4);
		x += (int)is + sc(c, 8);
		x += sd_text(c, ui, x, sd_baseline(ui, py, ph), col(STRATA_COLOR_MUTED), A->net, sc(c, 220)) + sc(c, 18);
	}
	if (A->battery >= 0) {
		char b[32];
		snprintf(b, sizeof b, "BAT %d %%", A->battery);
		sd_text(c, lab, x, sd_baseline(lab, py, ph), A->battery <= 10 ? col(STRATA_COLOR_CRIT) : col(STRATA_COLOR_MUTED), b,
			sc(c, 120));
	}
	for (int i = 0; i < 3; i++) {
		int bx = sc(c, g.power_x + i * g.power_w), bw = sc(c, g.power_w);
		bool f = A->focus == i + 1;
		if (f) {
			sd_fill(c, col(STRATA_COLOR_RIDGE), bx, py, bw, ph);
			sd_rect_outline(c, bx + 0.5, py + 0.5, bw - 1, ph - 1, c->scale, col(STRATA_COLOR_ACCENT));
		}
		double ps = 13 * c->scale;
		int lw = sd_text_width(ui, power[i].label), total = (int)ps + sc(c, 7) + lw;
		int lx = bx + (bw - total) / 2;
		uint32_t pc = f ? col(STRATA_COLOR_TEXT) : col(STRATA_COLOR_MUTED);
		sd_icon(c, power[i].icon, lx, py + (ph - ps) / 2, ps, 1.4 * c->scale, pc, 0);
		sd_text(c, ui, lx + (int)ps + sc(c, 7), sd_baseline(ui, py, ph), pc, power[i].label, bw);
	}
}

/* ------------------------------------------------------------------ input */

static void power_done(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GError *err = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (v) {
		g_variant_unref(v);
		return;
	}
	auth_message(A, "Not allowed here: ask an administrator", false);
	g_error_free(err);
}

static void power_action(int i)
{
	if (!A->system_bus) {
		auth_message(A, "Power actions need logind", false);
		return;
	}
	/* Not interactive: there is no one to answer a polkit prompt here.
	 * Sleeping from the lock screen wakes up still locked. */
	g_dbus_connection_call(A->system_bus, "org.freedesktop.login1", "/org/freedesktop/login1",
			       "org.freedesktop.login1.Manager", power[i].method, g_variant_new("(b)", FALSE), NULL,
			       G_DBUS_CALL_FLAGS_NONE, 10000, NULL, power_done, NULL);
}

static void select_user(int i)
{
	if (i < 0 || i >= A->nusers || i == A->sel)
		return;
	A->sel = i;
	g_strlcpy(A->user, A->users[i].name, sizeof A->user);
	g_strlcpy(A->real, A->users[i].real, sizeof A->real);
	auth_clear(A);
	A->message[0] = '\0';
	A->failed = false;
	if (A->user_changed)
		A->user_changed(A);
	auth_redraw(A);
}

static void key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s;
	switch (sym) {
	case XKB_KEY_Tab:
	case XKB_KEY_ISO_Left_Tab:
		A->focus = (A->focus + ((mods & SUI_SHIFT) || sym == XKB_KEY_ISO_Left_Tab ? 3 : 1)) % 4;
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		if (A->focus > 0)
			power_action(A->focus - 1);
		else if (!A->busy && A->submit)
			A->submit(A);
		break;
	case XKB_KEY_Escape:
		if (!A->busy) {
			auth_clear(A);
			A->message[0] = '\0';
			A->failed = false;
		}
		A->focus = 0;
		break;
	case XKB_KEY_BackSpace:
		if (A->busy || A->focus)
			return;
		if (mods & SUI_CTRL)
			auth_clear(A);
		else if (A->len > 0) {
			char *prev = g_utf8_find_prev_char(A->text, A->text + A->len);
			size_t at = prev ? (size_t)(prev - A->text) : 0;
			explicit_bzero(A->text + at, A->len - at);
			A->len = at;
		}
		A->failed = false;
		break;
	case XKB_KEY_Up:
		select_user(A->sel - 1);
		return;
	case XKB_KEY_Down:
		select_user(A->sel + 1);
		return;
	case XKB_KEY_Left:
		if (A->focus > 1) A->focus--;
		break;
	case XKB_KEY_Right:
		if (A->focus > 0 && A->focus < 3) A->focus++;
		break;
	default:
		if ((mods & SUI_CTRL) && (sym == XKB_KEY_u || sym == XKB_KEY_U)) {
			auth_clear(A);
			break;
		}
		if (A->busy || (mods & (SUI_CTRL | SUI_ALT | SUI_SUPER)) || !utf8[0] || (unsigned char)utf8[0] < 0x20 ||
		    utf8[0] == 0x7f)
			return;
		size_t n = strlen(utf8);
		if (A->len + n >= sizeof A->text)
			return;
		memcpy(A->text + A->len, utf8, n);
		A->len += n;
		A->text[A->len] = '\0';
		A->focus = 0;
		A->failed = false;
		break;
	}
	auth_redraw(A);
}

static void pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t button, double scroll)
{
	(void)button;
	struct geom g;
	layout(s->width, s->height, &g);
	if (ev == SUI_PTR_SCROLL && g.users_shown > 0) {
		select_user(A->sel + (scroll > 0 ? 1 : -1));
		return;
	}
	if (ev != SUI_PTR_PRESS)
		return;
	if (y >= g.power_y && y < g.power_y + 36 && x >= g.power_x && x < g.power_x + 3 * g.power_w) {
		int i = (int)(x - g.power_x) / g.power_w;
		A->focus = i + 1;
		auth_redraw(A);
		power_action(i);
		return;
	}
	if (g.users_shown > 0 && y >= g.users_y && y < g.users_y + g.users_shown * g.user_rh && x >= g.fx && x < g.fx + g.fw) {
		select_user(g.first_user + (int)(y - g.users_y) / g.user_rh);
		return;
	}
	A->focus = 0;
	auth_redraw(A);
}

static void closed(struct sui_surface *s)
{
	sui_surface_destroy(s);
}

const struct sui_surface_impl auth_surface_impl = { .draw = draw, .key = key, .pointer = pointer, .closed = closed };

/* ----------------------------------------------------------------- status */

static void read_battery(void)
{
	A->battery = -1;
	DIR *d = opendir("/sys/class/power_supply");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char p[512], buf[32] = "";
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
		FILE *f = fopen(p, "re");
		if (!f)
			continue;
		bool bat = fgets(buf, sizeof buf, f) && !strncmp(buf, "Battery", 7);
		fclose(f);
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
		if (bat && (f = fopen(p, "re"))) {
			if (fgets(buf, sizeof buf, f))
				A->battery = atoi(buf);
			fclose(f);
			break;
		}
	}
	if (d)
		closedir(d);
}

static void read_network(void)
{
	A->net[0] = '\0';
	if (!A->system_bus)
		return;
	GVariant *v = g_dbus_connection_call_sync(A->system_bus, "net.connman", "/", "net.connman.Manager", "GetServices",
						  NULL, G_VARIANT_TYPE("(a(oa{sv}))"), G_DBUS_CALL_FLAGS_NONE, 500, NULL, NULL);
	if (!v)
		return;
	GVariantIter *it;
	const char *path;
	GVariant *props;
	g_variant_get(v, "(a(oa{sv}))", &it);
	while (g_variant_iter_next(it, "(&o@a{sv})", &path, &props)) {
		const char *state = "", *name = "";
		g_variant_lookup(props, "State", "&s", &state);
		g_variant_lookup(props, "Name", "&s", &name);
		if (!A->net[0] && (!strcmp(state, "ready") || !strcmp(state, "online")))
			g_strlcpy(A->net, name[0] ? name : "wired", sizeof A->net);
		g_variant_unref(props);
	}
	g_variant_iter_free(it);
	g_variant_unref(v);
}

static gboolean minute(gpointer data)
{
	(void)data;
	read_battery();
	read_network();
	auth_redraw(A);
	GDateTime *now = g_date_time_new_now_local();
	guint ms = (guint)((60 - g_date_time_get_second(now)) * 1000 + 50);
	g_date_time_unref(now);
	g_timeout_add(ms, minute, NULL);
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ public */

bool auth_init(struct auth *a, GMainLoop *loop)
{
	A = a;
	/* Keep the typed password out of swap. */
	mlock(a, sizeof *a);
	a->loop = loop;
	a->battery = -1;
	strata_config_load(&a->cfg);
	char err[256];
	if (strata_theme_load(&a->theme, a->cfg.theme, a->cfg.accent, err, sizeof err) < 0 &&
	    strata_theme_load(&a->theme, "basalt", NULL, err, sizeof err) < 0) {
		fprintf(stderr, "strata: %s\n", err);
		return false;
	}
	sd_init();
	a->app = sui_app_new(loop);
	if (!a->app) {
		fprintf(stderr, "strata: cannot connect to the Wayland compositor\n");
		return false;
	}
	a->system_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
	if (!a->prompt[0])
		g_strlcpy(a->prompt, "password", sizeof a->prompt);
	a->secret = true;
	read_battery();
	read_network();
	minute(NULL);
	return true;
}

void auth_finish(struct auth *a)
{
	auth_clear(a);
	if (a->app)
		sui_app_destroy(a->app);
	if (a->system_bus)
		g_object_unref(a->system_bus);
	strata_theme_finish(&a->theme);
	strata_config_finish(&a->cfg);
	sd_finish();
}

void auth_redraw(struct auth *a)
{
	if (a->app)
		sui_app_redraw_all(a->app);
}

void auth_clear(struct auth *a)
{
	explicit_bzero(a->text, sizeof a->text);
	a->len = 0;
}

void auth_message(struct auth *a, const char *message, bool failed)
{
	g_strlcpy(a->message, message ? message : "", sizeof a->message);
	a->failed = failed;
	auth_redraw(a);
}
