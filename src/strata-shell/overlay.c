// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Teaching and idle: the shortcut map (Super+/), the first-run card
 * (DESIGN.md §12) and locking after inactivity or before sleep.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "ext-idle-notify-v1-client-protocol.h"
#include "shell.h"

/* ------------------------------------------------------------ help map */

struct key_row {
	const char *keys, *what;
};

struct key_group {
	const char *title;
	struct key_row rows[10];
};

/* Mirrors data/defaults/keys.conf; user overrides change keys, not this map's
 * purpose, which is teaching the defaults. */
static const struct key_group groups[] = {
	{ "LENS", {
		{ "Super", "open the lens" },
		{ "Super+V", "clipboard history" },
		{ "Alt+F2", "run a command" },
		{ "= > / @ #", "prefixes: math, run, files…" },
		{ "Tab", "next scope" },
		{ "→", "more actions for a row" },
	} },
	{ "STRATA", {
		{ "Super+C", "context panel" },
		{ "Super+S", "system panel" },
		{ "Super+N", "notifications" },
		{ "Super+D", "do not disturb" },
		{ "Super+/", "this map" },
	} },
	{ "WINDOWS", {
		{ "Alt+Tab", "switch window" },
		{ "Super+W", "close" },
		{ "Super+↑", "fill the level" },
		{ "Super+← →", "pair left / right" },
		{ "Super+X", "swap the pair" },
		{ "Super+↓", "float" },
		{ "Super+F", "fullscreen" },
	} },
	{ "LEVELS", {
		{ "Super+PgUp/PgDn", "level up / down" },
		{ "Super+1…9", "go to level" },
		{ "Super+Shift+1…9", "send window there" },
		{ "Super+Shift+PgUp", "carry window up" },
	} },
	{ "SESSION", {
		{ "Super+Enter", "terminal" },
		{ "Super+E", "files" },
		{ "Super+B", "browser" },
		{ "Super+L", "lock" },
		{ "Print", "screenshot" },
		{ "Super+P", "displays" },
		{ "Super+Shift+Esc", "tasks" },
		{ "Ctrl+Alt+Del", "session menu" },
	} },
	{ "ACCESS", {
		{ "Super+Alt+S", "screen reader" },
		{ "Super+Alt+C", "high contrast" },
		{ "Super+Alt+M", "reduce motion" },
		{ "Super+Alt+= / −", "text size" },
		{ "Super+= / − / 0", "zoom" },
		{ "Super+Alt+L", "visual mode" },
	} },
};

static int group_rows(const struct key_group *g)
{
	int n = 0;
	while (n < 10 && g->rows[n].keys)
		n++;
	return n;
}

/* Callouts point at the Spine areas themselves: the map teaches where things
 * are, not only which keys reach them. */
static void callout(struct sd_canvas *c, const char *area, int x, const char *label, const char *keys)
{
	int y0, y1;
	if (!spine_anchor(area, &y0, &y1))
		return;
	struct fcft_font *mono = font_label(c), *ui = font_ui(c);
	int cy = (y0 + y1) / 2, h = 22;
	uint32_t acc = col(STRATA_COLOR_ACCENT);
	sd_line(c, scaled(c, x - 10), scaled(c, cy), scaled(c, x - 2), scaled(c, cy), 1.5 * c->scale, acc);
	int b = sd_baseline(mono, scaled(c, cy - h / 2.0), scaled(c, h));
	int w = sd_text(c, mono, scaled(c, x), b, acc, label, scaled(c, 120));
	sd_text(c, ui, scaled(c, x) + w + scaled(c, 8), b, col(STRATA_COLOR_MUTED), keys, scaled(c, 160));
}

static void help_draw(struct sui_surface *s, struct sd_canvas *c)
{
	int W = s->width, H = s->height;
	sd_fill(c, col_alpha(STRATA_COLOR_VOID, 0.94), 0, 0, c->width, c->height);
	int spine = shell->compact ? shell->theme.spine_compact : shell->theme.spine;
	if (shell->cfg.text_scale > 1.0)
		spine = (int)(spine * shell->cfg.text_scale + 0.5);

	/* Leave the Spine visible: the callouts point at it. */
	sd_fill(c, 0, 0, 0, scaled(c, spine), c->height);

	int cx = spine + 14;
	bool callouts = W >= 900;
	if (callouts) {
		callout(c, "lens", cx, "LENS", "Super");
		callout(c, "context", cx, "WINDOWS", "Super+C · Alt+Tab");
		callout(c, "levels", cx, "LEVELS", "Super+PgUp/PgDn");
		callout(c, "notes", cx, "NOTICES", "Super+N");
		callout(c, "status", cx, "SYSTEM", "Super+S");
		callout(c, "clock", cx, "CALENDAR · POWER", "click");
	}

	int left = callouts ? spine + 230 : spine + 16, right = W - 16, top = 18;
	struct fcft_font *mono = font_label(c), *ui = font_ui(c);
	draw_section(c, scaled(c, left), scaled(c, top), scaled(c, right - left), "STRATA · SHORTCUTS",
		     "Esc closes");
	top += 34;

	int gap = 14, avail = right - left;
	int cols = avail / 330 > 0 ? avail / 330 : 1;
	if (cols > 6)
		cols = 6;
	int cw = (avail - (cols - 1) * gap) / cols;
	int rh = shell->compact ? 19 : 22;
	int colh[6] = { 0 };
	for (size_t gi = 0; gi < sizeof groups / sizeof groups[0]; gi++) {
		const struct key_group *g = &groups[gi];
		int k = 0; /* shortest column: cards pack without a grid */
		for (int i = 1; i < cols; i++)
			if (colh[i] < colh[k])
				k = i;
		int n = group_rows(g);
		int x = left + k * (cw + gap), y = top + colh[k];
		int h = 28 + n * rh + 8;
		if (y + h > H - 8)
			continue; /* very small screens: drop what does not fit */
		sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), scaled(c, x), scaled(c, y), scaled(c, cw), scaled(c, h), scaled(c, 8));
		sd_chamfer_outline(c, col(STRATA_COLOR_LINE), scaled(c, x), scaled(c, y), scaled(c, cw), scaled(c, h), scaled(c, 8), c->scale);
		draw_section(c, scaled(c, x + 12), scaled(c, y + 4), scaled(c, cw - 24), g->title, NULL);
		int kw = 0; /* key column: as wide as this card's longest key */
		for (int r = 0; r < n; r++) {
			int w = sd_text_width(mono, g->rows[r].keys);
			kw = w > kw ? w : kw;
		}
		kw = kw / c->scale + 14;
		if (kw > (cw - 24) / 2)
			kw = (cw - 24) / 2;
		for (int r = 0; r < n; r++) {
			int ry = y + 28 + r * rh;
			int b = sd_baseline(ui, scaled(c, ry), scaled(c, rh));
			sd_text(c, mono, scaled(c, x + 12), b, col(STRATA_COLOR_ACCENT), g->rows[r].keys, scaled(c, kw - 6));
			sd_text(c, ui, scaled(c, x + 12 + kw), b, col(STRATA_COLOR_TEXT), g->rows[r].what, scaled(c, cw - 24 - kw));
		}
		colh[k] += h + gap;
	}
}

static void help_key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s; (void)mods; (void)utf8;
	if (sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R || sym == XKB_KEY_Shift_L || sym == XKB_KEY_Shift_R)
		return;
	help_toggle(); /* any key closes: the map is a glance, not a place */
}

static void help_pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t b, double sc)
{
	(void)s; (void)x; (void)y; (void)b; (void)sc;
	if (ev == SUI_PTR_PRESS)
		help_toggle();
}

static void help_closed(struct sui_surface *s)
{
	sui_surface_destroy(s);
	shell->help = NULL;
}

static const struct sui_surface_impl help_impl = {
	.draw = help_draw, .key = help_key, .pointer = help_pointer, .closed = help_closed,
};

void help_toggle(void)
{
	if (shell->help) {
		sui_surface_destroy(shell->help);
		shell->help = NULL;
		return;
	}
	shell_close_strata();
	if (lens_is_open())
		lens_close();
	shell->help = sui_layer_new(shell->app, shell->primary, 3, "strata-help", &help_impl, NULL);
	if (!shell->help)
		return;
	/* All four edges, exclusive -1: covers the Spine's zone too, so the
	 * callouts can sit right beside it. */
	sui_layer_set(shell->help, 1 | 2 | 4 | 8, 0, 0, -1, 0, 0, 0, 0, 1);
	sui_surface_commit_initial(shell->help);
}

/* ------------------------------------------------------- first-run card */

static const char *rules[3][2] = {
	{ "Press Super and type what you want.", "Apps, files, windows, settings, math: one line finds them all." },
	{ "The left edge is everything else.", "Your windows at the top, the machine at the bottom. Click it, or press Alt+Tab." },
	{ "Levels are floors.", "Put different tasks on different levels: Super+Page Up / Page Down." },
};

static int fr_step; /* 0..2 = rule being read */

/* The live image boots with boot=live (live-boot); an installed system never does. */
static bool live_session(void)
{
	char cmd[2048] = "";
	FILE *f = fopen("/proc/cmdline", "re");
	if (f) {
		if (!fgets(cmd, sizeof cmd, f))
			cmd[0] = '\0';
		fclose(f);
	}
	return strstr(cmd, "boot=live") != NULL || getenv("STRATA_LIVE");
}

static void install_action(const char *action, const char *arg)
{
	(void)arg;
	if (strcmp(action, "install") && strcmp(action, "default"))
		return;
	char *argv[] = { "strata-install", NULL };
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL))
		notify_local("STRATA", "The installer is not on this system", "", 1);
}

static void firstrun_draw(struct sui_surface *s, struct sd_canvas *c)
{
	int W = s->width, H = s->height;
	sd_clear(c);
	sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), 0, 0, c->width, c->height, scaled(c, 12));
	sd_chamfer_outline(c, col(STRATA_COLOR_ACCENT), 0, 0, c->width, c->height, scaled(c, 12), c->scale);
	struct fcft_font *ui = font_ui(c), *big = font_big(c, shell->theme.font_size * 2);
	draw_section(c, scaled(c, 24), scaled(c, 14), scaled(c, W - 48), "WELCOME TO STRATA",
		     live_session() ? "live system · Super, type install" : "three rules");
	int y = 50, rh = (H - 50 - 44) / 3;
	for (int i = 0; i < 3; i++) {
		bool cur = i == fr_step;
		uint32_t tc = cur ? col(STRATA_COLOR_TEXT) : col(STRATA_COLOR_MUTED);
		if (cur)
			draw_row_select(c, scaled(c, 12), scaled(c, y), scaled(c, W - 24), scaled(c, rh - 4));
		char n[4];
		snprintf(n, sizeof n, "%d", i + 1);
		sd_text(c, big, scaled(c, 28), sd_baseline(big, scaled(c, y), scaled(c, rh - 4)),
			cur ? col(STRATA_COLOR_ACCENT) : col(STRATA_COLOR_FAINT), n, scaled(c, 40));
		int tx = 72, tw = W - tx - 24;
		sd_text(c, ui, scaled(c, tx), sd_baseline(ui, scaled(c, y + 6), scaled(c, 22)), tc, rules[i][0], scaled(c, tw));
		char lines[2][256];
		int nl = wrap_text(ui, rules[i][1], scaled(c, tw), lines, 2);
		for (int l = 0; l < nl; l++)
			sd_text(c, ui, scaled(c, tx), sd_baseline(ui, scaled(c, y + 28 + l * 20), scaled(c, 20)),
				col(STRATA_COLOR_MUTED), lines[l], scaled(c, tw));
		y += rh;
	}
	sd_text(c, font_label(c), scaled(c, 24), sd_baseline(font_label(c), scaled(c, H - 36), scaled(c, 28)),
		col(STRATA_COLOR_FAINT), fr_step < 2 ? "ENTER  next    ESC  skip    SUPER+/  all shortcuts, any time"
						     : "ENTER  start    SUPER+/  all shortcuts, any time",
		scaled(c, W - 48));
}

static void firstrun_done(void)
{
	char path[512];
	state_dir(path, sizeof path - 16);
	strncat(path, "/first-run", sizeof path - strlen(path) - 1);
	FILE *f = fopen(path, "we");
	if (f) {
		fputs("seen\n", f);
		fclose(f);
	}
	if (shell->firstrun)
		sui_surface_destroy(shell->firstrun);
	shell->firstrun = NULL;
	shell->teach = 0;
	spine_update();
	/* §12.3: say once which visual mode the probe picked, and why. */
	static const char *tiers[] = { "FULL", "LITE", "STILL" };
	char summary[64];
	snprintf(summary, sizeof summary, "Visual mode: %s", tiers[shell->tier >= 0 && shell->tier <= 2 ? shell->tier : 0]);
	notify_local("STRATA", summary, shell->tier_reason[0] ? shell->tier_reason : "Change it in the system panel.", 0);
	if (live_session()) {
		const char *actions[] = { "default", "install", "install", "install STRATA", NULL };
		notify_local_full("STRATA", "system-software-install", "This is the live system",
				  "Nothing you do here is kept. Install STRATA to keep your files and settings.",
				  actions, install_action, "");
	}
}

static void firstrun_advance(void)
{
	if (fr_step >= 2) {
		firstrun_done();
		return;
	}
	fr_step++;
	shell->teach = fr_step + 1;
	spine_update();
	sui_surface_redraw(shell->firstrun);
}

static void firstrun_key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s; (void)mods; (void)utf8;
	if (sym == XKB_KEY_Escape)
		firstrun_done();
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space || sym == XKB_KEY_Right ||
		 sym == XKB_KEY_Down)
		firstrun_advance();
	else if ((sym == XKB_KEY_Left || sym == XKB_KEY_Up) && fr_step > 0) {
		fr_step--;
		shell->teach = fr_step + 1;
		spine_update();
		sui_surface_redraw(shell->firstrun);
	} else if (sym == XKB_KEY_slash && (mods & SUI_SUPER)) {
		firstrun_done();
		help_toggle();
	}
}

static void firstrun_pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t b, double sc)
{
	(void)s; (void)x; (void)y; (void)b; (void)sc;
	if (ev == SUI_PTR_PRESS)
		firstrun_advance();
}

static void firstrun_closed(struct sui_surface *s)
{
	sui_surface_destroy(s);
	shell->firstrun = NULL;
	shell->teach = 0;
}

static const struct sui_surface_impl firstrun_impl = {
	.draw = firstrun_draw, .key = firstrun_key, .pointer = firstrun_pointer, .closed = firstrun_closed,
};

void firstrun_maybe_show(void)
{
	char path[512];
	state_dir(path, sizeof path - 16);
	strncat(path, "/first-run", sizeof path - strlen(path) - 1);
	if (access(path, F_OK) == 0 || getenv("STRATA_NO_FIRSTRUN"))
		return;
	int w = shell->out_w > 0 && shell->out_w < 640 ? shell->out_w * 9 / 10 : 560;
	int h = shell->compact ? 300 : 340;
	shell->firstrun = sui_layer_new(shell->app, shell->primary, 3, "strata-firstrun", &firstrun_impl, NULL);
	if (!shell->firstrun)
		return;
	/* No anchor: the compositor centres it in the Focus area. */
	sui_layer_set(shell->firstrun, 0, w, h, 0, 0, 0, 0, 0, 1);
	sui_surface_commit_initial(shell->firstrun);
	fr_step = 0;
	shell->teach = 1;
	spine_update();
}

/* ------------------------------------------------------------ idle lock */

static void idled(void *data, struct ext_idle_notification_v1 *n)
{
	(void)data; (void)n;
	power_action("lock");
}

static void resumed(void *data, struct ext_idle_notification_v1 *n)
{
	(void)data; (void)n;
}

static const struct ext_idle_notification_v1_listener idle_listener = { idled, resumed };

static char session_path[256];

static void login1_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
			  const char *signal, GVariant *params, gpointer data)
{
	(void)c; (void)sender; (void)iface; (void)data;
	if (!strcmp(signal, "PrepareForSleep")) {
		gboolean start = FALSE;
		g_variant_get(params, "(b)", &start);
		/* Lid closed or a Suspend from anywhere: be locked before the
		 * machine sleeps, so nothing private is shown on wake. */
		if (start)
			power_action("lock");
	} else if (!strcmp(signal, "Lock") && !strcmp(path, session_path)) {
		power_action("lock"); /* loginctl lock-session */
	}
}

/* (Re)arm the idle lock for shell->lock_after_min minutes (0 = never). */
void idle_rearm(void)
{
	if (shell->idle) {
		ext_idle_notification_v1_destroy(shell->idle);
		shell->idle = NULL;
	}
	if (shell->lock_after_min <= 0)
		return;
	if (!shell->idle_notifier)
		shell->idle_notifier = sui_app_bind(shell->app, &ext_idle_notifier_v1_interface, 1);
	struct wl_seat *seat = sui_app_seat(shell->app);
	if (shell->idle_notifier && seat) {
		/* Idle inhibitors (video players) hold this back: the
		 * compositor does not count time while one is active. */
		shell->idle = ext_idle_notifier_v1_get_idle_notification(shell->idle_notifier,
									 (uint32_t)shell->lock_after_min * 60000, seat);
		ext_idle_notification_v1_add_listener(shell->idle, &idle_listener, NULL);
	}
}

void idle_init(void)
{
	idle_rearm();
	if (!shell->system_bus)
		return;
	GVariant *v = g_dbus_connection_call_sync(shell->system_bus, "org.freedesktop.login1", "/org/freedesktop/login1",
						  "org.freedesktop.login1.Manager", "GetSessionByPID",
						  g_variant_new("(u)", (guint32)getpid()), G_VARIANT_TYPE("(o)"),
						  G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
	if (v) {
		const char *p;
		g_variant_get(v, "(&o)", &p);
		g_strlcpy(session_path, p, sizeof session_path);
		g_variant_unref(v);
	}
	g_dbus_connection_signal_subscribe(shell->system_bus, "org.freedesktop.login1", "org.freedesktop.login1.Manager",
					   "PrepareForSleep", "/org/freedesktop/login1", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
					   login1_signal, NULL, NULL);
	if (session_path[0])
		g_dbus_connection_signal_subscribe(shell->system_bus, "org.freedesktop.login1",
						   "org.freedesktop.login1.Session", "Lock", session_path, NULL,
						   G_DBUS_SIGNAL_FLAGS_NONE, login1_signal, NULL, NULL);
}
