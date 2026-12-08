// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The ridge: STRATA's window decoration (DESIGN.md §2, §5.3), drawn on the CPU
 * with pixman and fcft into a small ARGB buffer that the scene graph shows.
 *
 *   [2·1  Title of the window ..................  ◫  ▢  ✕]
 *   ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━  focused: accent line
 *
 * A ridge is redrawn only when something it shows changes (title, focus,
 * width, tag, scale), never per frame.
 */
#include <drm_fourcc.h>
#include <fcft/fcft.h>
#include "draw.h"
#include <math.h>
#include <pixman.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>

#include "server.h"

#define BTN_W 28   /* logical px per control */
#define TAG_PAD 8

/* --------------------------------------------------- pixman-backed buffer */

struct pbuf {
	struct wlr_buffer base;
	pixman_image_t *img;
	void *data;
	int stride;
};

static void pbuf_destroy(struct wlr_buffer *b)
{
	struct pbuf *p = wl_container_of(b, p, base);
	pixman_image_unref(p->img);
	free(p->data);
	free(p);
}

static bool pbuf_begin(struct wlr_buffer *b, uint32_t flags, void **data, uint32_t *format, size_t *stride)
{
	(void)flags;
	struct pbuf *p = wl_container_of(b, p, base);
	*data = p->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = (size_t)p->stride;
	return true;
}

static void pbuf_end(struct wlr_buffer *b) { (void)b; }

static const struct wlr_buffer_impl pbuf_impl = {
	.destroy = pbuf_destroy,
	.begin_data_ptr_access = pbuf_begin,
	.end_data_ptr_access = pbuf_end,
};

static struct pbuf *pbuf_create(int w, int h)
{
	struct pbuf *p = calloc(1, sizeof *p);
	p->stride = w * 4;
	p->data = calloc((size_t)h, (size_t)p->stride);
	p->img = pixman_image_create_bits_no_clear(PIXMAN_a8r8g8b8, w, h, p->data, p->stride);
	wlr_buffer_init(&p->base, &pbuf_impl, w, h);
	return p;
}

/* Drawing comes from libstrata-draw (shared with the shell and lock screen). */

void draw_init(void)
{
	sd_init();
}

void draw_finish(void)
{
	sd_finish();
}

/* ------------------------------------------------------------------ ridge */

static int view_scale(struct view *v)
{
	struct output *o = output_showing_level(v->server, v->level);
	double sc = o ? o->wlr->scale : 1.0;
	return (int)ceil(sc);
}

int ridge_height(struct view *v)
{
	if (v->fullscreen)
		return 0;
	if (!v->ssd)
		return 4;
	struct output *o = output_showing_level(v->server, v->level);
	if (o && o->usable.height > 0 && o->usable.height < 700)
		return v->server->theme.ridge_compact;
	return v->server->theme.ridge;
}

enum ridge_part ridge_hit(struct view *v, double x, double y)
{
	if (y < 0 || y >= ridge_height(v) || !v->ssd)
		return PART_RIDGE;
	int w = v->box.width;
	if (x >= w - BTN_W)
		return PART_BTN_CLOSE;
	if (x >= w - 2 * BTN_W)
		return PART_BTN_FLOAT;
	if (x >= w - 3 * BTN_W)
		return PART_BTN_PAIR;
	if (x < 48)
		return PART_TAG;
	return PART_RIDGE;
}

void ridge_update(struct view *v, bool force)
{
	struct server *s = v->server;
	const struct strata_theme *t = &s->theme;
	if (!v->mapped || v->level < 0 || v->box.width <= 0)
		return;
	int rh = ridge_height(v);
	if (rh == 0) {
		if (v->ridge)
			wlr_scene_node_set_enabled(&v->ridge->node, false);
		return;
	}
	bool focused = s->focused == v;
	char tag[16];
	snprintf(tag, sizeof tag, "%d·%d", v->level + 1, v->slot);
	const char *title = v->impl->title(v);
	if (!title || !*title)
		title = v->impl->app_id(v);
	if (!title || !*title)
		title = "untitled";
	int scale = view_scale(v);

	if (!force && v->ridge && v->ridge_cache.w == v->box.width && v->ridge_cache.scale == scale &&
	    v->ridge_cache.focused == focused && v->ridge_cache.floating == v->floating &&
	    v->ridge_cache.ssd == v->ssd && strcmp(v->ridge_cache.tag, tag) == 0 &&
	    strncmp(v->ridge_cache.title, title, sizeof v->ridge_cache.title - 1) == 0) {
		wlr_scene_node_set_enabled(&v->ridge->node, true);
		return;
	}
	v->ridge_cache.w = v->box.width;
	v->ridge_cache.scale = scale;
	v->ridge_cache.focused = focused;
	v->ridge_cache.floating = v->floating;
	v->ridge_cache.ssd = v->ssd;
	snprintf(v->ridge_cache.tag, sizeof v->ridge_cache.tag, "%s", tag);
	snprintf(v->ridge_cache.title, sizeof v->ridge_cache.title, "%s", title);

	int W = v->box.width * scale, H = rh * scale;
	struct pbuf *p = pbuf_create(W, H);
	struct sd_canvas cv;
	sd_canvas_wrap(&cv, p->data, W, H, p->stride, scale);
	uint32_t accent = t->color[STRATA_COLOR_ACCENT];
	uint32_t line = t->color[STRATA_COLOR_LINE];
	uint32_t bg = t->color[STRATA_COLOR_RIDGE];

	if (!v->ssd) {
		/* Client draws its own title bar: a 4 px tag strip keeps the
		 * focus colour in the same place (DESIGN.md §4). */
		sd_fill(&cv, focused ? accent : line, 0, 0, W, H);
	} else {
		if (v->floating && !v->fullscreen)
			sd_chamfer_fill(&cv, bg, 0, 0, W, H, t->chamfer * scale); /* 45° cut */
		else
			sd_fill(&cv, bg, 0, 0, W, H);
		int lw = (focused ? t->focus_line : t->line) * scale;
		sd_fill(&cv, focused ? accent : line, 0, H - lw, W, lw);

		uint32_t tag_c = v->attention ? t->color[STRATA_COLOR_WARN]
				 : focused ? accent : t->color[STRATA_COLOR_MUTED];
		uint32_t text_c = focused ? t->color[STRATA_COLOR_TEXT] : t->color[STRATA_COLOR_MUTED];
		struct fcft_font *mono = sd_font(t->font_mono, t->label_size * scale);
		struct fcft_font *sans = sd_font(t->font_sans, t->title_size * scale);
		int x = (TAG_PAD + (v->floating ? t->chamfer / 2 : 0)) * scale;
		int avail_h = H - lw;
		if (mono)
			x += sd_text(&cv, mono, x, sd_baseline(mono, 0, avail_h), tag_c, tag, 40 * scale) + 10 * scale;
		int controls = 3 * BTN_W * scale;
		if (sans)
			sd_text(&cv, sans, x, sd_baseline(sans, 0, avail_h), text_c, title, W - x - controls - 8 * scale);

		/* Controls, 1.5 px strokes so they stay crisp at any scale. */
		double sw = 1.5 * scale, g = 10.0 * scale, cy = (avail_h - g) / 2.0;
		uint32_t ic = focused ? t->color[STRATA_COLOR_TEXT] : t->color[STRATA_COLOR_MUTED];
		double bx = W - 3 * BTN_W * scale + (BTN_W * scale - g) / 2.0;
		sd_icon(&cv, SD_ICON_PAIR, bx, cy, g, sw, ic, 0);
		bx += BTN_W * scale;
		sd_icon(&cv, v->floating ? SD_ICON_FILL : SD_ICON_FLOAT, bx, cy, g, sw, ic, 0);
		bx += BTN_W * scale;
		sd_icon(&cv, SD_ICON_CLOSE, bx, cy, g, sw, ic, 0);
	}
	sd_canvas_finish(&cv);

	if (!v->ridge) {
		v->ridge = wlr_scene_buffer_create(v->tree, &p->base);
		v->ridge_tag.kind = NODE_RIDGE;
		v->ridge_tag.view = v;
		v->ridge->node.data = &v->ridge_tag;
	} else {
		wlr_scene_buffer_set_buffer(v->ridge, &p->base);
	}
	wlr_buffer_drop(&p->base);
	wlr_scene_buffer_set_dest_size(v->ridge, v->box.width, rh);
	wlr_scene_node_set_position(&v->ridge->node, 0, 0);
	wlr_scene_node_set_enabled(&v->ridge->node, true);
	wlr_scene_node_raise_to_top(&v->ridge->node);
}
