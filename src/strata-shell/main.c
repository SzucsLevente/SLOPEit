// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-shell: the Spine, the Context and System strata, the command lens,
 * notifications, the help overlay and idle locking (DESIGN.md §2-§3).
 * One process, one GLib main loop; talks to strata-wm over strata-shell-v1.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shell.h"

struct shell *shell;

/* ---------------------------------------------------------------- style */

int scaled(const struct sd_canvas *c, double logical)
{
	return (int)(logical * c->scale + 0.5);
}

static struct fcft_font *font_sized(const struct sd_canvas *c, const char *family, int px)
{
	return sd_font(family, (int)(px * shell->cfg.text_scale * c->scale + 0.5));
}

struct fcft_font *font_ui(const struct sd_canvas *c) { return font_sized(c, shell->theme.font_sans, shell->theme.font_size); }
struct fcft_font *font_label(const struct sd_canvas *c) { return font_sized(c, shell->theme.font_mono, shell->theme.label_size); }
struct fcft_font *font_lens(const struct sd_canvas *c) { return font_sized(c, shell->theme.font_sans, shell->theme.lens_size); }
struct fcft_font *font_big(const struct sd_canvas *c, int px) { return font_sized(c, shell->theme.font_mono, px); }

uint32_t col(enum strata_color_role r)
{
	return shell->theme.color[r];
}

uint32_t col_alpha(enum strata_color_role r, double a)
{
	return (shell->theme.color[r] & 0x00ffffff) | ((uint32_t)(a * 255) << 24);
}

/* Section label in mono caps with an optional right-aligned hint. */
void draw_section(struct sd_canvas *c, int x, int y, int w, const char *label, const char *right)
{
	struct fcft_font *f = font_label(c);
	int h = scaled(c, 22);
	int b = sd_baseline(f, y, h);
	sd_text(c, f, x, b, col(STRATA_COLOR_MUTED), label, w);
	if (right)
		sd_text_right(c, f, x + w, b, col(STRATA_COLOR_FAINT), right, w / 2);
}

/* Selection: a 3 px accent bar plus the ridge colour (DESIGN.md §5.1). */
void draw_row_select(struct sd_canvas *c, int x, int y, int w, int h)
{
	sd_fill(c, col(STRATA_COLOR_RIDGE), x, y, w, h);
	sd_fill(c, col(STRATA_COLOR_ACCENT), x, y, scaled(c, 3), h);
}

int wrap_text(struct fcft_font *f, const char *text, int maxw, char lines[][256], int maxlines)
{
	int n = 0;
	const char *p = text;
	while (*p && n < maxlines) {
		while (*p == ' ' || *p == '\n')
			p++;
		if (!*p)
			break;
		char buf[256] = "";
		size_t blen = 0;
		const char *last_fit = p;
		size_t last_len = 0;
		const char *q = p;
		while (*q && *q != '\n' && blen < sizeof buf - 1) {
			buf[blen++] = *q++;
			buf[blen] = '\0';
			if (*q == ' ' || *q == '\0' || *q == '\n') {
				if (sd_text_width(f, buf) > maxw && last_len)
					break;
				last_fit = q;
				last_len = blen;
			}
		}
		if (!last_len) { /* a single long word: let the drawing cut it */
			last_fit = q;
			last_len = blen;
		}
		if (n == maxlines - 1 && *last_fit && *last_fit != '\n') {
			snprintf(lines[n++], 256, "%s", p); /* last line: the ellipsis cuts */
			char *nl = strchr(lines[n - 1], '\n');
			if (nl) *nl = '\0';
			break;
		}
		memcpy(lines[n], p, last_len);
		lines[n][last_len] = '\0';
		n++;
		p = last_fit;
	}
	return n;
}

void state_dir(char *out, size_t n)
{
	const char *xs = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	if (xs && *xs)
		snprintf(out, n, "%s/strata", xs);
	else
		snprintf(out, n, "%s/.local/state/strata", home ? home : "/tmp");
	strata_mkdir_p(out, 0700);
}

/* ------------------------------------------------------------- compositor */

void shell_action(const char *action, const char *arg)
{
	if (shell->mgr) {
		strata_shell_manager_v1_run_action(shell->mgr, action, arg);
		wl_display_flush(sui_app_display(shell->app));
	}
}

/* Programs are started by the compositor: one systemd scope each. */
void shell_exec(const char *command)
{
	shell_action("exec", command);
}

struct sh_window *shell_window(uint32_t id)
{
	for (int i = 0; i < shell->nwindows; i++)
		if (shell->windows[i].id == id)
			return &shell->windows[i];
	return NULL;
}

void shell_close_strata(void)
{
	context_close();
	system_close();
	lens_close();
}

static void on_level(void *d, struct strata_shell_manager_v1 *m, uint32_t index, const char *name,
		     uint32_t windows, uint32_t flags)
{
	(void)d; (void)m;
	if (shell->pend_nlevels >= MAX_LEVELS)
		return;
	struct sh_level *l = &shell->pend_levels[shell->pend_nlevels++];
	l->index = (int)index;
	g_strlcpy(l->name, name, sizeof l->name);
	l->windows = (int)windows;
	l->flags = flags;
}

static void on_window(void *d, struct strata_shell_manager_v1 *m, uint32_t id, uint32_t level, uint32_t pos,
		      const char *app_id, const char *title, uint32_t flags)
{
	(void)d; (void)m;
	if (shell->pend_nwindows >= MAX_WINDOWS)
		return;
	struct sh_window *w = &shell->pend_windows[shell->pend_nwindows++];
	w->id = id;
	w->level = (int)level;
	w->position = (int)pos;
	g_strlcpy(w->app_id, app_id, sizeof w->app_id);
	g_strlcpy(w->title, title, sizeof w->title);
	w->flags = flags;
}

static void on_tier(void *d, struct strata_shell_manager_v1 *m, uint32_t tier, const char *reason)
{
	(void)d; (void)m;
	shell->tier = (int)tier;
	g_strlcpy(shell->tier_reason, reason, sizeof shell->tier_reason);
}

static void on_done(void *d, struct strata_shell_manager_v1 *m)
{
	(void)d; (void)m;
	memcpy(shell->levels, shell->pend_levels, sizeof shell->levels);
	shell->nlevels = shell->pend_nlevels;
	memcpy(shell->windows, shell->pend_windows, sizeof shell->windows);
	shell->nwindows = shell->pend_nwindows;
	shell->pend_nlevels = shell->pend_nwindows = 0;
	shell->current_level = 1;
	for (int i = 0; i < shell->nlevels; i++)
		if (shell->levels[i].flags & STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_CURRENT)
			shell->current_level = shell->levels[i].index;
	shell->focused_id = 0;
	for (int i = 0; i < shell->nwindows; i++)
		if (shell->windows[i].flags & STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_FOCUSED)
			shell->focused_id = shell->windows[i].id;
	spine_update();
	context_update();
	if (lens_is_open())
		lens_refresh();
}

static void toggle_high_contrast(void)
{
	bool hc = strcmp(shell->cfg.theme, "basalt-hc") == 0;
	const char *prev = strata_config_get(&shell->cfg, "appearance", "theme-before-hc", "basalt");
	if (hc) {
		strata_config_write_user("appearance", "theme", prev);
		strata_config_write_user("appearance", "theme-before-hc", "");
	} else {
		strata_config_write_user("appearance", "theme-before-hc", shell->cfg.theme);
		strata_config_write_user("appearance", "theme", "basalt-hc");
	}
	shell_exec("strata-themegen --quiet apply; strata-ctl reload");
}

static void on_stratum(void *d, struct strata_shell_manager_v1 *m, const char *name, const char *arg)
{
	(void)d; (void)m;
	if (!strcmp(name, "lens")) {
		if (lens_is_open() && !arg)
			lens_close();
		else
			lens_open(SCOPE_ALL, arg);
	} else if (!strcmp(name, "clipboard")) lens_open(SCOPE_CLIP, arg);
	else if (!strcmp(name, "command")) lens_open(SCOPE_COMMAND, arg);
	else if (!strcmp(name, "task-monitor")) lens_open(SCOPE_PROC, arg);
	else if (!strcmp(name, "session-menu")) lens_open(SCOPE_SESSION, NULL);
	else if (!strcmp(name, "screenshot")) lens_open(SCOPE_SHOT, NULL);
	else if (!strcmp(name, "display-mode")) lens_open(SCOPE_DISPLAY, NULL);
	else if (!strcmp(name, "sticky-mods")) {
		g_strlcpy(shell->sticky, arg ? arg : "", sizeof shell->sticky);
		spine_update();
	} else if (!strcmp(name, "a11y-changed") && arg) {
		bool on = g_str_has_suffix(arg, " on");
		bool sticky = g_str_has_prefix(arg, "sticky");
		/* Toggled from the keyboard: keep it across reloads and logins. */
		strata_config_write_user("accessibility", sticky ? "sticky-keys" : "slow-keys", on ? "true" : "false");
		notify_local("Accessibility", sticky ? (on ? "Sticky keys on" : "Sticky keys off")
						      : (on ? "Slow keys on" : "Slow keys off"),
			     sticky ? (on ? "Tap Shift, Ctrl or Alt, then the key; tap twice to lock. Shift ×5 turns it off."
					  : "Shift five times turns sticky keys on again.")
				    : (on ? "Hold a key a moment for it to count." : ""), 0);
	} else if (!strcmp(name, "context")) context_toggle(false);
	else if (!strcmp(name, "system")) system_toggle(0);
	else if (!strcmp(name, "notifications")) system_toggle(1);
	else if (!strcmp(name, "clear-notifications")) notify_clear_all();
	else if (!strcmp(name, "dnd")) notify_set_dnd(!shell->dnd);
	else if (!strcmp(name, "help")) help_toggle();
	else if (!strcmp(name, "volume")) {
		if (arg && !strcmp(arg, "mute")) sound_change(0, true);
		else sound_change(arg && !strcmp(arg, "down") ? -5 : 5, false);
	} else if (!strcmp(name, "brightness")) brightness_change(arg && !strcmp(arg, "down") ? -5 : 5);
	else if (!strcmp(name, "high-contrast")) toggle_high_contrast();
	else if (!strcmp(name, "screen-reader")) {
		if (access("/usr/bin/orca", X_OK) == 0)
			shell_exec("pkill -x orca || orca");
		else
			notify_local("STRATA", "Screen reader not installed",
				     "Install Orca from Settings › Accessibility; it needs about 60 MB.", 1);
	} else if (!strcmp(name, "text-size")) {
		double ts = shell->cfg.text_scale + (arg && !strcmp(arg, "down") ? -0.1 : 0.1);
		ts = ts < 0.75 ? 0.75 : ts > 2.0 ? 2.0 : ts;
		char v[16];
		snprintf(v, sizeof v, "%.2f", ts);
		strata_config_write_user("appearance", "text-scale", v);
		shell->cfg.text_scale = ts;
		shell_exec("strata-themegen --quiet apply");
		spine_create(); /* the Spine width follows the text size */
	} else if (!strcmp(name, "notify-tier"))
		notify_local("STRATA", "Animations reduced", arg ? arg : "", 1);
}

static void on_switcher(void *d, struct strata_shell_manager_v1 *m, uint32_t state, uint32_t id)
{
	(void)d; (void)m;
	if (state == STRATA_SHELL_MANAGER_V1_SWITCHER_STATE_UPDATE) {
		shell->ctx.selected_id = id;
		if (!shell->context || !shell->ctx.switching)
			context_toggle(true);
		else
			context_update();
	} else {
		shell->ctx.switching = false;
		context_close();
	}
}

static const struct strata_shell_manager_v1_listener mgr_listener = {
	.level = on_level, .window = on_window, .visual_tier = on_tier, .done = on_done,
	.stratum = on_stratum, .switcher = on_switcher,
};

/* ------------------------------------------------------------------- main */

/* Settings writes ~/.config/strata/strata.conf; follow it (theme, accent,
 * text size, clock format, lock delay) without a restart. */
static guint config_debounce;

static gboolean config_reload(gpointer data)
{
	(void)data;
	config_debounce = 0;
	strata_config_finish(&shell->cfg);
	strata_config_load(&shell->cfg);
	struct strata_theme t;
	char err[256];
	if (strata_theme_load(&t, shell->cfg.theme, shell->cfg.accent, err, sizeof err) == 0) {
		strata_theme_finish(&shell->theme);
		shell->theme = t;
	}
	int lock_after = strata_parse_int(strata_config_get(&shell->cfg, "session", "lock-after", "10"), 10, 0, 600);
	if (lock_after != shell->lock_after_min) {
		shell->lock_after_min = lock_after;
		idle_rearm();
	}
	nightlight_apply();
	spine_create(); /* its width follows the text size */
	sui_app_redraw_all(shell->app);
	return G_SOURCE_REMOVE;
}

static void config_changed(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer data)
{
	(void)m; (void)f; (void)other; (void)data;
	if (ev != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && ev != G_FILE_MONITOR_EVENT_CREATED &&
	    ev != G_FILE_MONITOR_EVENT_DELETED && ev != G_FILE_MONITOR_EVENT_RENAMED &&
	    ev != G_FILE_MONITOR_EVENT_MOVED_IN)
		return;
	if (config_debounce)
		g_source_remove(config_debounce);
	config_debounce = g_timeout_add(250, config_reload, NULL);
}

static void config_watch(void)
{
	char path[4096];
	strata_config_path("strata.conf", path, sizeof path);
	/* Watch the directory: the file is replaced by rename, not rewritten. */
	char *dir = g_path_get_dirname(path);
	strata_mkdir_p(dir, 0755);
	GFile *d = g_file_new_for_path(dir);
	GFileMonitor *m = g_file_monitor_directory(d, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
	if (m)
		g_signal_connect(m, "changed", G_CALLBACK(config_changed), NULL); /* kept for the process lifetime */
	g_object_unref(d);
	g_free(dir);
}

static gboolean on_unix_signal(gpointer data)
{
	(void)data;
	g_main_loop_quit(shell->loop);
	return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
	(void)argc; (void)argv;
	setlocale(LC_ALL, "");
	signal(SIGPIPE, SIG_IGN);
	shell = calloc(1, sizeof *shell);
	shell->loop = g_main_loop_new(NULL, FALSE);
	strata_config_load(&shell->cfg);
	char err[256];
	if (strata_theme_load(&shell->theme, shell->cfg.theme, shell->cfg.accent, err, sizeof err) < 0 &&
	    strata_theme_load(&shell->theme, "basalt", NULL, err, sizeof err) < 0) {
		g_printerr("strata-shell: %s\n", err);
		return 1;
	}
	shell->app = sui_app_new(shell->loop);
	if (!shell->app) {
		g_printerr("strata-shell: cannot connect to the Wayland compositor\n");
		return 1;
	}
	shell->mgr = sui_app_bind(shell->app, &strata_shell_manager_v1_interface, 1);
	if (!shell->mgr) {
		g_printerr("strata-shell: strata-wm does not offer strata-shell-v1 to this program\n");
		return 1;
	}
	strata_shell_manager_v1_add_listener(shell->mgr, &mgr_listener, NULL);
	strata_shell_manager_v1_get_state(shell->mgr);

	shell->session_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	shell->system_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
	shell->lock_after_min = strata_parse_int(strata_config_get(&shell->cfg, "session", "lock-after", "10"), 10, 0, 600);

	frecency_load();
	apps_load();
	system_providers_init();
	spine_create();
	notify_init();
	clipboard_start();
	clock_start();
	idle_init();
	config_watch();
	/* Settings > Accessibility: the screen reader starts with the session. */
	if (strata_parse_bool(strata_config_get(&shell->cfg, "accessibility", "screen-reader", "false"), false) &&
	    access("/usr/bin/orca", X_OK) == 0)
		shell_exec("orca");
	wl_display_roundtrip(sui_app_display(shell->app));
	firstrun_maybe_show();

	g_unix_signal_add(SIGTERM, on_unix_signal, NULL);
	g_unix_signal_add(SIGINT, on_unix_signal, NULL);
	g_main_loop_run(shell->loop);
	nightlight_stop();

	sui_app_destroy(shell->app);
	strata_theme_finish(&shell->theme);
	strata_config_finish(&shell->cfg);
	return 0;
}
