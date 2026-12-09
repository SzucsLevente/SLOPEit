// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The Context stratum (windows of this level, levels, related files,
 * clipboard; also the Alt+Tab list) and the System stratum (network, sound,
 * brightness, Do Not Disturb, visual mode, notifications, battery, date,
 * power). Both grow out of the Spine (DESIGN.md §3.6-3.7); the compositor
 * animates the slide.
 */
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "shell.h"

#define ROW 24

static int panel_width(int normal)
{
	int w = shell->compact ? normal - 60 : normal;
	return (int)(w * (shell->cfg.text_scale > 1 ? shell->cfg.text_scale : 1));
}

static void card(struct sd_canvas *c)
{
	int cut = scaled(c, shell->theme.chamfer);
	sd_clear(c);
	sd_chamfer_fill(c, col(STRATA_COLOR_RAISE), 0, 0, c->width, c->height, cut);
	sd_chamfer_outline(c, col(STRATA_COLOR_LINE), 0, 0, c->width, c->height, cut, c->scale);
}

static void hline(struct sd_canvas *c, int y)
{
	sd_fill(c, col(STRATA_COLOR_LINE), 0, scaled(c, y), c->width, c->scale);
}

static void resize(struct sui_surface *s, uint32_t anchor, int w, int h, int mt, int mb, int keyboard)
{
	if (h > shell->out_h - 16 && shell->out_h > 0)
		h = shell->out_h - 16;
	if (s->configured && s->width == w && s->height == h)
		return;
	sui_layer_set(s, anchor, w, h, 0, mt, 0, mb, 0, keyboard);
	sui_surface_commit_initial(s);
}

/* ==================================================================== context */

enum citem_kind { CI_WINDOW, CI_LEVEL, CI_FILE, CI_CLIP, CI_LABEL, CI_SEP };

struct citem {
	enum citem_kind kind;
	uint32_t id;
	int level;
	char a[160], b[160];
	char arg[1024];
};

static struct citem citems[96];
static int nci;

static void ci_add(enum citem_kind k, uint32_t id, int level, const char *a, const char *b, const char *arg)
{
	if (nci >= (int)(sizeof citems / sizeof citems[0]))
		return;
	struct citem *it = &citems[nci++];
	*it = (struct citem){ .kind = k, .id = id, .level = level };
	g_strlcpy(it->a, a ? a : "", sizeof it->a);
	g_strlcpy(it->b, b ? b : "", sizeof it->b);
	g_strlcpy(it->arg, arg ? arg : "", sizeof it->arg);
}

static bool ci_selectable(const struct citem *it)
{
	return it->kind != CI_LABEL && it->kind != CI_SEP;
}

static void window_row(const struct sh_window *w)
{
	const char *name = w->app_id[0] ? w->app_id : "window";
	char a[160];
	snprintf(a, sizeof a, "%d·%d  %s", w->level, w->position, name);
	ci_add(CI_WINDOW, w->id, w->level, a, w->title, NULL);
}

static void build_context(void)
{
	nci = 0;
	char label[96];
	const struct sh_level *cur = NULL;
	for (int i = 0; i < shell->nlevels; i++)
		if (shell->levels[i].index == shell->current_level)
			cur = &shell->levels[i];
	if (shell->ctx.switching) {
		ci_add(CI_LABEL, 0, 0, "SWITCH WINDOW", "release Alt", NULL);
		for (int pass = 0; pass < 2; pass++)
			for (int i = 0; i < shell->nwindows; i++)
				if ((shell->windows[i].level == shell->current_level) == (pass == 0))
					window_row(&shell->windows[i]);
		return;
	}
	if (cur && cur->name[0])
		snprintf(label, sizeof label, "WINDOWS · LEVEL %d “%s”", cur->index, cur->name);
	else
		snprintf(label, sizeof label, "WINDOWS · LEVEL %d", shell->current_level);
	ci_add(CI_LABEL, 0, 0, label, NULL, NULL);
	int n = 0;
	for (int i = 0; i < shell->nwindows; i++)
		if (shell->windows[i].level == shell->current_level) {
			window_row(&shell->windows[i]);
			n++;
		}
	if (!n)
		ci_add(CI_LABEL, 0, 0, "  no windows on this level", NULL, NULL);
	ci_add(CI_SEP, 0, 0, NULL, NULL, NULL);
	ci_add(CI_LABEL, 0, 0, "LEVELS", "F2 rename", NULL);
	for (int i = 0; i < shell->nlevels; i++) {
		const struct sh_level *l = &shell->levels[i];
		char a[96], b[48];
		bool c = l->index == shell->current_level;
		snprintf(a, sizeof a, "%s %d  %s", c ? "▸" : " ", l->index,
			 shell->ctx.renaming && c ? shell->ctx.rename : l->name[0] ? l->name : "—");
		snprintf(b, sizeof b, "%d window%s", l->windows, l->windows == 1 ? "" : "s");
		ci_add(CI_LEVEL, 0, l->index, a, l->windows ? b : "empty", NULL);
	}
	struct lens_row rec[3];
	int nrec = 0;
	recent_files(rec, &nrec, 3);
	if (nrec) {
		ci_add(CI_SEP, 0, 0, NULL, NULL, NULL);
		ci_add(CI_LABEL, 0, 0, "RELATED · RECENT FILES", NULL, NULL);
		for (int i = 0; i < nrec; i++)
			ci_add(CI_FILE, 0, 0, rec[i].text, rec[i].sub, rec[i].arg);
	}
	if (shell->nclip) {
		ci_add(CI_SEP, 0, 0, NULL, NULL, NULL);
		ci_add(CI_LABEL, 0, 0, "CLIPBOARD", "Super+V", NULL);
		char a[160];
		snprintf(a, sizeof a, "“%.120s”", shell->clip[0]);
		for (char *p = a; *p; p++)
			if (*p == '\n' || *p == '\t') *p = ' ';
		ci_add(CI_CLIP, 0, 0, a, NULL, shell->clip[0]);
	}
}

static int ci_height(const struct citem *it)
{
	return it->kind == CI_SEP ? 9 : it->kind == CI_LABEL ? 24 : ROW;
}

static void context_draw(struct sui_surface *s, struct sd_canvas *c)
{
	(void)s;
	card(c);
	struct fcft_font *ui = font_ui(c), *mono = font_label(c);
	int pad = shell->theme.panel_padding;
	int W = c->width, y = 6;
	for (int i = 0; i < nci; i++) {
		struct citem *it = &citems[i];
		int h = ci_height(it);
		if (it->kind == CI_SEP) {
			hline(c, y + h / 2);
		} else if (it->kind == CI_LABEL) {
			draw_section(c, scaled(c, pad), scaled(c, y), W - scaled(c, 2 * pad), it->a, it->b[0] ? it->b : NULL);
		} else {
			bool sel = shell->ctx.switching ? it->id == shell->ctx.selected_id : i == shell->ctx.sel;
			if (sel)
				draw_row_select(c, scaled(c, 1), scaled(c, y), W - scaled(c, 2), scaled(c, h));
			bool focused = it->kind == CI_WINDOW && it->id == shell->focused_id;
			uint32_t ta = it->kind == CI_WINDOW ? (focused ? col(STRATA_COLOR_ACCENT) : col(STRATA_COLOR_MUTED))
							      : col(STRATA_COLOR_TEXT);
			int b = sd_baseline(ui, scaled(c, y), scaled(c, h));
			if (it->kind == CI_WINDOW) {
				int aw = sd_text(c, mono, scaled(c, pad), sd_baseline(mono, scaled(c, y), scaled(c, h)), ta,
						 it->a, (W - scaled(c, 2 * pad)) / 2);
				sd_text(c, ui, scaled(c, pad) + aw + scaled(c, 10), b, col(STRATA_COLOR_TEXT), it->b,
					W - scaled(c, 2 * pad) - aw - scaled(c, 10));
			} else {
				int aw = sd_text(c, it->kind == CI_LEVEL ? mono : ui, scaled(c, pad), it->kind == CI_LEVEL
						 ? sd_baseline(mono, scaled(c, y), scaled(c, h)) : b, ta, it->a, W * 2 / 3);
				(void)aw;
				sd_text_right(c, mono, W - scaled(c, pad), sd_baseline(mono, scaled(c, y), scaled(c, h)),
					      col(STRATA_COLOR_MUTED), it->b, W / 3);
			}
		}
		y += h;
	}
	hline(c, y + 3);
	const char *hint = shell->ctx.switching ? "Tab next · ⇧Tab back · Esc cancel"
			 : shell->ctx.renaming ? "type a name · ⏎ save · esc cancel"
			 : "↑↓ ⏎ focus · Del close · ⇧N send · esc";
	sd_text(c, mono, scaled(c, pad), sd_baseline(mono, scaled(c, y + 6), scaled(c, 22)), col(STRATA_COLOR_FAINT), hint,
		W - scaled(c, 2 * pad));
}

static int context_content_height(void)
{
	int h = 6;
	for (int i = 0; i < nci; i++)
		h += ci_height(&citems[i]);
	return h + 34;
}

static void ci_move(int dir)
{
	int i = shell->ctx.sel;
	for (int step = 0; step < nci; step++) {
		i = (i + dir + nci) % nci;
		if (ci_selectable(&citems[i])) {
			shell->ctx.sel = i;
			return;
		}
	}
}

static void ci_activate(const struct citem *it)
{
	char n[16];
	switch (it->kind) {
	case CI_WINDOW:
		snprintf(n, sizeof n, "%u", it->id);
		shell_action("focus", n);
		break;
	case CI_LEVEL:
		snprintf(n, sizeof n, "%d", it->level);
		shell_action("level", n);
		break;
	case CI_FILE: {
		char *q = g_shell_quote(it->arg);
		char cmd[1200];
		snprintf(cmd, sizeof cmd, "xdg-open %s", q);
		g_free(q);
		shell_exec(cmd);
		break;
	}
	case CI_CLIP: {
		char *q = g_shell_quote(it->arg);
		char cmd[1200];
		snprintf(cmd, sizeof cmd, "printf %%s %s | wl-copy", q);
		g_free(q);
		shell_exec(cmd);
		break;
	}
	default:
		break;
	}
}

static void context_key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s;
	if (shell->ctx.renaming) {
		size_t len = strlen(shell->ctx.rename);
		if (sym == XKB_KEY_Escape)
			shell->ctx.renaming = false;
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			const struct citem *it = &citems[shell->ctx.sel];
			if (it->kind == CI_LEVEL && it->level != shell->current_level) {
				char n[8];
				snprintf(n, sizeof n, "%d", it->level);
				shell_action("level", n);
			}
			shell_action("level-name", shell->ctx.rename);
			shell->ctx.renaming = false;
		} else if (sym == XKB_KEY_BackSpace && len) {
			do len--; while (len && (shell->ctx.rename[len] & 0xc0) == 0x80);
			shell->ctx.rename[len] = '\0';
		} else if (*utf8 && len + strlen(utf8) < sizeof shell->ctx.rename - 1)
			strcat(shell->ctx.rename, utf8);
		context_update();
		return;
	}
	if (sym == XKB_KEY_Escape) {
		context_close();
		return;
	}
	if (sym == XKB_KEY_Down) ci_move(1);
	else if (sym == XKB_KEY_Up) ci_move(-1);
	else if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
		/* Jump to the first selectable row of the next section. */
		int dir = (mods & SUI_SHIFT) || sym == XKB_KEY_ISO_Left_Tab ? -1 : 1;
		int i = shell->ctx.sel;
		for (int step = 0; step < nci; step++) {
			i = (i + dir + nci) % nci;
			if (ci_selectable(&citems[i]) && i > 0 && !ci_selectable(&citems[i - 1])) {
				shell->ctx.sel = i;
				break;
			}
		}
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		ci_activate(&citems[shell->ctx.sel]);
		context_close();
		return;
	} else if (sym == XKB_KEY_Delete && citems[shell->ctx.sel].kind == CI_WINDOW) {
		char n[16];
		snprintf(n, sizeof n, "%u", citems[shell->ctx.sel].id);
		shell_action("focus", n);
		shell_action("close", NULL);
	} else if (sym == XKB_KEY_F2 && citems[shell->ctx.sel].kind == CI_LEVEL) {
		shell->ctx.renaming = true;
		shell->ctx.rename[0] = '\0';
	} else if ((mods & SUI_SHIFT) && citems[shell->ctx.sel].kind == CI_WINDOW) {
		/* Shift+1..9 sends the selected window to that level. Use the
		 * keysym of the digit row whatever the layout gives with Shift. */
		static const xkb_keysym_t shifted[] = { XKB_KEY_exclam, XKB_KEY_at, XKB_KEY_numbersign,
			XKB_KEY_dollar, XKB_KEY_percent, XKB_KEY_asciicircum, XKB_KEY_ampersand,
			XKB_KEY_asterisk, XKB_KEY_parenleft };
		for (int d = 0; d < 9; d++)
			if (sym == shifted[d] || sym == (xkb_keysym_t)(XKB_KEY_1 + d)) {
				char n[16];
				snprintf(n, sizeof n, "%u", citems[shell->ctx.sel].id);
				shell_action("focus", n);
				snprintf(n, sizeof n, "%d", d + 1);
				shell_action("send", n);
			}
	}
	context_update();
}

static void context_pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t b, double sc)
{
	(void)s; (void)x; (void)sc;
	if (ev != SUI_PTR_PRESS || b != BTN_LEFT)
		return;
	int yy = 6;
	for (int i = 0; i < nci; i++) {
		int h = ci_height(&citems[i]);
		if (y >= yy && y < yy + h && ci_selectable(&citems[i])) {
			ci_activate(&citems[i]);
			context_close();
			return;
		}
		yy += h;
	}
}

static void context_closed(struct sui_surface *s)
{
	(void)s;
	context_close();
}

static const struct sui_surface_impl context_impl = {
	.draw = context_draw, .key = context_key, .pointer = context_pointer, .closed = context_closed,
};

static int context_margin_top(void)
{
	int lw = shell->compact ? shell->theme.spine_compact : shell->theme.spine;
	return lw + 1; /* level with the ◧ readout it grows out of */
}

void context_toggle(bool switching)
{
	if (shell->context && !switching && !shell->ctx.switching) {
		context_close();
		return;
	}
	system_close();
	lens_close();
	shell->ctx.switching = switching;
	shell->ctx.renaming = false;
	build_context();
	shell->ctx.sel = 0;
	ci_move(1);
	/* Select the focused window first. */
	for (int i = 0; i < nci; i++)
		if (citems[i].kind == CI_WINDOW && citems[i].id == shell->focused_id)
			shell->ctx.sel = i;
	if (!shell->context) {
		shell->context = sui_layer_new(shell->app, shell->primary, 3, "strata-context", &context_impl, NULL);
		if (!shell->context)
			return;
	}
	resize(shell->context, 1 | 4, panel_width(300), context_content_height(), context_margin_top(), 0,
	       switching ? 0 : 1);
	spine_update();
}

void context_close(void)
{
	if (!shell->context)
		return;
	sui_surface_destroy(shell->context);
	shell->context = NULL;
	shell->ctx.switching = false;
	spine_update();
}

void context_update(void)
{
	if (!shell->context)
		return;
	build_context();
	if (shell->ctx.sel >= nci || !ci_selectable(&citems[shell->ctx.sel]))
		ci_move(1);
	resize(shell->context, 1 | 4, panel_width(300), context_content_height(), context_margin_top(), 0,
	       shell->ctx.switching ? 0 : 1);
	sui_surface_redraw(shell->context);
}

/* ===================================================================== system */

enum sitem_kind {
	SI_LABEL, SI_SEP, SI_WIFI, SI_AP, SI_SOUND, SI_BRIGHT, SI_DND, SI_TIER, SI_NOTE, SI_CLEAR,
	SI_INFO, SI_CALENDAR, SI_POWER, SI_BT, SI_DRIVE,
};

struct sitem {
	enum sitem_kind kind;
	char a[200], b[200];
	int index;    /* AP index, note id */
};

static struct sitem sitems[64];
static int nsi;
static int power_sel;   /* selected button in the power row */
static const char *const power_names[] = { "lock", "sleep", "log out", "restart", "shut down" };
static const char *const power_actions[] = { "lock", "suspend", "logout", "reboot", "poweroff" };
static const char *const tier_names[] = { "AUTO", "FULL", "LITE", "STILL" };

static void si_add(enum sitem_kind k, const char *a, const char *b, int index)
{
	if (nsi >= (int)(sizeof sitems / sizeof sitems[0]))
		return;
	sitems[nsi] = (struct sitem){ .kind = k, .index = index };
	g_strlcpy(sitems[nsi].a, a ? a : "", sizeof sitems[nsi].a);
	g_strlcpy(sitems[nsi].b, b ? b : "", sizeof sitems[nsi].b);
	nsi++;
}

static bool si_selectable(const struct sitem *it)
{
	return it->kind != SI_LABEL && it->kind != SI_SEP && it->kind != SI_INFO && it->kind != SI_CALENDAR;
}

static void build_system(void)
{
	nsi = 0;
	si_add(SI_LABEL, "SYSTEM", "Super+S · esc", 0);
	si_add(SI_SEP, NULL, NULL, 0);
	char b[200];
	if (shell->net.state > 0) {
		const char *st = shell->net.state == 1 ? "offline" : shell->net.state == 2 ? "limited" : "online";
		snprintf(b, sizeof b, "%s · %s", shell->net.name[0] ? shell->net.name : "not connected", st);
		si_add(SI_WIFI, "NETWORK", b, 0);
		if (shell->net.have_wifi && shell->net.wifi_powered)
			for (int i = 0; i < shell->net.naps && i < 5; i++)
				si_add(SI_AP, shell->net.aps[i].name, shell->net.aps[i].connected ? "connected"
					: shell->net.aps[i].secured ? "secured" : "open", i);
	}
	if (shell->bt.present) {
		if (!shell->bt.powered)
			snprintf(b, sizeof b, "off");
		else if (shell->bt.connected > 1)
			snprintf(b, sizeof b, "%s + %d more", shell->bt.device, shell->bt.connected - 1);
		else
			snprintf(b, sizeof b, "%s", shell->bt.connected ? shell->bt.device : "on · nothing connected");
		si_add(SI_BT, "BLUETOOTH", b, 0);
	}
	for (int i = 0; i < shell->ndrives; i++) {
		const struct drive *d = &shell->drives[i];
		snprintf(b, sizeof b, "%s%s%s", d->label, d->size[0] ? " · " : "", d->size);
		si_add(SI_DRIVE, "DRIVE", b, i);
	}
	if (shell->sound.present)
		si_add(SI_SOUND, "SOUND", NULL, 0);
	if (shell->backlight.present)
		si_add(SI_BRIGHT, "BRIGHTNESS", NULL, 0);
	si_add(SI_DND, "DO NOT DISTURB", NULL, 0);
	si_add(SI_TIER, "VISUAL MODE", NULL, 0);
	si_add(SI_SEP, NULL, NULL, 0);
	int n = (int)g_list_length(shell->notes);
	snprintf(b, sizeof b, "NOTIFICATIONS (%d)", n);
	si_add(SI_LABEL, b, NULL, 0);
	int shown = 0;
	for (GList *l = shell->notes; l && shown < 5; l = l->next, shown++) {
		struct note *nt = l->data;
		char a[200];
		g_strlcpy(a, nt->summary, sizeof a);
		char when[16];
		GDateTime *dt = g_date_time_new_from_unix_local(nt->wall);
		char *t = g_date_time_format(dt, "%H:%M");
		g_strlcpy(when, t, sizeof when);
		g_free(t);
		g_date_time_unref(dt);
		snprintf(b, sizeof b, "%s\t%s", nt->app, when);
		si_add(SI_NOTE, a, b, (int)nt->id);
	}
	if (n)
		si_add(SI_CLEAR, "clear all", NULL, 0);
	else
		si_add(SI_INFO, "nothing new", NULL, 0);
	si_add(SI_SEP, NULL, NULL, 0);
	if (shell->battery.present) {
		if (shell->battery.charging)
			snprintf(b, sizeof b, "%d %% · charging", shell->battery.percent);
		else if (shell->battery.full)
			snprintf(b, sizeof b, "%d %% · full", shell->battery.percent);
		else if (shell->battery.minutes > 0)
			snprintf(b, sizeof b, "%d %% · %d h %02d min left", shell->battery.percent,
				 shell->battery.minutes / 60, shell->battery.minutes % 60);
		else
			snprintf(b, sizeof b, "%d %%", shell->battery.percent);
		si_add(SI_INFO, "BATTERY", b, 0);
	}
	char hh[8], mm[8], date[64];
	clock_text(hh, mm, date, sizeof hh);
	si_add(SI_INFO, date, NULL, 0);
	si_add(SI_CALENDAR, NULL, NULL, 0);
	si_add(SI_SEP, NULL, NULL, 0);
	si_add(SI_POWER, NULL, NULL, 0);
}

static int si_height(const struct sitem *it)
{
	switch (it->kind) {
	case SI_SEP: return 9;
	case SI_CALENDAR: return 7 * 18 + 6;
	case SI_POWER: return 44;
	case SI_NOTE: return 38;
	default: return ROW;
	}
}

static void toggle_box(struct sd_canvas *c, int xr, int y, int h, bool on)
{
	struct fcft_font *mono = font_label(c);
	const char *t = on ? "[ ON ]" : "[ OFF]";
	sd_text_right(c, mono, xr, sd_baseline(mono, y, h), on ? col(STRATA_COLOR_ACCENT) : col(STRATA_COLOR_MUTED),
		      t, xr);
}

static void slider(struct sd_canvas *c, int x, int y, int w, int h, int percent)
{
	int bh = scaled(c, 2), by = y + h / 2 - bh / 2;
	sd_fill(c, col(STRATA_COLOR_LINE), x, by, w, bh);
	sd_fill(c, col(STRATA_COLOR_ACCENT), x, by, w * percent / 100, bh);
	sd_fill(c, col(STRATA_COLOR_TEXT), x + w * percent / 100 - scaled(c, 2), y + h / 2 - scaled(c, 6),
		scaled(c, 4), scaled(c, 12));
}

static void calendar(struct sd_canvas *c, int x, int y, int w)
{
	struct fcft_font *mono = font_label(c);
	GDateTime *now = g_date_time_new_now_local();
	int year = g_date_time_get_year(now), month = g_date_time_get_month(now), today = g_date_time_get_day_of_month(now);
	GDateTime *first = g_date_time_new_local(year, month, 1, 0, 0, 0);
	int dow = g_date_time_get_day_of_week(first); /* 1 = Monday */
	int days = g_date_get_days_in_month((GDateMonth)month, (GDateYear)year);
	static const char *const hdr[] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };
	int cw = w / 7, rh = scaled(c, 18);
	for (int i = 0; i < 7; i++) {
		int tw = sd_text_width(mono, hdr[i]);
		sd_text(c, mono, x + i * cw + (cw - tw) / 2, sd_baseline(mono, y, rh), col(STRATA_COLOR_FAINT), hdr[i], cw);
	}
	for (int d = 1; d <= days; d++) {
		int idx = dow - 1 + d - 1, r = idx / 7 + 1, cc = idx % 7;
		char t[4];
		snprintf(t, sizeof t, "%d", d);
		int tw = sd_text_width(mono, t);
		int cx = x + cc * cw, cy = y + r * rh;
		if (d == today) {
			sd_fill(c, col(STRATA_COLOR_RIDGE), cx + scaled(c, 2), cy, cw - scaled(c, 4), rh);
			sd_fill(c, col(STRATA_COLOR_ACCENT), cx + scaled(c, 2), cy + rh - scaled(c, 2), cw - scaled(c, 4), scaled(c, 2));
		}
		sd_text(c, mono, cx + (cw - tw) / 2, sd_baseline(mono, cy, rh),
			d == today ? col(STRATA_COLOR_TEXT) : col(STRATA_COLOR_MUTED), t, cw);
	}
	g_date_time_unref(first);
	g_date_time_unref(now);
}

static void system_draw(struct sui_surface *s, struct sd_canvas *c)
{
	(void)s;
	card(c);
	struct fcft_font *ui = font_ui(c), *mono = font_label(c);
	int pad = scaled(c, shell->theme.panel_padding), W = c->width, y = scaled(c, 6);
	int col2 = scaled(c, 130);
	double sw = 1.5 * c->scale;
	for (int i = 0; i < nsi; i++) {
		struct sitem *it = &sitems[i];
		int h = scaled(c, si_height(it));
		bool sel = i == shell->sys_sel && it->kind != SI_POWER;
		if (sel && si_selectable(it))
			draw_row_select(c, scaled(c, 1), y, W - scaled(c, 2), h);
		int mb = sd_baseline(mono, y, h), ub = sd_baseline(ui, y, h);
		switch (it->kind) {
		case SI_LABEL:
			draw_section(c, pad, y, W - 2 * pad, it->a, it->b[0] ? it->b : NULL);
			break;
		case SI_SEP:
			sd_fill(c, col(STRATA_COLOR_LINE), 0, y + h / 2, W, c->scale);
			break;
		case SI_WIFI:
			/* A label alone (the date) may use the whole row. */
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, it->b[0] ? col2 - pad : W - 2 * pad);
			sd_text(c, ui, col2, ub, col(STRATA_COLOR_TEXT), it->b, W - col2 - scaled(c, 70));
			if (shell->net.have_wifi)
				toggle_box(c, W - pad, y, h, shell->net.wifi_powered);
			break;
		case SI_AP: {
			int ix = col2;
			int bars = (shell->net.aps[it->index].strength + 24) / 25;
			sd_icon(c, SD_ICON_NETWORK, ix, y + (h - scaled(c, 12)) / 2, 12 * c->scale, sw, col(STRATA_COLOR_MUTED), bars);
			sd_text(c, ui, ix + scaled(c, 20), ub, shell->net.aps[it->index].connected ? col(STRATA_COLOR_ACCENT)
				: col(STRATA_COLOR_TEXT), it->a, W - ix - scaled(c, 110));
			sd_text_right(c, mono, W - pad, mb, col(STRATA_COLOR_MUTED), it->b, scaled(c, 90));
			break;
		}
		case SI_SOUND:
		case SI_BRIGHT: {
			int v = it->kind == SI_SOUND ? (shell->sound.muted ? 0 : shell->sound.volume)
				: shell->backlight.value * 100 / (shell->backlight.max ? shell->backlight.max : 1);
			char t[16];
			snprintf(t, sizeof t, "%d %%", v);
			/* A label alone (the date) may use the whole row. */
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, it->b[0] ? col2 - pad : W - 2 * pad);
			slider(c, col2, y, W - col2 - scaled(c, 64), h, v);
			sd_text_right(c, mono, W - pad, mb, col(STRATA_COLOR_TEXT), it->kind == SI_SOUND && shell->sound.muted
				      ? "muted" : t, scaled(c, 50));
			break;
		}
		case SI_BT:
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, col2 - pad);
			sd_text(c, ui, col2, ub, col(STRATA_COLOR_TEXT), it->b, W - col2 - scaled(c, 70));
			toggle_box(c, W - pad, y, h, shell->bt.powered);
			break;
		case SI_DRIVE: {
			const struct drive *d = &shell->drives[it->index];
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, col2 - pad);
			sd_text(c, ui, col2, ub, col(STRATA_COLOR_TEXT), it->b, W - col2 - scaled(c, 84));
			/* Right: what Del / a click there does. */
			const char *act = d->busy ? "working…" : d->mount[0] ? "[ eject ]" : "[ open ]";
			sd_text_right(c, mono, W - pad, mb, d->busy ? col(STRATA_COLOR_FAINT) : col(STRATA_COLOR_ACCENT),
				      act, scaled(c, 80));
			break;
		}
		case SI_DND:
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, W / 2);
			toggle_box(c, W - pad, y, h, shell->dnd);
			break;
		case SI_TIER: {
			/* A label alone (the date) may use the whole row. */
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, it->b[0] ? col2 - pad : W - 2 * pad);
			int x = col2;
			int mode = shell->cfg.visual_mode;
			for (int k = 0; k < 4; k++) {
				uint32_t tc = k == mode ? col(STRATA_COLOR_ACCENT) : col(STRATA_COLOR_FAINT);
				x += sd_text(c, mono, x, mb, tc, tier_names[k], W) + scaled(c, 10);
			}
			break;
		}
		case SI_NOTE: {
			char app[100], when[32];
			const char *tab = strchr(it->b, '\t');
			snprintf(app, sizeof app, "%.*s", tab ? (int)(tab - it->b) : (int)strlen(it->b), it->b);
			g_strlcpy(when, tab ? tab + 1 : "", sizeof when);
			int half = h / 2;
			sd_text(c, mono, pad, sd_baseline(mono, y + scaled(c, 2), half), col(STRATA_COLOR_MUTED), app, W / 2);
			sd_text_right(c, mono, W - pad, sd_baseline(mono, y + scaled(c, 2), half), col(STRATA_COLOR_FAINT), when, W / 3);
			sd_text(c, ui, pad, sd_baseline(ui, y + half - scaled(c, 2), half), col(STRATA_COLOR_TEXT), it->a, W - 2 * pad);
			break;
		}
		case SI_CLEAR:
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), "clear all · Del dismisses one", W - 2 * pad);
			break;
		case SI_INFO:
			/* A label alone (the date) may use the whole row. */
			sd_text(c, mono, pad, mb, col(STRATA_COLOR_MUTED), it->a, it->b[0] ? col2 - pad : W - 2 * pad);
			if (it->b[0])
				sd_text(c, ui, col2, ub, col(STRATA_COLOR_TEXT), it->b, W - col2 - pad);
			break;
		case SI_CALENDAR:
			calendar(c, pad, y, W - 2 * pad);
			break;
		case SI_POWER: {
			int bw = (W - 2 * pad) / 5;
			static const enum sd_icon icons[] = { SD_ICON_LOCK, SD_ICON_SLEEP, SD_ICON_LOGOUT, SD_ICON_RESTART, SD_ICON_POWER };
			for (int k = 0; k < 5; k++) {
				int bx = pad + k * bw;
				bool ps = i == shell->sys_sel && k == power_sel;
				if (ps)
					draw_row_select(c, bx, y, bw - scaled(c, 2), h);
				uint32_t pc = ps ? col(STRATA_COLOR_TEXT) : col(STRATA_COLOR_MUTED);
				double is = 12 * c->scale;
				sd_icon(c, icons[k], bx + (bw - is) / 2, y + scaled(c, 6), is, sw, pc, 0);
				int tw = sd_text_width(mono, power_names[k]);
				sd_text(c, mono, bx + (bw - tw) / 2, y + h - scaled(c, 8), pc, power_names[k], bw);
			}
			break;
		}
		}
		y += h;
	}
}

static int system_content_height(void)
{
	int h = 12;
	for (int i = 0; i < nsi; i++)
		h += si_height(&sitems[i]);
	return h;
}

static void si_move(int dir)
{
	int i = shell->sys_sel;
	for (int step = 0; step < nsi; step++) {
		i = (i + dir + nsi) % nsi;
		if (si_selectable(&sitems[i])) {
			shell->sys_sel = i;
			return;
		}
	}
}

static void set_tier(int mode)
{
	static const char *const m[] = { "auto", "full", "lite", "still" };
	shell->cfg.visual_mode = mode;
	strata_config_write_user("performance", "visual-mode", m[mode]);
	shell_action("visual-mode", m[mode]);
}

static void si_activate(struct sitem *it, int dir)
{
	switch (it->kind) {
	case SI_WIFI:
		if (shell->net.have_wifi)
			network_wifi_power(!shell->net.wifi_powered);
		break;
	case SI_AP:
		network_connect(shell->net.aps[it->index].path);
		break;
	case SI_SOUND:
		if (dir) sound_change(dir * 5, false); else sound_change(0, true);
		break;
	case SI_BRIGHT:
		brightness_change(dir ? dir * 5 : 10);
		break;
	case SI_BT:
		bluetooth_power(!shell->bt.powered);
		break;
	case SI_DRIVE:
		if (it->index < shell->ndrives) {
			system_close();
			drives_open(shell->drives[it->index].name);
			return;
		}
		break;
	case SI_DND:
		notify_set_dnd(!shell->dnd);
		break;
	case SI_TIER:
		set_tier(((int)shell->cfg.visual_mode + (dir ? dir : 1) + 4) % 4);
		break;
	case SI_NOTE:
		notify_invoke((uint32_t)it->index, "default");
		break;
	case SI_CLEAR:
		notify_clear_all();
		break;
	case SI_POWER:
		if (dir)
			power_sel = (power_sel + dir + 5) % 5;
		else {
			system_close();
			power_action(power_actions[power_sel]);
			return;
		}
		break;
	default:
		break;
	}
	system_update();
}

static void system_key(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8)
{
	(void)s; (void)utf8;
	struct sitem *it = &sitems[shell->sys_sel];
	if (sym == XKB_KEY_Escape) {
		system_close();
		return;
	}
	if (sym == XKB_KEY_Down || (sym == XKB_KEY_Tab && !(mods & SUI_SHIFT))) si_move(1);
	else if (sym == XKB_KEY_Up || sym == XKB_KEY_ISO_Left_Tab || (sym == XKB_KEY_Tab && (mods & SUI_SHIFT))) si_move(-1);
	else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
		int d = sym == XKB_KEY_Left ? -1 : 1;
		if (it->kind == SI_SOUND || it->kind == SI_BRIGHT)
			d *= (mods & SUI_SHIFT) ? 1 : 2; /* Shift = fine steps */
		if (it->kind == SI_SOUND || it->kind == SI_BRIGHT || it->kind == SI_TIER || it->kind == SI_POWER)
			si_activate(it, d > 0 ? (d > 1 ? 2 : 1) : (d < -1 ? -2 : -1));
		return;
	} else if (sym == XKB_KEY_space || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		si_activate(it, 0);
		return;
	} else if (sym == XKB_KEY_Delete && it->kind == SI_NOTE) {
		notify_dismiss((uint32_t)it->index, 2);
		return;
	} else if ((sym == XKB_KEY_Delete || sym == XKB_KEY_e) && it->kind == SI_DRIVE && it->index < shell->ndrives) {
		drives_eject(shell->drives[it->index].name);
		return;
	}
	sui_surface_redraw(shell->system);
}

static void system_pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t b, double sc)
{
	(void)s; (void)b;
	int yy = 6;
	for (int i = 0; i < nsi; i++) {
		int h = si_height(&sitems[i]);
		if (y >= yy && y < yy + h && si_selectable(&sitems[i])) {
			struct sitem *it = &sitems[i];
			shell->sys_sel = i;
			if (ev == SUI_PTR_SCROLL && (it->kind == SI_SOUND || it->kind == SI_BRIGHT))
				si_activate(it, sc > 0 ? -1 : 1);
			else if (ev == SUI_PTR_PRESS) {
				int pad = shell->theme.panel_padding;
				if (it->kind == SI_POWER) {
					int bw = (shell->system->width - 2 * pad) / 5;
					power_sel = (int)((x - pad) / bw);
					power_sel = power_sel < 0 ? 0 : power_sel > 4 ? 4 : power_sel;
					si_activate(it, 0);
				} else if (it->kind == SI_SOUND || it->kind == SI_BRIGHT) {
					int x0 = 130, w = shell->system->width - 130 - 64;
					int pct = (int)((x - x0) * 100 / (w > 0 ? w : 1));
					pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
					int cur = it->kind == SI_SOUND ? shell->sound.volume
						: shell->backlight.value * 100 / (shell->backlight.max ? shell->backlight.max : 1);
					if (it->kind == SI_SOUND) sound_change(pct - cur, false);
					else brightness_change(pct - cur);
				} else if (it->kind == SI_DRIVE && it->index < shell->ndrives &&
					   shell->drives[it->index].mount[0] && x > shell->system->width - pad - 80) {
					drives_eject(shell->drives[it->index].name);
				} else if (it->kind == SI_TIER) {
					set_tier((int)((x - 130) / 46) < 0 ? 0 : (int)((x - 130) / 46) > 3 ? 3 : (int)((x - 130) / 46));
				} else
					si_activate(it, 0);
			}
			sui_surface_redraw(shell->system);
			return;
		}
		yy += h;
	}
}

static void system_closed(struct sui_surface *s)
{
	(void)s;
	system_close();
}

static const struct sui_surface_impl system_impl = {
	.draw = system_draw, .key = system_key, .pointer = system_pointer, .closed = system_closed,
};

void system_toggle(int section)
{
	if (shell->system) {
		system_close();
		return;
	}
	context_close();
	lens_close();
	sound_refresh();
	battery_refresh();
	drives_scan(false); /* mounts made by other programs */
	build_system();
	shell->sys_sel = 0;
	si_move(1);
	for (int i = 0; i < nsi && section; i++)
		if ((section == 1 && (sitems[i].kind == SI_NOTE || sitems[i].kind == SI_CLEAR)) ||
		    (section == 2 && sitems[i].kind == SI_POWER)) {
			shell->sys_sel = i;
			break;
		}
	shell->system = sui_layer_new(shell->app, shell->primary, 3, "strata-system", &system_impl, NULL);
	if (!shell->system)
		return;
	resize(shell->system, 2 | 4, panel_width(380), system_content_height(), 0, 0, 1);
}

void system_close(void)
{
	if (!shell->system)
		return;
	sui_surface_destroy(shell->system);
	shell->system = NULL;
}

void system_update(void)
{
	if (!shell->system)
		return;
	int sel = shell->sys_sel;
	build_system();
	shell->sys_sel = sel < nsi ? sel : 0;
	if (!si_selectable(&sitems[shell->sys_sel]))
		si_move(1);
	resize(shell->system, 2 | 4, panel_width(380), system_content_height(), 0, 0, 1);
	sui_surface_redraw(shell->system);
}
