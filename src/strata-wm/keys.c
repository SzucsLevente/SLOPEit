// SPDX-License-Identifier: GPL-3.0-or-later
/* Key bindings (keys.conf) and the action table shared by bindings,
 * strata-ctl and the shell (strata-shell-v1 run_action). */
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_keyboard.h>

#include "server.h"

/* ---------------------------------------------------------------- parsing */

static bool parse_combo(const char *combo, uint32_t *mods, xkb_keysym_t *sym)
{
	char buf[128];
	snprintf(buf, sizeof buf, "%s", combo);
	*mods = 0;
	*sym = XKB_KEY_NoSymbol;
	char *save = NULL;
	char *parts[8];
	int n = 0;
	for (char *t = strtok_r(buf, "+", &save); t && n < 8; t = strtok_r(NULL, "+", &save))
		parts[n++] = t;
	if (n == 0)
		return false;
	for (int i = 0; i < n; i++) {
		const char *p = parts[i];
		uint32_t m = 0;
		if (!strcasecmp(p, "Super") || !strcasecmp(p, "Logo") || !strcasecmp(p, "Mod4")) m = WLR_MODIFIER_LOGO;
		else if (!strcasecmp(p, "Alt") || !strcasecmp(p, "Mod1")) m = WLR_MODIFIER_ALT;
		else if (!strcasecmp(p, "Ctrl") || !strcasecmp(p, "Control")) m = WLR_MODIFIER_CTRL;
		else if (!strcasecmp(p, "Shift")) m = WLR_MODIFIER_SHIFT;
		if (m && i < n - 1) {
			*mods |= m;
			continue;
		}
		if (m && i == n - 1 && n == 1 && m == WLR_MODIFIER_LOGO) {
			*mods = WLR_MODIFIER_LOGO; /* "Super" alone: a tap */
			return true;
		}
		if (i != n - 1)
			return false;
		*sym = xkb_keysym_from_name(p, XKB_KEYSYM_CASE_INSENSITIVE);
		if (*sym == XKB_KEY_NoSymbol)
			return false;
		*sym = xkb_keysym_to_lower(*sym);
	}
	return *sym != XKB_KEY_NoSymbol;
}

static void bind(struct server *s, uint32_t mods, xkb_keysym_t sym, const char *action, const char *arg)
{
	for (size_t i = 0; i < s->binding_count; i++) {
		struct binding *b = &s->bindings[i];
		if (b->mods == mods && b->sym == sym) {
			free(b->action);
			free(b->arg);
			b->action = strdup(action);
			b->arg = arg ? strdup(arg) : NULL;
			return;
		}
	}
	s->bindings = realloc(s->bindings, (s->binding_count + 1) * sizeof *s->bindings);
	s->bindings[s->binding_count++] = (struct binding){
		.mods = mods, .sym = sym, .action = strdup(action), .arg = arg ? strdup(arg) : NULL,
	};
}

static void unbind(struct server *s, uint32_t mods, xkb_keysym_t sym)
{
	for (size_t i = 0; i < s->binding_count; i++)
		if (s->bindings[i].mods == mods && s->bindings[i].sym == sym) {
			free(s->bindings[i].action);
			free(s->bindings[i].arg);
			s->bindings[i] = s->bindings[--s->binding_count];
			return;
		}
}

static void load_file(struct server *s, const char *path)
{
	struct strata_ini ini = { 0 };
	if (strata_ini_load(&ini, path) < 0)
		return;
	for (size_t i = 0; i < ini.len; i++) {
		struct strata_ini_entry *e = &ini.entries[i];
		if (strcmp(e->section, "bindings") != 0)
			continue;
		uint32_t mods;
		xkb_keysym_t sym;
		if (!parse_combo(e->key, &mods, &sym)) {
			LOG(ERROR, "%s: cannot parse key combination '%s'", path, e->key);
			continue;
		}
		char act[128];
		snprintf(act, sizeof act, "%s", e->value);
		char *arg = act;
		while (*arg && !isspace((unsigned char)*arg))
			arg++;
		if (*arg) {
			*arg++ = '\0';
			while (isspace((unsigned char)*arg))
				arg++;
		}
		if (!strcmp(act, "none"))
			unbind(s, mods, sym);
		else
			bind(s, mods, sym, act, *arg ? arg : NULL);
	}
	strata_ini_finish(&ini);
}

void bindings_load(struct server *s)
{
	char path[PATH_MAX];
	/* The login screen runs as an unprivileged user before anyone has
	 * logged in: no binding may start a program there. VT switching is
	 * handled in input.c and still works. */
	if (s->greeter)
		return;
	if (strata_find_data_file("defaults/keys.conf", path, sizeof path))
		load_file(s, path);
	else {
		LOG(ERROR, "defaults/keys.conf not found: emergency bindings only");
		bind(s, WLR_MODIFIER_LOGO, XKB_KEY_Return, "spawn", "terminal");
		bind(s, WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT, XKB_KEY_BackSpace, "quit", NULL);
	}
	strata_config_path("keys.conf", path, sizeof path);
	load_file(s, path);
	LOG(INFO, "%zu key bindings", s->binding_count);
}

void bindings_free(struct server *s)
{
	for (size_t i = 0; i < s->binding_count; i++) {
		free(s->bindings[i].action);
		free(s->bindings[i].arg);
	}
	free(s->bindings);
	s->bindings = NULL;
	s->binding_count = 0;
}

bool bindings_handle(struct server *s, uint32_t mods, xkb_keysym_t sym)
{
	mods &= WLR_MODIFIER_LOGO | WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL | WLR_MODIFIER_SHIFT;
	for (size_t i = 0; i < s->binding_count; i++) {
		struct binding *b = &s->bindings[i];
		if (b->mods == mods && b->sym == sym) {
			action_run(s, b->action, b->arg);
			return true;
		}
	}
	return false;
}

/* ---------------------------------------------------------- Alt+Tab */

static void switcher_show(struct server *s)
{
	struct view *v = s->switcher.list[s->switcher.index];
	struct output *o = output_focused(s);
	if (o && o->level != v->level)
		level_go(s, v->level, false);
	/* Live preview: raise the selected window without changing the MRU
	 * order yet, so cancelling restores everything. */
	struct level *lv = &s->levels[v->level];
	struct view *w;
	wl_list_for_each(w, &lv->views, level_link)
		if (!w->floating && !w->fullscreen)
			wlr_scene_node_set_enabled(&w->tree->node, w == v);
	wlr_scene_node_set_enabled(&v->tree->node, true);
	if (!v->floating && !v->fullscreen && lv->layout != LAYOUT_PAIR)
		view_set_box(v, o ? o->usable : v->box);
	wlr_scene_node_raise_to_top(&v->tree->node);
	ipc_send_switcher(s, 0, v->id);
}

void switcher_step(struct server *s, int dir)
{
	if (!s->switcher.active) {
		/* Current level first (MRU), then the other levels. */
		size_t n = 0;
		for (int l = 0; l < s->level_count; l++)
			n += (size_t)wl_list_length(&s->levels[l].views);
		if (n < 2)
			return;
		s->switcher.list = calloc(n, sizeof *s->switcher.list);
		int cur = level_current_index(s);
		size_t k = 0;
		struct view *v;
		wl_list_for_each(v, &s->levels[cur].views, level_link)
			s->switcher.list[k++] = v;
		for (int l = 0; l < s->level_count; l++)
			if (l != cur)
				wl_list_for_each(v, &s->levels[l].views, level_link)
					s->switcher.list[k++] = v;
		s->switcher.len = k;
		s->switcher.index = 0;
		s->switcher.active = true;
	}
	size_t len = s->switcher.len;
	s->switcher.index = (s->switcher.index + len + (size_t)(dir > 0 ? 1 : len - 1)) % len;
	switcher_show(s);
}

void switcher_finish(struct server *s, bool commit)
{
	if (!s->switcher.active)
		return;
	struct view *sel = s->switcher.list[s->switcher.index];
	s->switcher.active = false;
	free(s->switcher.list);
	s->switcher.list = NULL;
	if (commit && sel->mapped) {
		view_focus(sel);
		ipc_send_switcher(s, 1, sel->id);
	} else {
		ipc_send_switcher(s, 2, 0);
	}
	arrange_all(s);
}

/* ---------------------------------------------------------------- actions */

static const char *app_command(struct server *s, const char *arg)
{
	/* "spawn terminal" -> [apps] terminal = foot; anything else is literal. */
	const char *cmd = arg ? strata_config_get(&s->config, "apps", arg, NULL) : NULL;
	return cmd ? cmd : arg;
}

static void set_tier_mode(struct server *s, const char *mode)
{
	strata_ini_set(&s->config.ini, "performance", "visual-mode", mode);
	s->config.visual_mode = strata_visual_mode_parse(mode);
	tier_init(s);
}

/* Actions the shell implements; strata-wm forwards them (DESIGN.md §10). */
static const char *const shell_actions[] = {
	"lens", "context", "system", "notifications", "dnd", "help", "clipboard",
	"command", "session-menu", "task-monitor", "display-mode", "text-size",
	"screen-reader", "high-contrast", "clear-notifications", "volume", "brightness",
};

void action_run(struct server *s, const char *a, const char *arg)
{
	struct view *f = s->focused;
	LOG(DEBUG, "action %s %s", a, arg ? arg : "");
	/* Volume and brightness show an OSD in the Spine; without the shell
	 * they still work, just without feedback. */
	if ((!strcmp(a, "volume") || !strcmp(a, "brightness")) && !ipc_has_shell(s)) {
		bool down = arg && !strcmp(arg, "down"), mute = arg && !strcmp(arg, "mute");
		if (!strcmp(a, "brightness"))
			server_spawn(s, down ? "brightnessctl -q set 5%-" : "brightnessctl -q set 5%+");
		else
			server_spawn(s, mute ? "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle"
				     : down ? "wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%-"
					    : "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+");
		return;
	}
	for (size_t i = 0; i < sizeof shell_actions / sizeof shell_actions[0]; i++)
		if (!strcmp(a, shell_actions[i])) {
			if (!ipc_has_shell(s))
				LOG(INFO, "'%s' needs strata-shell, which is not running", a);
			ipc_send_stratum(s, a, arg);
			return;
		}

	if (!strcmp(a, "spawn")) server_spawn(s, app_command(s, arg));
	else if (!strcmp(a, "exec")) server_spawn(s, arg);
	else if (!strcmp(a, "close")) { if (f) f->impl->close(f); }
	else if (!strcmp(a, "fill")) layout_fill(s);
	else if (!strcmp(a, "pair")) layout_pair(s, arg && !strcmp(arg, "right") ? 1 : 0);
	else if (!strcmp(a, "swap")) layout_swap(s);
	else if (!strcmp(a, "pair-resize")) layout_resize_pair(s, strata_parse_double(arg, 0.05, -0.5, 0.5));
	else if (!strcmp(a, "float")) { if (f) view_toggle_float(f); }
	else if (!strcmp(a, "fullscreen")) { if (f) view_toggle_fullscreen(f); }
	else if (!strcmp(a, "switch")) switcher_step(s, arg && !strcmp(arg, "prev") ? -1 : 1);
	else if (!strcmp(a, "focus-prev")) {
		struct level *lv = level_current(s);
		if (wl_list_length(&lv->views) >= 2)
			view_focus(wl_container_of(lv->views.next->next, f, level_link));
	} else if (!strcmp(a, "focus-app")) {
		/* Next window of the same app (Alt+`). */
		if (f && f->impl->app_id(f)) {
			struct level *lv = level_current(s);
			struct view *v, *last = NULL;
			wl_list_for_each(v, &lv->views, level_link)
				if (v != f && v->impl->app_id(v) && !strcmp(v->impl->app_id(v), f->impl->app_id(f)))
					last = v;
			if (last)
				view_focus(last);
		}
	} else if (!strcmp(a, "focus")) {
		uint32_t id = (uint32_t)strata_parse_int(arg, 0, 0, INT_MAX);
		for (int l = 0; l < s->level_count; l++) {
			struct view *v;
			wl_list_for_each(v, &s->levels[l].views, level_link)
				if (v->id == id) {
					if (output_focused(s) && output_focused(s)->level != l)
						level_go(s, l, true);
					view_focus(v);
					return;
				}
		}
	} else if (!strcmp(a, "level")) level_go(s, strata_parse_int(arg, 1, 1, MAX_LEVELS) - 1, true);
	else if (!strcmp(a, "level-up")) level_go(s, level_current_index(s) - 1, true);
	else if (!strcmp(a, "level-down")) level_go(s, level_current_index(s) + 1, true);
	else if (!strcmp(a, "send")) { if (f) level_send_view(s, f, strata_parse_int(arg, 1, 1, MAX_LEVELS) - 1, false); }
	else if (!strcmp(a, "carry-up")) { if (f) level_send_view(s, f, f->level - 1, true); }
	else if (!strcmp(a, "carry-down")) { if (f) level_send_view(s, f, f->level + 1, true); }
	else if (!strcmp(a, "level-name")) {
		snprintf(level_current(s)->name, sizeof level_current(s)->name, "%s", arg ? arg : "");
		ipc_state_changed(s);
	} else if (!strcmp(a, "lock")) server_spawn(s, strata_config_get(&s->config, "session", "lock", "strata-lock"));
	else if (!strcmp(a, "screenshot")) {
		/* The shell offers the full screenshot tool (Phase 4); these direct
		 * modes work without it. */
		const char *dir = "\"${XDG_PICTURES_DIR:-$HOME/Pictures}/Screenshots\"";
		char cmd[512];
		if (arg && !strcmp(arg, "window") && f)
			snprintf(cmd, sizeof cmd, "mkdir -p %s && grim -g '%d,%d %dx%d' %s/$(date +%%Y-%%m-%%d_%%H-%%M-%%S).png",
				 dir, f->box.x, f->box.y, f->box.width, f->box.height, dir);
		else if (arg && !strcmp(arg, "screen"))
			snprintf(cmd, sizeof cmd, "mkdir -p %s && grim %s/$(date +%%Y-%%m-%%d_%%H-%%M-%%S).png", dir, dir);
		else {
			ipc_send_stratum(s, "screenshot", arg);
			return;
		}
		server_spawn(s, cmd);
	} else if (!strcmp(a, "visual-mode")) {
		static const char *const cycle[] = { "auto", "full", "lite", "still" };
		const char *next = arg;
		if (!next || !strcmp(next, "cycle"))
			next = cycle[(s->config.visual_mode + 1) % 4];
		set_tier_mode(s, next);
	} else if (!strcmp(a, "battery-low")) {
		/* From the shell, which watches the battery. */
		bool low = arg && !strcmp(arg, "on");
		if (low != s->battery_low) {
			s->battery_low = low;
			tier_init(s);
			ipc_state_changed(s);
		}
	} else if (!strcmp(a, "reduce-motion")) {
		s->config.reduce_motion = !s->config.reduce_motion;
		tier_init(s);
	} else if (!strcmp(a, "vt")) {
		if (s->session)
			wlr_session_change_vt(s->session, (unsigned)strata_parse_int(arg, 1, 1, 12));
	} else if (!strcmp(a, "reload")) server_reload(s);
	else if (!strcmp(a, "quit")) wl_display_terminate(s->display);
	else if (!strcmp(a, "sticky-keys"))
		a11y_set_sticky(s, arg ? !strcmp(arg, "on") : !s->a11y.sticky, true);
	else if (!strcmp(a, "slow-keys")) {
		s->a11y.slow = arg ? !strcmp(arg, "on") : !s->a11y.slow;
		ipc_send_stratum(s, "a11y-changed", s->a11y.slow ? "slow-keys on" : "slow-keys off");
	} else if (!strcmp(a, "stats")) {
		/* strata-ctl stats [reset]: tests and strata-bench (stats.c). */
		if (arg && !strcmp(arg, "reset"))
			stats_reset();
		else
			stats_write(s);
	} else if (!strcmp(a, "zoom"))
		LOG(INFO, "the screen magnifier is not available in this release");
	else
		LOG(ERROR, "unknown action '%s'", a);
}
