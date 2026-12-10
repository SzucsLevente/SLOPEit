// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The command lens (DESIGN.md §3.3-3.5): one search line at the top centre of
 * the Focus stratum for apps, windows, files, settings, math, commands, the
 * web, the clipboard, processes and the session. Typed rows with the type
 * tag always in the same column; prefixes or Tab choose a scope; an empty
 * query shows the index (pinned apps, recent files, categories, system).
 */
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "shell.h"

#define INPUT_H 44
#define ROW_H 28
#define FOOT_H 44

static struct {
	bool actions;              /* showing the action list of one row */
	struct lens_row target;
} sub;

bool lens_is_open(void)
{
	return shell->lens_s != NULL;
}

static int max_rows(void)
{
	return shell->compact ? 6 : 8;
}

static int lens_width(void)
{
	int w = shell->out_w > 0 ? shell->out_w : 1366;
	if (shell->compact)
		return w * 9 / 10;
	w = w * 56 / 100;
	return w < 480 ? 480 : w > 760 ? 760 : w;
}

/* Effective scope and query after prefix parsing (DESIGN.md §3.5). */
static enum lens_scope effective(const char **q)
{
	const char *s = shell->lens.query;
	enum lens_scope sc = shell->lens.scope;
	if (sc == SCOPE_ALL && *s) {
		switch (*s) {
		case '=': sc = SCOPE_CALC; s++; break;
		case '>': sc = SCOPE_COMMAND; s++; break;
		case '@': sc = SCOPE_WINDOWS; s++; break;
		case '#': sc = SCOPE_SETTINGS; s++; break;
		case '/': case '~': sc = SCOPE_FILES; break;
		}
		while (*s == ' ')
			s++;
	}
	*q = s;
	return sc;
}

static void action_rows(const struct lens_row *t)
{
	struct lens_row *r = shell->lens.rows;
	int n = 0;
#define ACT(tag_, text_, arg_) do { r[n] = (struct lens_row){ .kind = ROW_ACTION }; \
	g_strlcpy(r[n].tag, tag_, sizeof r[n].tag); g_strlcpy(r[n].text, text_, sizeof r[n].text); \
	g_strlcpy(r[n].arg, arg_, sizeof r[n].arg); snprintf(r[n].hint, sizeof r[n].hint, "⏎"); n++; } while (0)
	char a[1100];
	switch (t->kind) {
	case ROW_APP:
		snprintf(a, sizeof a, "app\t%s", t->arg); ACT("OPEN", "Open", a);
		snprintf(a, sizeof a, "app-level\t%s", t->arg); ACT("OPEN", "Open on a new level", a);
		break;
	case ROW_FILE:
	case ROW_DIR:
		snprintf(a, sizeof a, "open\t%s", t->arg); ACT("OPEN", "Open", a);
		snprintf(a, sizeof a, "folder\t%s", t->arg); ACT("DIR", "Show in folder", a);
		snprintf(a, sizeof a, "copy\t%s", t->arg); ACT("COPY", "Copy the path", a);
		break;
	case ROW_WINDOW:
		snprintf(a, sizeof a, "focus\t%s", t->arg); ACT("GO", "Go to the window", a);
		snprintf(a, sizeof a, "close\t%s", t->arg); ACT("CLOSE", "Close it", a);
		for (int l = 1; l <= shell->nlevels + 1 && l <= MAX_LEVELS; l++) {
			char txt[64];
			snprintf(txt, sizeof txt, "Move to level %d", l);
			snprintf(a, sizeof a, "send%d\t%s", l, t->arg);
			ACT("MOVE", txt, a);
		}
		break;
	case ROW_PROC:
		snprintf(a, sizeof a, "term\t%s", t->arg); ACT("STOP", "Stop (SIGTERM)", a);
		snprintf(a, sizeof a, "kill\t%s", t->arg); ACT("KILL", "Kill (SIGKILL)", a);
		break;
	default:
		snprintf(a, sizeof a, "copy\t%s", t->arg); ACT("COPY", "Copy", a);
		break;
	}
#undef ACT
	shell->lens.nrows = n;
}

static int content_height(void)
{
	int rows = shell->lens.nrows < max_rows() ? shell->lens.nrows : max_rows();
	if (rows < 1)
		rows = 1;
	return INPUT_H + 1 + rows * ROW_H + 8 + FOOT_H;
}

static void resize(void)
{
	if (!shell->lens_s)
		return;
	int h = content_height(), w = lens_width();
	if (shell->lens_s->configured && shell->lens_s->width == w && shell->lens_s->height == h)
		return;
	int mt = shell->out_h > 0 ? shell->out_h * 12 / 100 : 92;
	sui_layer_set(shell->lens_s, 1, w, h, 0, mt, 0, 0, 0, 1);
	sui_surface_commit_initial(shell->lens_s);
}

void lens_refresh(void)
{
	if (!shell->lens_s)
		return;
	if (sub.actions) {
		action_rows(&sub.target);
	} else {
		const char *q;
		enum lens_scope sc = effective(&q);
		if (shell->lens.scope == SCOPE_ALL && !strcmp(shell->lens.query, "?")) {
			lens_close();
			help_toggle();
			return;
		}
		lens_collect(q, sc, shell->lens.rows, &shell->lens.nrows, LENS_MAX_ROWS);
		if (sc == SCOPE_FILES || (sc == SCOPE_ALL && strlen(q) >= 3))
			locate_start(q);
	}
	if (shell->lens.sel >= shell->lens.nrows)
		shell->lens.sel = shell->lens.nrows ? shell->lens.nrows - 1 : 0;
	if (shell->lens.sel < shell->lens.first)
		shell->lens.first = shell->lens.sel;
	if (shell->lens.sel >= shell->lens.first + max_rows())
		shell->lens.first = shell->lens.sel - max_rows() + 1;
	resize();
	sui_surface_redraw(shell->lens_s);
}

void lens_files_ready(void)
{
	if (shell->lens_s && !sub.actions)
		lens_refresh();
}

/* --------------------------------------------------------------- drawing */

static const char *footer_line(int i, enum lens_scope sc)
{
	if (sub.actions)
		return i == 0 ? "↑↓ select   ⏎ run   ← back   esc close" : "";
	if (i == 0) {
		switch (sc) {
		case SCOPE_PROC: return "⏎ stop   ⇧⏎ kill   → more   esc close";
		case SCOPE_CALC: return "the result updates as you type · ⏎ copies it · Ctrl+C too";
		case SCOPE_COMMAND: return "⏎ run   ⇧⏎ run in a terminal   esc close";
		default: return "↑↓ select   ⏎ run   ⇧⏎ alt action   → more   ⇥ scope";
		}
	}
	return "= math   > command   / files   @ windows   # settings   ? help";
}

/* App rows show the program's icon; window rows the icon of the app whose
 * desktop id matches the window's app_id (true for most programs). */
static const char *row_icon(const struct lens_row *r)
{
	if (r->kind == ROW_APP)
		return icons_for_app(r->arg);
	if (r->kind == ROW_WINDOW) {
		uint32_t id = (uint32_t)strtoul(r->arg, NULL, 10);
		for (int i = 0; i < shell->nwindows; i++)
			if (shell->windows[i].id == id) {
				const char *ic = icons_for_app(shell->windows[i].app_id);
				return ic ? ic : shell->windows[i].app_id; /* app_id is often the icon name too */
			}
	}
	return NULL;
}

static void draw(struct sui_surface *s, struct sd_canvas *c)
{
	(void)s;
	int W = c->width, H = c->height, cut = scaled(c, shell->theme.chamfer);
	sd_clear(c);
	double t = shell->lens.open_t;
	if (t < 1.0) {
		/* Opening: the input line widens from the centre (DESIGN.md §6). */
		int lw = (int)(W * t);
		if (t < 0.6) {
			sd_fill(c, col(STRATA_COLOR_ACCENT), (W - lw) / 2, scaled(c, INPUT_H) - scaled(c, 2), lw, scaled(c, 2));
			return;
		}
	}
	sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), 0, 0, W, H, cut);
	sd_chamfer_outline(c, col(STRATA_COLOR_LINE), 0, 0, W, H, cut, c->scale);
	struct fcft_font *big = font_lens(c), *ui = font_ui(c), *mono = font_label(c);
	int pad = scaled(c, 14), ih = scaled(c, INPUT_H);
	double is = 16 * c->scale;
	sd_icon(c, SD_ICON_LENS, pad, (ih - is) / 2, is, 1.5 * c->scale, col(STRATA_COLOR_ACCENT), 0);
	int tx = pad + (int)is + scaled(c, 12);
	const char *q;
	enum lens_scope sc = effective(&q);
	const char *sname = sub.actions ? "ACTIONS" : scope_name(sc);
	char right[40];
	snprintf(right, sizeof right, "%s  ⇥", sname);
	int rw = sd_text_width(mono, right);
	sd_text(c, mono, W - pad - rw, sd_baseline(mono, 0, ih), col(STRATA_COLOR_MUTED), right, rw);
	int maxq = W - tx - rw - scaled(c, 2 * 14);
	int base = sd_baseline(big, 0, ih);
	if (shell->lens.query[0]) {
		char before[256];
		snprintf(before, sizeof before, "%.*s", (int)shell->lens.cursor, shell->lens.query);
		sd_text(c, big, tx, base, col(STRATA_COLOR_TEXT), shell->lens.query, maxq);
		int cx = tx + sd_text_width(big, before);
		if (cx < tx + maxq)
			sd_fill(c, col(STRATA_COLOR_ACCENT), cx + scaled(c, 1), base - (big ? big->ascent : 12),
				scaled(c, 2), big ? big->ascent + big->descent : 16);
	} else {
		sd_fill(c, col(STRATA_COLOR_ACCENT), tx, base - (big ? big->ascent : 12), scaled(c, 2),
			big ? big->ascent + big->descent : 16);
		const char *ph = sc == SCOPE_CALC ? "type a calculation or a conversion"
			: sc == SCOPE_COMMAND ? "type a command"
			: sc == SCOPE_PROC ? "type to filter your programs"
			: "type: app, file, window, setting, 2+2 …";
		sd_text(c, big, tx + scaled(c, 6), base, col(STRATA_COLOR_FAINT), ph, maxq);
	}
	sd_fill(c, col(STRATA_COLOR_LINE), 0, ih, W, c->scale);

	int y = ih + scaled(c, 1), rh = scaled(c, ROW_H);
	int tagw = sd_text_width(mono, "SESSION") + scaled(c, 10), subx = W * 55 / 100;
	int last = shell->lens.first + max_rows();
	if (last > shell->lens.nrows)
		last = shell->lens.nrows;
	/* Reserve an icon column only when a visible row has an icon, so text
	 * stays aligned within one result list. */
	int isz = scaled(c, ICON_PX), icol = 0;
	for (int i = shell->lens.first; i < last; i++)
		if (icons_has(row_icon(&shell->lens.rows[i])))
			icol = isz + scaled(c, 8);
	for (int i = shell->lens.first; i < last; i++) {
		const struct lens_row *r = &shell->lens.rows[i];
		bool sel = i == shell->lens.sel;
		if (sel)
			draw_row_select(c, scaled(c, 1), y, W - scaled(c, 2), rh);
		uint32_t tagc = r->kind == ROW_CALC ? col(STRATA_COLOR_ACCENT) : col(STRATA_COLOR_MUTED);
		sd_text(c, mono, pad, sd_baseline(mono, y, rh), tagc, r->tag, tagw - scaled(c, 4));
		if (icol)
			icons_draw(c, row_icon(r), pad + tagw, y + (rh - isz) / 2, isz);
		int maintw = (r->sub[0] ? subx : W - scaled(c, 90)) - pad - tagw - icol - scaled(c, 8);
		uint32_t mainc = r->kind == ROW_NOTICE ? col(STRATA_COLOR_MUTED) : col(STRATA_COLOR_TEXT);
		sd_text(c, r->kind == ROW_CALC ? big : ui, pad + tagw + icol, sd_baseline(r->kind == ROW_CALC ? big : ui, y, rh),
			mainc, r->text, maintw);
		if (r->sub[0])
			sd_text(c, ui, subx, sd_baseline(ui, y, rh), col(STRATA_COLOR_MUTED), r->sub,
				W - subx - scaled(c, 84));
		if (sel && r->hint[0])
			sd_text_right(c, mono, W - pad, sd_baseline(mono, y, rh), col(STRATA_COLOR_FAINT), r->hint, scaled(c, 80));
		y += rh;
	}
	if (!shell->lens.nrows) {
		sd_text(c, ui, pad + tagw, sd_baseline(ui, y, rh), col(STRATA_COLOR_FAINT), "nothing found", W);
		y += rh;
	}
	y += scaled(c, 4);
	sd_fill(c, col(STRATA_COLOR_LINE), 0, y, W, c->scale);
	y += scaled(c, 4);
	for (int i = 0; i < 2; i++)
		sd_text(c, mono, pad, sd_baseline(mono, y + i * scaled(c, 18), scaled(c, 18)), col(STRATA_COLOR_FAINT),
			footer_line(i, sc), W - 2 * pad);
}

/* ------------------------------------------------------------ activation */

static void copy_text(const char *text)
{
	char *q = g_shell_quote(text);
	char *cmd = g_strdup_printf("printf %%s %s | wl-copy", q);
	shell_exec(cmd);
	g_free(cmd);
	g_free(q);
}

static void open_path(const char *path, bool folder)
{
	char *p = folder ? g_path_get_dirname(path) : g_strdup(path);
	char *q = g_shell_quote(p);
	char *cmd = g_strdup_printf("xdg-open %s", q);
	shell_exec(cmd);
	g_free(cmd);
	g_free(q);
	g_free(p);
}

static void run_app(const char *id, bool new_level)
{
	for (int i = 0; i < shell->napps; i++) {
		struct app_entry *a = &shell->apps[i];
		if (strcmp(a->id, id))
			continue;
		if (new_level) {
			char n[16];
			snprintf(n, sizeof n, "%d", shell->nlevels + 1 > MAX_LEVELS ? MAX_LEVELS : shell->nlevels + 1);
			shell_action("level", n);
		}
		if (a->terminal) {
			char *cmd = g_strdup_printf("foot -- sh -c %s", a->exec);
			shell_exec(cmd);
			g_free(cmd);
		} else
			shell_exec(a->exec);
		frecency_bump(ROW_APP, id);
		return;
	}
}

static void activate(struct lens_row *r, bool alt)
{
	char cmd[2048];
	switch (r->kind) {
	case ROW_APP:
		run_app(r->arg, alt);
		break;
	case ROW_WINDOW:
		shell_action(alt ? "focus" : "focus", r->arg);
		if (alt)
			shell_action("close", NULL);
		break;
	case ROW_FILE:
	case ROW_DIR:
		frecency_bump(r->kind, r->arg);
		open_path(r->arg, alt);
		break;
	case ROW_SETTING:
		frecency_bump(ROW_SETTING, r->arg);
		if (r->arg[0] == '!') {
			shell_action(r->arg + 1, NULL); /* a direct toggle */
		} else {
			char *prog = g_find_program_in_path("strata-settings");
			if (prog) {
				snprintf(cmd, sizeof cmd, "strata-settings --page %s", r->arg);
				shell_exec(cmd);
			} else
				notify_local("Settings", "Settings is not installed",
					     "Install the strata-settings package.", 1);
			g_free(prog);
		}
		break;
	case ROW_COMMAND:
		if (alt) {
			char *q = g_shell_quote(r->arg);
			snprintf(cmd, sizeof cmd, "foot -H -- sh -c %s", q);
			g_free(q);
			shell_exec(cmd);
		} else
			shell_exec(r->arg);
		break;
	case ROW_CALC:
	case ROW_CLIP:
		copy_text(r->arg);
		break;
	case ROW_WEB:
		open_path(r->arg, false);
		break;
	case ROW_PROC:
		kill((pid_t)atoi(r->arg), alt ? SIGKILL : SIGTERM);
		break;
	case ROW_SESSION:
		power_action(r->arg);
		break;
	case ROW_SHOT:
	case ROW_DISPLAY:
		shell_exec(r->arg);
		break;
	case ROW_CATEGORY:
		/* "@" lists windows, "proc:" opens the task monitor, "cat:X" lists a category. */
		if (!strcmp(r->arg, "proc:")) {
			shell->lens.query[0] = '\0';
			shell->lens.scope = SCOPE_PROC;
		} else {
			g_strlcpy(shell->lens.query, r->arg, sizeof shell->lens.query);
			shell->lens.scope = r->arg[0] == '@' ? SCOPE_ALL : SCOPE_APPS;
		}
		shell->lens.cursor = strlen(shell->lens.query);
		shell->lens.sel = shell->lens.first = 0;
		lens_refresh();
		return;
	case ROW_ACTION: {
		char *tab = strchr(r->arg, '\t');
		if (!tab)
			break;
		*tab = '\0';
		const char *what = r->arg, *v = tab + 1;
		if (!strcmp(what, "app")) run_app(v, false);
		else if (!strcmp(what, "app-level")) run_app(v, true);
		else if (!strcmp(what, "open")) open_path(v, false);
		else if (!strcmp(what, "folder")) open_path(v, true);
		else if (!strcmp(what, "copy")) copy_text(v);
		else if (!strcmp(what, "focus")) shell_action("focus", v);
		else if (!strcmp(what, "close")) { shell_action("focus", v); shell_action("close", NULL); }
		else if (!strncmp(what, "send", 4)) { shell_action("focus", v); shell_action("send", what + 4); }
		else if (!strcmp(what, "term")) kill((pid_t)atoi(v), SIGTERM);
		else if (!strcmp(what, "kill")) kill((pid_t)atoi(v), SIGKILL);
		break;
	}
	case ROW_NOTICE:
		return;
	}
	lens_close();
}

/* ------------------------------------------------------------------ keys */

static void insert(const char *text)
{
	size_t len = strlen(shell->lens.query), tl = strlen(text);
	if (len + tl >= sizeof shell->lens.query - 1)
		return;
	memmove(shell->lens.query + shell->lens.cursor + tl, shell->lens.query + shell->lens.cursor,
		len - shell->lens.cursor + 1);
	memcpy(shell->lens.query + shell->lens.cursor, text, tl);
	shell->lens.cursor += tl;
}

static void erase(bool forward)
{
	size_t len = strlen(shell->lens.query), c = shell->lens.cursor;
	if (forward) {
		if (c >= len) return;
		size_t e = c + 1;
		while (e < len && (shell->lens.query[e] & 0xc0) == 0x80) e++;
		memmove(shell->lens.query + c, shell->lens.query + e, len - e + 1);
	} else {
		if (!c) return;
		size_t b = c - 1;
		while (b && (shell->lens.query[b] & 0xc0) == 0x80) b--;
		memmove(shell->lens.query + b, shell->lens.query + c, len - c + 1);
		shell->lens.cursor = b;
	}
}

static void move_sel(int d)
{
	int n = shell->lens.nrows;
	if (!n)
		return;
	shell->lens.sel = (shell->lens.sel + d + n) % n;
}

static void key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s;
	bool ctrl = mods & SUI_CTRL, shift = mods & SUI_SHIFT, alt = mods & SUI_ALT;
	size_t len = strlen(shell->lens.query);
	if (sym == XKB_KEY_Escape) {
		if (sub.actions) { sub.actions = false; lens_refresh(); return; }
		if (len) { shell->lens.query[0] = '\0'; shell->lens.cursor = 0; shell->lens.sel = shell->lens.first = 0; lens_refresh(); return; }
		lens_close();
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (shell->lens.nrows)
			activate(&shell->lens.rows[shell->lens.sel], shift);
		return;
	}
	if (alt && sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
		int i = shell->lens.first + (int)(sym - XKB_KEY_1);
		if (i < shell->lens.nrows)
			activate(&shell->lens.rows[i], false);
		return;
	}
	if (sym == XKB_KEY_Down || (ctrl && sym == XKB_KEY_n)) move_sel(1);
	else if (sym == XKB_KEY_Up || (ctrl && sym == XKB_KEY_p)) move_sel(-1);
	else if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
		/* The everyday scopes; PROC, SESSION, SHOT and DISPLAY open from shortcuts. */
		int d = (shift || sym == XKB_KEY_ISO_Left_Tab) ? -1 : 1;
		int sc = (int)shell->lens.scope;
		sc = sc > SCOPE_CLIP ? SCOPE_ALL : (sc + d + SCOPE_PROC) % SCOPE_PROC;
		shell->lens.scope = (enum lens_scope)sc;
		shell->lens.sel = shell->lens.first = 0;
		sub.actions = false;
	} else if (sym == XKB_KEY_Right) {
		if (shell->lens.cursor < len) {
			shell->lens.cursor++;
			while (shell->lens.cursor < len && (shell->lens.query[shell->lens.cursor] & 0xc0) == 0x80)
				shell->lens.cursor++;
		} else if (!sub.actions && shell->lens.nrows && shell->lens.rows[shell->lens.sel].kind != ROW_NOTICE) {
			sub.target = shell->lens.rows[shell->lens.sel];
			sub.actions = true;
			shell->lens.sel = shell->lens.first = 0;
		}
	} else if (sym == XKB_KEY_Left) {
		if (sub.actions) { sub.actions = false; }
		else if (shell->lens.cursor) {
			shell->lens.cursor--;
			while (shell->lens.cursor && (shell->lens.query[shell->lens.cursor] & 0xc0) == 0x80)
				shell->lens.cursor--;
		}
	} else if (sym == XKB_KEY_Home) shell->lens.cursor = 0;
	else if (sym == XKB_KEY_End) shell->lens.cursor = len;
	else if (ctrl && sym == XKB_KEY_BackSpace) { shell->lens.query[0] = '\0'; shell->lens.cursor = 0; }
	else if (sym == XKB_KEY_BackSpace) erase(false);
	else if (sym == XKB_KEY_Delete) erase(true);
	else if (ctrl && sym == XKB_KEY_c) {
		if (shell->lens.nrows)
			copy_text(shell->lens.rows[shell->lens.sel].arg);
		return;
	} else if (*utf8 && !ctrl) {
		sub.actions = false;
		insert(utf8);
		shell->lens.sel = shell->lens.first = 0;
	} else
		return;
	lens_refresh();
}

static void pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t b, double sc)
{
	(void)s; (void)x;
	if (ev == SUI_PTR_SCROLL) {
		move_sel(sc > 0 ? 1 : -1);
		lens_refresh();
		return;
	}
	if (ev != SUI_PTR_PRESS || b != BTN_LEFT)
		return;
	int row = (int)((y - INPUT_H - 1) / ROW_H);
	if (y > INPUT_H && row >= 0 && shell->lens.first + row < shell->lens.nrows) {
		shell->lens.sel = shell->lens.first + row;
		activate(&shell->lens.rows[shell->lens.sel], false);
	}
}

static void frame(struct sui_surface *s, uint32_t time)
{
	if (!shell->lens.anim_start)
		shell->lens.anim_start = time ? time : 1;
	int dur = shell->theme.motion.lens_open * (shell->tier == 1 ? 6 : 10) / 10;
	double t = dur > 0 ? (double)(time - shell->lens.anim_start) / dur : 1.0;
	if (t >= 1.0) {
		t = 1.0;
		sui_surface_animate(s, false);
	}
	shell->lens.open_t = t;
}

static void closed(struct sui_surface *s)
{
	(void)s;
	lens_close();
}

static const struct sui_surface_impl impl = {
	.draw = draw, .key = key, .pointer = pointer, .frame = frame, .closed = closed,
};

void lens_open(enum lens_scope scope, const char *query)
{
	context_close();
	system_close();
	sub.actions = false;
	shell->lens.scope = scope;
	g_strlcpy(shell->lens.query, query ? query : "", sizeof shell->lens.query);
	shell->lens.cursor = strlen(shell->lens.query);
	shell->lens.sel = shell->lens.first = 0;
	if (!shell->lens_s) {
		shell->lens_s = sui_layer_new(shell->app, NULL, 3, "strata-lens", &impl, NULL);
		if (!shell->lens_s)
			return;
		bool still = shell->tier >= 2 || shell->cfg.reduce_motion;
		shell->lens.open_t = still ? 1.0 : 0.0;
		shell->lens.anim_start = 0;
		if (!still)
			shell->lens_s->animating = true; /* frames start after the first configure */
	}
	lens_refresh();
	spine_update();
}

void lens_close(void)
{
	if (!shell->lens_s)
		return;
	if (shell->lens.locate_pid)
		kill(shell->lens.locate_pid, SIGTERM);
	sui_surface_destroy(shell->lens_s);
	shell->lens_s = NULL;
	sub.actions = false;
	spine_update();
}
