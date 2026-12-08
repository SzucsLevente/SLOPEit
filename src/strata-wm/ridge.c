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

/* ------------------------------------------------------------- drawing */

static pixman_color_t pcolor(uint32_t argb)
{
	double a = strata_a(argb);
	return (pixman_color_t){
		.red = (uint16_t)(strata_r(argb) * a * 0xffff),
		.green = (uint16_t)(strata_g(argb) * a * 0xffff),
		.blue = (uint16_t)(strata_b(argb) * a * 0xffff),
		.alpha = (uint16_t)(a * 0xffff),
	};
}

static void fill(pixman_image_t *img, uint32_t argb, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	pixman_color_t c = pcolor(argb);
	pixman_box32_t box = { x, y, x + w, y + h };
	pixman_image_fill_boxes(PIXMAN_OP_SRC, img, &c, 1, &box);
}

/* Anti-aliased line by distance to the segment: good enough for the 10 px
 * control glyphs, and simple. Blends OVER the existing pixels. */
static void line_aa(struct pbuf *p, double x0, double y0, double x1, double y1, double width, uint32_t argb)
{
	int w = pixman_image_get_width(p->img), h = pixman_image_get_height(p->img);
	int minx = (int)floor(fmin(x0, x1) - width), maxx = (int)ceil(fmax(x0, x1) + width);
	int miny = (int)floor(fmin(y0, y1) - width), maxy = (int)ceil(fmax(y0, y1) + width);
	double dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	uint32_t *px = p->data;
	for (int y = miny < 0 ? 0 : miny; y <= maxy && y < h; y++)
		for (int x = minx < 0 ? 0 : minx; x <= maxx && x < w; x++) {
			double cx = x + 0.5, cy = y + 0.5;
			double t = len2 > 0 ? ((cx - x0) * dx + (cy - y0) * dy) / len2 : 0;
			t = fmax(0, fmin(1, t));
			double ex = x0 + t * dx - cx, ey = y0 + t * dy - cy;
			double cov = fmin(1.0, fmax(0.0, width / 2 + 0.5 - sqrt(ex * ex + ey * ey)));
			if (cov <= 0)
				continue;
			double a = strata_a(argb) * cov;
			uint32_t d = px[y * (p->stride / 4) + x];
			double da = ((d >> 24) & 0xff) / 255.0;
			double r = strata_r(argb) * a + ((d >> 16) & 0xff) / 255.0 * (1 - a);
			double g = strata_g(argb) * a + ((d >> 8) & 0xff) / 255.0 * (1 - a);
			double b = strata_b(argb) * a + (d & 0xff) / 255.0 * (1 - a);
			double oa = a + da * (1 - a);
			px[y * (p->stride / 4) + x] = ((uint32_t)lround(oa * 255) << 24) |
				((uint32_t)lround(r * 255) << 16) | ((uint32_t)lround(g * 255) << 8) |
				(uint32_t)lround(b * 255);
		}
}

static void rect_outline(struct pbuf *p, double x, double y, double w, double h, double lw, uint32_t c)
{
	line_aa(p, x, y, x + w, y, lw, c);
	line_aa(p, x + w, y, x + w, y + h, lw, c);
	line_aa(p, x + w, y + h, x, y + h, lw, c);
	line_aa(p, x, y + h, x, y, lw, c);
}

/* ------------------------------------------------------------------ fonts */

struct font_entry {
	char name[96];
	int px;
	struct fcft_font *font;
};

static struct font_entry fonts[16];
static size_t nfonts;

void draw_init(void)
{
	fcft_init(FCFT_LOG_COLORIZE_NEVER, false, FCFT_LOG_CLASS_ERROR);
}

void draw_finish(void)
{
	for (size_t i = 0; i < nfonts; i++)
		fcft_destroy(fonts[i].font);
	nfonts = 0;
	fcft_fini();
}

static struct fcft_font *font_get(const char *family, int px)
{
	for (size_t i = 0; i < nfonts; i++)
		if (fonts[i].px == px && strcmp(fonts[i].name, family) == 0)
			return fonts[i].font;
	const char *names[] = { family, "DejaVu Sans", "sans-serif" };
	char attrs[64];
	snprintf(attrs, sizeof attrs, "pixelsize=%d", px);
	struct fcft_font *f = fcft_from_name(3, names, attrs);
	if (!f)
		return NULL;
	if (nfonts == sizeof fonts / sizeof fonts[0]) {
		fcft_destroy(fonts[0].font);
		memmove(fonts, fonts + 1, sizeof fonts[0] * (nfonts - 1));
		nfonts--;
	}
	fonts[nfonts] = (struct font_entry){ .px = px, .font = f };
	snprintf(fonts[nfonts].name, sizeof fonts[nfonts].name, "%s", family);
	nfonts++;
	return f;
}

/* Decode one UTF-8 code point; returns bytes consumed (>= 1). */
static int utf8_next(const char *s, uint32_t *cp)
{
	const unsigned char *u = (const unsigned char *)s;
	if (u[0] < 0x80) { *cp = u[0]; return 1; }
	if ((u[0] & 0xe0) == 0xc0 && (u[1] & 0xc0) == 0x80) {
		*cp = ((uint32_t)(u[0] & 0x1f) << 6) | (u[1] & 0x3f);
		return 2;
	}
	if ((u[0] & 0xf0) == 0xe0 && (u[1] & 0xc0) == 0x80 && (u[2] & 0xc0) == 0x80) {
		*cp = ((uint32_t)(u[0] & 0x0f) << 12) | ((uint32_t)(u[1] & 0x3f) << 6) | (u[2] & 0x3f);
		return 3;
	}
	if ((u[0] & 0xf8) == 0xf0 && (u[1] & 0xc0) == 0x80 && (u[2] & 0xc0) == 0x80 && (u[3] & 0xc0) == 0x80) {
		*cp = ((uint32_t)(u[0] & 0x07) << 18) | ((uint32_t)(u[1] & 0x3f) << 12) |
		      ((uint32_t)(u[2] & 0x3f) << 6) | (u[3] & 0x3f);
		return 4;
	}
	*cp = 0xfffd;
	return 1;
}

static int text_width(struct fcft_font *f, const char *s)
{
	int w = 0;
	uint32_t prev = 0, cp;
	for (const char *p = s; *p; ) {
		p += utf8_next(p, &cp);
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(f, cp, FCFT_SUBPIXEL_NONE);
		if (!g)
			continue;
		long kx = 0;
		if (prev && fcft_kerning(f, prev, cp, &kx, NULL))
			w += (int)kx;
		w += g->advance.x;
		prev = cp;
	}
	return w;
}

/* Draw S at (x, baseline), at most MAXW px wide; cut with an ellipsis. */
static int draw_text(pixman_image_t *img, struct fcft_font *f, int x, int baseline, uint32_t argb,
		     const char *s, int maxw)
{
	pixman_color_t c = pcolor(argb);
	pixman_image_t *solid = pixman_image_create_solid_fill(&c);
	const struct fcft_glyph *ell = fcft_rasterize_char_utf32(f, 0x2026, FCFT_SUBPIXEL_NONE);
	int ellw = ell ? ell->advance.x : 0;
	bool cut = text_width(f, s) > maxw;
	int pen = x, limit = x + maxw - (cut ? ellw : 0);
	uint32_t prev = 0, cp;
	for (const char *p = s; *p; ) {
		p += utf8_next(p, &cp);
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(f, cp, FCFT_SUBPIXEL_NONE);
		if (!g)
			continue;
		long kx = 0;
		if (prev && fcft_kerning(f, prev, cp, &kx, NULL))
			pen += (int)kx;
		if (pen + g->advance.x > limit)
			break;
		if (g->is_color_glyph)
			pixman_image_composite32(PIXMAN_OP_OVER, g->pix, NULL, img, 0, 0, 0, 0,
						 pen + g->x, baseline - g->y, g->width, g->height);
		else
			pixman_image_composite32(PIXMAN_OP_OVER, solid, g->pix, img, 0, 0, 0, 0,
						 pen + g->x, baseline - g->y, g->width, g->height);
		pen += g->advance.x;
		prev = cp;
	}
	if (cut && ell)
		pixman_image_composite32(PIXMAN_OP_OVER, solid, ell->pix, img, 0, 0, 0, 0,
					 pen + ell->x, baseline - ell->y, ell->width, ell->height);
	pixman_image_unref(solid);
	return pen - x;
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
	uint32_t accent = t->color[STRATA_COLOR_ACCENT];
	uint32_t line = t->color[STRATA_COLOR_LINE];
	uint32_t bg = t->color[STRATA_COLOR_RIDGE];

	if (!v->ssd) {
		/* Client draws its own title bar: a 4 px tag strip keeps the
		 * focus colour in the same place (DESIGN.md §4). */
		fill(p->img, focused ? accent : line, 0, 0, W, H);
	} else {
		fill(p->img, bg, 0, 0, W, H);
		if (v->floating && !v->fullscreen) {
			/* 45° chamfer on the top-left corner of floating surfaces. */
			int c = t->chamfer * scale;
			for (int y = 0; y < c && y < H; y++)
				fill(p->img, 0x00000000, 0, y, c - y, 1);
		}
		int lw = (focused ? t->focus_line : t->line) * scale;
		fill(p->img, focused ? accent : line, 0, H - lw, W, lw);

		uint32_t tag_c = v->attention ? t->color[STRATA_COLOR_WARN]
				 : focused ? accent : t->color[STRATA_COLOR_MUTED];
		uint32_t text_c = focused ? t->color[STRATA_COLOR_TEXT] : t->color[STRATA_COLOR_MUTED];
		struct fcft_font *mono = font_get(t->font_mono, t->label_size * scale);
		struct fcft_font *sans = font_get(t->font_sans, t->title_size * scale);
		int x = (TAG_PAD + (v->floating ? t->chamfer / 2 : 0)) * scale;
		int avail_h = H - lw;
		if (mono) {
			int base = (avail_h + mono->ascent - mono->descent) / 2;
			x += draw_text(p->img, mono, x, base, tag_c, tag, 40 * scale) + 10 * scale;
		}
		int controls = 3 * BTN_W * scale;
		if (sans) {
			int base = (avail_h + sans->ascent - sans->descent) / 2;
			draw_text(p->img, sans, x, base, text_c, title, W - x - controls - 8 * scale);
		}

		/* Controls, drawn as 1.5 px strokes so they stay crisp at any scale. */
		double sw = 1.5 * scale, g = 10.0 * scale, cy = (avail_h - g) / 2.0;
		uint32_t ic = focused ? t->color[STRATA_COLOR_TEXT] : t->color[STRATA_COLOR_MUTED];
		double bx = W - 3 * BTN_W * scale + (BTN_W * scale - g) / 2.0;
		rect_outline(p, bx, cy, g, g, sw, ic);                    /* ◫ pair */
		line_aa(p, bx + g / 2, cy, bx + g / 2, cy + g, sw, ic);
		bx += BTN_W * scale;
		if (v->floating) {                                          /* fill */
			rect_outline(p, bx, cy, g, g, sw, ic);
			line_aa(p, bx, cy + 2.5 * scale, bx + g, cy + 2.5 * scale, sw, ic);
		} else {                                                    /* float */
			rect_outline(p, bx, cy + 3 * scale, g - 3 * scale, g - 3 * scale, sw, ic);
			line_aa(p, bx + 3 * scale, cy, bx + g, cy, sw, ic);
			line_aa(p, bx + g, cy, bx + g, cy + g - 3 * scale, sw, ic);
		}
		bx += BTN_W * scale;
		line_aa(p, bx, cy, bx + g, cy + g, sw, ic);                 /* ✕ close */
		line_aa(p, bx + g, cy, bx, cy + g, sw, ic);
	}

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
