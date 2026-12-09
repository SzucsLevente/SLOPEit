// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The Spine (DESIGN.md §2): a 36 px column on the left edge. Top half is
 * navigation (lens, context, level gauge), bottom half is the machine
 * (network, sound, battery, notifications, time). Quiet by default: muted
 * readouts, colour only for meaning.
 */
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#include "shell.h"

#include <time.h>
#include <unistd.h>

enum region_kind { R_LENS, R_CONTEXT, R_LEVEL, R_NEWLEVEL, R_GAUGE, R_NET, R_SOUND, R_BATTERY, R_NOTES, R_CLOCK };

struct region {
	enum region_kind kind;
	int y0, y1;   /* logical */
	int level;
};

static struct region regions[32];
static int nregions;

static void add_region(enum region_kind k, int y0, int y1, int level)
{
	if (nregions < (int)(sizeof regions / sizeof regions[0]))
		regions[nregions++] = (struct region){ k, y0, y1, level };
}

static int spine_width(void)
{
	int w = shell->compact ? shell->theme.spine_compact : shell->theme.spine;
	if (shell->cfg.text_scale > 1.0)
		w = (int)(w * shell->cfg.text_scale + 0.5);
	return w;
}

static void separator(struct sd_canvas *c, int y, int w)
{
	sd_fill(c, col(STRATA_COLOR_LINE), scaled(c, 6), scaled(c, y), w - scaled(c, 12), scaled(c, 1) > 0 ? scaled(c, 1) : 1);
}

/* The desktop is usable once the Spine is drawn: record when, in seconds since
 * the kernel started, for strata-bench (boot-to-desktop time). */
static void mark_desktop_ready(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_BOOTTIME, &ts) < 0)
		return;
	char path[512];
	snprintf(path, sizeof path, "%s/strata-desktop-ready", g_get_user_runtime_dir());
	if (access(path, F_OK) == 0)
		return; /* a restarted shell is not a new boot */
	FILE *f = fopen(path, "we");
	if (f) {
		fprintf(f, "%.2f\n", ts.tv_sec + ts.tv_nsec / 1e9);
		fclose(f);
	}
}

static void draw(struct sui_surface *s, struct sd_canvas *c)
{
	static bool first = true;
	if (first) {
		first = false;
		mark_desktop_ready();
	}
	(void)s;
	int W = c->width, lw = spine_width(), H = s->height;
	nregions = 0;
	sd_fill(c, col(STRATA_COLOR_VOID), 0, 0, W, c->height);
	sd_fill(c, col(STRATA_COLOR_LINE), W - scaled(c, 1), 0, scaled(c, 1), c->height);
	struct fcft_font *mono = font_label(c);
	uint32_t muted = col(STRATA_COLOR_MUTED), text = col(STRATA_COLOR_TEXT);
	uint32_t accent = col(STRATA_COLOR_ACCENT), warn = col(STRATA_COLOR_WARN), crit = col(STRATA_COLOR_CRIT);
	double sw = 1.5 * c->scale;

	/* --- navigation ------------------------------------------------- */
	int y = 0;
	bool lens = lens_is_open();
	double is = 14 * c->scale;
	sd_icon(c, SD_ICON_LENS, (W - is) / 2, scaled(c, y + (lw - 14) / 2.0), is, sw, lens ? accent : text, 0);
	add_region(R_LENS, y, y + lw, 0);
	y += lw;
	separator(c, y, W);
	y += 1;

	int rh = 28;
	int count = 0;
	for (int i = 0; i < shell->nwindows; i++)
		if (shell->windows[i].level == shell->current_level)
			count++;
	char num[16];
	snprintf(num, sizeof num, "%d", count);
	double cis = 11 * c->scale;
	int tw = sd_text_width(mono, num);
	int total = (int)cis + scaled(c, 3) + tw;
	int x0 = (W - total) / 2;
	uint32_t cc = shell->context ? accent : muted;
	sd_icon(c, SD_ICON_CONTEXT, x0, scaled(c, y + (rh - 11) / 2.0), cis, sw * 0.8, cc, 0);
	sd_text(c, mono, x0 + (int)cis + scaled(c, 3), sd_baseline(mono, scaled(c, y), scaled(c, rh)), cc, num, W);
	add_region(R_CONTEXT, y, y + rh, 0);
	y += rh;
	separator(c, y, W);
	y += 1;

	int gauge_top = y, lh = 22;
	for (int i = 0; i < shell->nlevels && y + lh < H / 2; i++) {
		const struct sh_level *l = &shell->levels[i];
		bool cur = l->flags & STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_CURRENT;
		bool att = l->flags & STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_ATTENTION;
		bool vis = l->flags & STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_VISIBLE;
		char t[16];
		snprintf(t, sizeof t, "%s%d", cur ? "▸" : "·", l->index);
		uint32_t lc = att ? warn : cur ? accent : vis ? text : muted;
		if (cur)
			sd_fill(c, col(STRATA_COLOR_RIDGE), scaled(c, 4), scaled(c, y + 1), W - scaled(c, 9), scaled(c, lh - 2));
		int w = sd_text_width(mono, t);
		sd_text(c, mono, (W - w) / 2, sd_baseline(mono, scaled(c, y), scaled(c, lh)), lc, t, W);
		add_region(R_LEVEL, y, y + lh, l->index);
		y += lh;
	}
	double ps = 8 * c->scale;
	sd_icon(c, SD_ICON_PLUS, (W - ps) / 2, scaled(c, y + (lh - 8) / 2.0), ps, sw * 0.8, col(STRATA_COLOR_FAINT), 0);
	add_region(R_NEWLEVEL, y, y + lh, shell->nlevels + 1);
	y += lh;
	add_region(R_GAUGE, gauge_top, y, 0);

	/* --- the machine, from the bottom up ----------------------------- */
	char hh[8], mm[8], date[64];
	clock_text(hh, mm, date, sizeof hh);
	struct fcft_font *clk = font_big(c, shell->theme.font_size);
	int yb = H - 6;
	int th = 18;
	int w = sd_text_width(clk, mm);
	sd_text(c, clk, (W - w) / 2, sd_baseline(clk, scaled(c, yb - th), scaled(c, th)), text, mm, W);
	w = sd_text_width(clk, hh);
	sd_text(c, clk, (W - w) / 2, sd_baseline(clk, scaled(c, yb - 2 * th), scaled(c, th)), text, hh, W);
	add_region(R_CLOCK, yb - 2 * th, yb, 0);
	yb -= 2 * th + 4;
	separator(c, yb, W);
	yb -= 2;

	int ih = 26;
	double icon = 14 * c->scale;
	if (shell->unread > 0) {
		yb -= ih;
		bool crit_note = false;
		for (GList *l = shell->notes; l; l = l->next)
			if (((struct note *)l->data)->urgency == 2)
				crit_note = true;
		snprintf(num, sizeof num, "%d", shell->unread > 99 ? 99 : shell->unread);
		uint32_t nc = crit_note ? crit : shell->dnd ? muted : accent;
		double d = 6 * c->scale;
		tw = sd_text_width(mono, num);
		x0 = (W - (int)d - scaled(c, 3) - tw) / 2;
		sd_disc(c, x0 + d / 2, scaled(c, yb + ih / 2.0), d / 2, nc);
		sd_text(c, mono, x0 + (int)d + scaled(c, 3), sd_baseline(mono, scaled(c, yb), scaled(c, ih)), nc, num, W);
		add_region(R_NOTES, yb, yb + ih, 0);
	} else if (shell->dnd) {
		yb -= ih;
		sd_icon(c, SD_ICON_DND, (W - icon * 0.8) / 2, scaled(c, yb + (ih - 11) / 2.0), icon * 0.8, sw, muted, 0);
		add_region(R_NOTES, yb, yb + ih, 0);
	}
	if (shell->battery.present) {
		yb -= ih;
		int p = shell->battery.percent;
		uint32_t bc = shell->battery.charging ? accent : p <= 8 ? crit : p <= 20 ? warn : muted;
		snprintf(num, sizeof num, "%d", p);
		w = sd_text_width(mono, num);
		sd_text(c, mono, (W - w) / 2, sd_baseline(mono, scaled(c, yb), scaled(c, ih)), bc, num, W);
		add_region(R_BATTERY, yb, yb + ih, 0);
	}
	if (shell->sound.present) {
		yb -= ih;
		if (shell->osd.what == 1) {
			/* OSD: the readout itself fills as a bar (DESIGN.md §2). */
			int fw = (W - scaled(c, 1)) * (shell->sound.muted ? 0 : shell->sound.volume) / 100;
			sd_fill(c, col(STRATA_COLOR_RIDGE), 0, scaled(c, yb), W - scaled(c, 1), scaled(c, ih));
			sd_fill(c, col_alpha(STRATA_COLOR_ACCENT, 0.35), 0, scaled(c, yb), fw, scaled(c, ih));
		}
		sd_icon(c, shell->sound.muted ? SD_ICON_SOUND_MUTED : SD_ICON_SOUND, (W - icon) / 2,
			scaled(c, yb + (ih - 14) / 2.0), icon, sw, shell->sound.muted ? col(STRATA_COLOR_FAINT) : muted, 0);
		add_region(R_SOUND, yb, yb + ih, 0);
	}
	if (shell->backlight.present && shell->osd.what == 2) {
		yb -= ih;
		int fw = (W - scaled(c, 1)) * shell->backlight.value / (shell->backlight.max ? shell->backlight.max : 1);
		sd_fill(c, col(STRATA_COLOR_RIDGE), 0, scaled(c, yb), W - scaled(c, 1), scaled(c, ih));
		sd_fill(c, col_alpha(STRATA_COLOR_ACCENT, 0.35), 0, scaled(c, yb), fw, scaled(c, ih));
		sd_icon(c, SD_ICON_BRIGHTNESS, (W - icon) / 2, scaled(c, yb + (ih - 14) / 2.0), icon, sw, text, 0);
	}
	if (shell->sticky[0]) {
		/* Sticky keys: S C A, accent when latched for the next key,
		 * underlined when locked, faint otherwise. */
		yb -= ih;
		static const char *const letter[] = { "S", "C", "A" }, *const name[] = { "shift", "ctrl", "alt" };
		const char *semi = strchr(shell->sticky, ';');
		size_t latched_len = semi ? (size_t)(semi - shell->sticky) : strlen(shell->sticky);
		int lw = sd_text_width(mono, "S"), gap = scaled(c, 2);
		int total = 3 * lw + 2 * gap, x = (W - total) / 2;
		for (int i = 0; i < 3; i++) {
			char *hit = strstr(shell->sticky, name[i]);
			bool latched = hit && (size_t)(hit - shell->sticky) < latched_len;
			bool locked = hit && !latched;
			uint32_t lc = latched ? accent : locked ? text : col(STRATA_COLOR_FAINT);
			sd_text(c, mono, x, sd_baseline(mono, scaled(c, yb), scaled(c, ih)), lc, letter[i], W);
			if (locked)
				sd_fill(c, text, x, scaled(c, yb + ih - 6), lw, c->scale);
			x += lw + gap;
		}
	}
	if (shell->net.state > 0) {
		yb -= ih;
		uint32_t nc = shell->net.state == 1 ? crit : shell->net.state == 2 ? warn : muted;
		if (shell->net.wired && !shell->net.wifi)
			sd_icon(c, SD_ICON_WIRED, (W - icon) / 2, scaled(c, yb + (ih - 14) / 2.0), icon, sw, nc, 0);
		else
			sd_icon(c, shell->net.state == 1 ? SD_ICON_NETWORK_OFF : SD_ICON_NETWORK, (W - icon) / 2,
				scaled(c, yb + (ih - 14) / 2.0), icon, sw, nc,
				shell->net.wifi ? (shell->net.strength + 24) / 25 : 4);
		add_region(R_NET, yb, yb + ih, 0);
	}
	if (yb < H - 2 * th - 10) {
		yb -= 3;
		separator(c, yb, W);
	}

	/* First-run card: outline the area the current rule talks about. */
	if (shell->teach) {
		int y0 = 0, y1 = 0;
		if (shell->teach == 1)
			spine_anchor("lens", &y0, &y1);
		else if (shell->teach == 2) {
			int a, b;
			spine_anchor("context", &y0, &a);
			spine_anchor("machine", &b, &y1);
			uint32_t hl = col(STRATA_COLOR_ACCENT);
			sd_rect_outline(c, scaled(c, 2), scaled(c, y0 + 1), W - scaled(c, 5), scaled(c, a - y0 - 2), 2 * c->scale, hl);
			y0 = b;
		} else
			spine_anchor("levels", &y0, &y1);
		if (y1 > y0)
			sd_rect_outline(c, scaled(c, 2), scaled(c, y0 + 1), W - scaled(c, 5), scaled(c, y1 - y0 - 2), 2 * c->scale,
					col(STRATA_COLOR_ACCENT));
	}
}

/* Logical y range of a Spine area, for the help map and the first-run card.
 * WHAT: lens, context, levels, machine (network..clock), notes, clock. */
bool spine_anchor(const char *what, int *y0, int *y1)
{
	int lo = 1 << 30, hi = -1;
	for (int i = 0; i < nregions; i++) {
		enum region_kind k = regions[i].kind;
		bool m = (!strcmp(what, "lens") && k == R_LENS) || (!strcmp(what, "context") && k == R_CONTEXT) ||
			 (!strcmp(what, "levels") && k == R_GAUGE) || (!strcmp(what, "notes") && k == R_NOTES) ||
			 (!strcmp(what, "clock") && k == R_CLOCK) ||
			 (!strcmp(what, "status") && (k == R_NET || k == R_SOUND || k == R_BATTERY)) ||
			 (!strcmp(what, "machine") && k >= R_NET);
		if (m) {
			lo = regions[i].y0 < lo ? regions[i].y0 : lo;
			hi = regions[i].y1 > hi ? regions[i].y1 : hi;
		}
	}
	if (hi < 0)
		return false;
	*y0 = lo;
	*y1 = hi;
	return true;
}

static void pointer(struct sui_surface *s, enum sui_pointer_event ev, double x, double y, uint32_t button, double scroll)
{
	(void)s; (void)x;
	struct region *r = NULL;
	for (int i = 0; i < nregions; i++)
		if (y >= regions[i].y0 && y < regions[i].y1 && regions[i].kind != R_GAUGE)
			r = &regions[i];
	if (ev == SUI_PTR_SCROLL) {
		bool in_gauge = false;
		for (int i = 0; i < nregions; i++)
			if (regions[i].kind == R_GAUGE && y >= regions[i].y0 && y < regions[i].y1)
				in_gauge = true;
		if (in_gauge)
			shell_action(scroll > 0 ? "level-down" : "level-up", NULL);
		else if (r && r->kind == R_SOUND)
			sound_change(scroll > 0 ? -5 : 5, false);
		return;
	}
	if (ev != SUI_PTR_PRESS || !r)
		return;
	if (button == BTN_MIDDLE && r->kind == R_SOUND) {
		sound_change(0, true);
		return;
	}
	char n[8];
	switch (r->kind) {
	case R_LENS:
		if (lens_is_open()) lens_close(); else lens_open(SCOPE_ALL, NULL);
		break;
	case R_CONTEXT: context_toggle(false); break;
	case R_LEVEL:
	case R_NEWLEVEL:
		snprintf(n, sizeof n, "%d", r->level);
		shell_action("level", n);
		break;
	case R_NET:
	case R_SOUND:
	case R_BATTERY:
		system_toggle(0);
		break;
	case R_NOTES: system_toggle(1); break;
	case R_CLOCK: system_toggle(2); break;
	default: break;
	}
}

static gboolean recreate(gpointer data)
{
	(void)data;
	spine_create();
	return G_SOURCE_REMOVE;
}

/* The output went away: move to whichever output is now first. */
static void closed(struct sui_surface *s)
{
	if (shell->spine == s)
		shell->spine = NULL;
	sui_surface_destroy(s);
	g_idle_add(recreate, NULL);
}

static const struct sui_surface_impl impl = { .draw = draw, .pointer = pointer, .closed = closed };

void spine_create(void)
{
	if (shell->spine)
		sui_surface_destroy(shell->spine);
	shell->spine = NULL;
	struct wl_list *outs = sui_app_outputs(shell->app);
	shell->primary = wl_list_empty(outs) ? NULL : wl_container_of(outs->next, shell->primary, link);
	if (shell->primary) {
		int sc = shell->primary->scale > 0 ? shell->primary->scale : 1;
		shell->out_w = shell->primary->width / sc;
		shell->out_h = shell->primary->height / sc;
	}
	shell->compact = shell->out_h > 0 && shell->out_h < 700;
	int w = spine_width();
	/* Top layer, left edge, exclusive: windows tile to its right. The Spine
	 * lives only on the primary output (one home, DESIGN.md §4). */
	shell->spine = sui_layer_new(shell->app, shell->primary, 2, "strata-spine", &impl, NULL);
	if (!shell->spine)
		return;
	sui_layer_set(shell->spine, 1 | 2 | 4, w, 0, w, 0, 0, 0, 0, 0);
	sui_surface_commit_initial(shell->spine);
}

void spine_update(void)
{
	if (shell->spine)
		sui_surface_redraw(shell->spine);
}

static gboolean osd_end(gpointer data)
{
	(void)data;
	shell->osd.what = 0;
	shell->osd.timer = 0;
	spine_update();
	return G_SOURCE_REMOVE;
}

void spine_osd(int what)
{
	shell->osd.what = what;
	if (shell->osd.timer)
		g_source_remove(shell->osd.timer);
	shell->osd.timer = g_timeout_add(1500, osd_end, NULL);
	spine_update();
}
