// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <fcft/fcft.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "draw.h"

static inline double ch_a(uint32_t c) { return ((c >> 24) & 0xff) / 255.0; }
static inline double ch_r(uint32_t c) { return ((c >> 16) & 0xff) / 255.0; }
static inline double ch_g(uint32_t c) { return ((c >> 8) & 0xff) / 255.0; }
static inline double ch_b(uint32_t c) { return (c & 0xff) / 255.0; }

void sd_canvas_wrap(struct sd_canvas *c, void *data, int width, int height, int stride, int scale)
{
	c->data = data;
	c->width = width;
	c->height = height;
	c->stride = stride;
	c->scale = scale > 0 ? scale : 1;
	c->img = pixman_image_create_bits_no_clear(PIXMAN_a8r8g8b8, width, height, data, stride);
}

void sd_canvas_finish(struct sd_canvas *c)
{
	if (c->img)
		pixman_image_unref(c->img);
	c->img = NULL;
}

static pixman_color_t pcolor(uint32_t argb)
{
	double a = ch_a(argb);
	return (pixman_color_t){
		.red = (uint16_t)(ch_r(argb) * a * 0xffff),
		.green = (uint16_t)(ch_g(argb) * a * 0xffff),
		.blue = (uint16_t)(ch_b(argb) * a * 0xffff),
		.alpha = (uint16_t)(a * 0xffff),
	};
}

void sd_clear(struct sd_canvas *c)
{
	memset(c->data, 0, (size_t)c->stride * (size_t)c->height);
}

static void boxes(struct sd_canvas *c, pixman_op_t op, uint32_t argb, int x, int y, int w, int h)
{
	/* pixman's solid fill fast paths do not clip: clip here, so callers can
	 * draw rows that run past the edge (scrolled lists, long bars). */
	int x1 = x + w, y1 = y + h;
	x = x < 0 ? 0 : x;
	y = y < 0 ? 0 : y;
	x1 = x1 > c->width ? c->width : x1;
	y1 = y1 > c->height ? c->height : y1;
	if (x1 <= x || y1 <= y)
		return;
	pixman_color_t col = pcolor(argb);
	pixman_box32_t box = { x, y, x1, y1 };
	pixman_image_fill_boxes(op, c->img, &col, 1, &box);
}

void sd_fill(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h)
{
	boxes(c, PIXMAN_OP_SRC, argb, x, y, w, h);
}

void sd_blend(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h)
{
	boxes(c, PIXMAN_OP_OVER, argb, x, y, w, h);
}

void sd_chamfer_fill(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h, int cut)
{
	if (cut > h) cut = h;
	if (cut > w) cut = w;
	for (int r = 0; r < cut; r++)
		sd_fill(c, argb, x + cut - r, y + r, w - (cut - r), 1);
	sd_fill(c, argb, x, y + cut, w, h - cut);
}

/* Blend one pixel with coverage COV (0..1). */
static inline void plot(struct sd_canvas *c, int x, int y, uint32_t argb, double cov)
{
	if (x < 0 || y < 0 || x >= c->width || y >= c->height || cov <= 0)
		return;
	if (cov > 1)
		cov = 1;
	uint32_t *px = &c->data[y * (c->stride / 4) + x];
	double a = ch_a(argb) * cov, inv = 1 - a;
	uint32_t d = *px;
	double da = ((d >> 24) & 0xff) / 255.0;
	double r = ch_r(argb) * a + ((d >> 16) & 0xff) / 255.0 * inv;
	double g = ch_g(argb) * a + ((d >> 8) & 0xff) / 255.0 * inv;
	double b = ch_b(argb) * a + (d & 0xff) / 255.0 * inv;
	double oa = a + da * inv;
	*px = ((uint32_t)lround(oa * 255) << 24) | ((uint32_t)lround(r * 255) << 16) |
	      ((uint32_t)lround(g * 255) << 8) | (uint32_t)lround(b * 255);
}

void sd_line(struct sd_canvas *c, double x0, double y0, double x1, double y1, double lw, uint32_t argb)
{
	int minx = (int)floor(fmin(x0, x1) - lw), maxx = (int)ceil(fmax(x0, x1) + lw);
	int miny = (int)floor(fmin(y0, y1) - lw), maxy = (int)ceil(fmax(y0, y1) + lw);
	double dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	for (int y = miny; y <= maxy; y++)
		for (int x = minx; x <= maxx; x++) {
			double cx = x + 0.5, cy = y + 0.5;
			double t = len2 > 0 ? ((cx - x0) * dx + (cy - y0) * dy) / len2 : 0;
			t = fmax(0, fmin(1, t));
			double ex = x0 + t * dx - cx, ey = y0 + t * dy - cy;
			plot(c, x, y, argb, lw / 2 + 0.5 - sqrt(ex * ex + ey * ey));
		}
}

void sd_rect_outline(struct sd_canvas *c, double x, double y, double w, double h, double lw, uint32_t argb)
{
	sd_line(c, x, y, x + w, y, lw, argb);
	sd_line(c, x + w, y, x + w, y + h, lw, argb);
	sd_line(c, x + w, y + h, x, y + h, lw, argb);
	sd_line(c, x, y + h, x, y, lw, argb);
}

void sd_chamfer_outline(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h, int cut, double lw)
{
	double o = lw / 2;
	sd_line(c, x + cut, y + o, x + w - o, y + o, lw, argb);
	sd_line(c, x + w - o, y + o, x + w - o, y + h - o, lw, argb);
	sd_line(c, x + w - o, y + h - o, x + o, y + h - o, lw, argb);
	sd_line(c, x + o, y + h - o, x + o, y + cut, lw, argb);
	sd_line(c, x + o, y + cut, x + cut, y + o, lw, argb);
}

void sd_arc(struct sd_canvas *c, double cx, double cy, double r, double a0, double a1, double lw, uint32_t argb)
{
	int minx = (int)floor(cx - r - lw), maxx = (int)ceil(cx + r + lw);
	int miny = (int)floor(cy - r - lw), maxy = (int)ceil(cy + r + lw);
	bool full = a1 - a0 >= 2 * M_PI - 1e-6;
	for (int y = miny; y <= maxy; y++)
		for (int x = minx; x <= maxx; x++) {
			double px = x + 0.5 - cx, py = y + 0.5 - cy;
			if (!full) {
				double ang = atan2(py, px);
				while (ang < a0) ang += 2 * M_PI;
				while (ang > a0 + 2 * M_PI) ang -= 2 * M_PI;
				if (ang > a1)
					continue;
			}
			double d = fabs(sqrt(px * px + py * py) - r);
			plot(c, x, y, argb, lw / 2 + 0.5 - d);
		}
}

void sd_circle(struct sd_canvas *c, double cx, double cy, double r, double lw, uint32_t argb)
{
	sd_arc(c, cx, cy, r, 0, 2 * M_PI, lw, argb);
}

void sd_disc(struct sd_canvas *c, double cx, double cy, double r, uint32_t argb)
{
	for (int y = (int)floor(cy - r - 1); y <= (int)ceil(cy + r + 1); y++)
		for (int x = (int)floor(cx - r - 1); x <= (int)ceil(cx + r + 1); x++) {
			double px = x + 0.5 - cx, py = y + 0.5 - cy;
			plot(c, x, y, argb, r + 0.5 - sqrt(px * px + py * py));
		}
}

/* ------------------------------------------------------------------ fonts */

struct font_entry {
	char name[96];
	int px;
	struct fcft_font *font;
};
static struct font_entry fonts[24];
static size_t nfonts;

void sd_init(void)
{
	static bool done;
	if (!done)
		fcft_init(FCFT_LOG_COLORIZE_NEVER, false, FCFT_LOG_CLASS_ERROR);
	done = true;
}

void sd_finish(void)
{
	for (size_t i = 0; i < nfonts; i++)
		fcft_destroy(fonts[i].font);
	nfonts = 0;
	fcft_fini();
}

struct fcft_font *sd_font(const char *family, int px)
{
	if (px < 4)
		px = 4;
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

int sd_utf8_next(const char *s, uint32_t *cp)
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

int sd_text_width(struct fcft_font *f, const char *s)
{
	if (!f || !s)
		return 0;
	int w = 0;
	uint32_t prev = 0, cp;
	for (const char *p = s; *p; ) {
		p += sd_utf8_next(p, &cp);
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

int sd_baseline(struct fcft_font *f, int y, int h)
{
	return f ? y + (h + f->ascent - f->descent) / 2 : y + h;
}

int sd_text(struct sd_canvas *c, struct fcft_font *f, int x, int baseline, uint32_t argb, const char *s, int maxw)
{
	if (!f || !s || maxw <= 0)
		return 0;
	pixman_color_t col = pcolor(argb);
	pixman_image_t *solid = pixman_image_create_solid_fill(&col);
	const struct fcft_glyph *ell = fcft_rasterize_char_utf32(f, 0x2026, FCFT_SUBPIXEL_NONE);
	int ellw = ell ? ell->advance.x : 0;
	bool cut = sd_text_width(f, s) > maxw;
	int pen = x, limit = x + maxw - (cut ? ellw : 0);
	uint32_t prev = 0, cp;
	for (const char *p = s; *p; ) {
		p += sd_utf8_next(p, &cp);
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(f, cp, FCFT_SUBPIXEL_NONE);
		if (!g)
			continue;
		long kx = 0;
		if (prev && fcft_kerning(f, prev, cp, &kx, NULL))
			pen += (int)kx;
		if (pen + g->advance.x > limit)
			break;
		if (g->is_color_glyph)
			pixman_image_composite32(PIXMAN_OP_OVER, g->pix, NULL, c->img, 0, 0, 0, 0,
						 pen + g->x, baseline - g->y, g->width, g->height);
		else
			pixman_image_composite32(PIXMAN_OP_OVER, solid, g->pix, c->img, 0, 0, 0, 0,
						 pen + g->x, baseline - g->y, g->width, g->height);
		pen += g->advance.x;
		prev = cp;
	}
	if (cut && ell)
		pixman_image_composite32(PIXMAN_OP_OVER, solid, ell->pix, c->img, 0, 0, 0, 0,
					 pen + ell->x, baseline - ell->y, ell->width, ell->height);
	pixman_image_unref(solid);
	return pen - x + (cut ? ellw : 0);
}

int sd_text_right(struct sd_canvas *c, struct fcft_font *f, int x_right, int baseline, uint32_t argb,
		  const char *s, int maxw)
{
	int w = sd_text_width(f, s);
	if (w > maxw)
		w = maxw;
	return sd_text(c, f, x_right - w, baseline, argb, s, maxw);
}

/* ------------------------------------------------------------------ icons */

void sd_icon(struct sd_canvas *c, enum sd_icon icon, double x, double y, double s, double lw,
	     uint32_t col, int level)
{
	double cx = x + s / 2, cy = y + s / 2, u = s / 10.0; /* icon grid: 10 units */
	switch (icon) {
	case SD_ICON_LENS:
		sd_circle(c, x + 4.2 * u, y + 4.2 * u, 3.2 * u, lw, col);
		sd_line(c, x + 6.6 * u, y + 6.6 * u, x + 9.4 * u, y + 9.4 * u, lw, col);
		break;
	case SD_ICON_CONTEXT:
		sd_rect_outline(c, x + 0.5 * u, y + 1 * u, 9 * u, 8 * u, lw, col);
		sd_fill(c, col, (int)(x + 0.5 * u), (int)(y + 1 * u), (int)(3.5 * u), (int)(8 * u));
		break;
	case SD_ICON_NETWORK:
	case SD_ICON_NETWORK_OFF: {
		/* Four bars rising left to right; unlit bars are drawn faint. */
		uint32_t faint = (col & 0x00ffffff) | ((uint32_t)(ch_a(col) * 0.3 * 255) << 24);
		for (int i = 0; i < 4; i++) {
			double bh = (2.5 + 2.2 * i) * u;
			uint32_t bc = (icon == SD_ICON_NETWORK && i < level) ? col : faint;
			sd_fill(c, bc, (int)(x + (0.5 + 2.4 * i) * u), (int)(y + 9.5 * u - bh), (int)(1.6 * u + 0.5), (int)bh);
		}
		if (icon == SD_ICON_NETWORK_OFF)
			sd_line(c, x + 1 * u, y + 1 * u, x + 9 * u, y + 9 * u, lw, col);
		break;
	}
	case SD_ICON_WIRED:
		sd_rect_outline(c, x + 3 * u, y + 1 * u, 4 * u, 3 * u, lw, col);
		sd_line(c, cx, y + 4 * u, cx, y + 6 * u, lw, col);
		sd_line(c, x + 1.5 * u, y + 6 * u, x + 8.5 * u, y + 6 * u, lw, col);
		sd_line(c, x + 1.5 * u, y + 6 * u, x + 1.5 * u, y + 9 * u, lw, col);
		sd_line(c, x + 8.5 * u, y + 6 * u, x + 8.5 * u, y + 9 * u, lw, col);
		break;
	case SD_ICON_SOUND:
	case SD_ICON_SOUND_MUTED:
		sd_line(c, x + 1 * u, y + 3.5 * u, x + 3 * u, y + 3.5 * u, lw, col);
		sd_line(c, x + 1 * u, y + 3.5 * u, x + 1 * u, y + 6.5 * u, lw, col);
		sd_line(c, x + 1 * u, y + 6.5 * u, x + 3 * u, y + 6.5 * u, lw, col);
		sd_line(c, x + 3 * u, y + 3.5 * u, x + 5.5 * u, y + 1 * u, lw, col);
		sd_line(c, x + 3 * u, y + 6.5 * u, x + 5.5 * u, y + 9 * u, lw, col);
		sd_line(c, x + 5.5 * u, y + 1 * u, x + 5.5 * u, y + 9 * u, lw, col);
		if (icon == SD_ICON_SOUND) {
			sd_arc(c, x + 5.5 * u, cy, 2 * u, -0.9, 0.9, lw, col);
			sd_arc(c, x + 5.5 * u, cy, 3.8 * u, -0.9, 0.9, lw, col);
		} else {
			sd_line(c, x + 7 * u, y + 3.5 * u, x + 9.5 * u, y + 6.5 * u, lw, col);
			sd_line(c, x + 9.5 * u, y + 3.5 * u, x + 7 * u, y + 6.5 * u, lw, col);
		}
		break;
	case SD_ICON_BELL:
		sd_arc(c, cx, y + 4.5 * u, 3 * u, M_PI, 2 * M_PI, lw, col);
		sd_line(c, x + 2 * u, y + 4.5 * u, x + 2 * u, y + 7.5 * u, lw, col);
		sd_line(c, x + 8 * u, y + 4.5 * u, x + 8 * u, y + 7.5 * u, lw, col);
		sd_line(c, x + 1 * u, y + 7.5 * u, x + 9 * u, y + 7.5 * u, lw, col);
		sd_line(c, x + 4 * u, y + 9 * u, x + 6 * u, y + 9 * u, lw, col);
		break;
	case SD_ICON_DND:
		sd_circle(c, cx, cy, 4 * u, lw, col);
		sd_line(c, x + 2.5 * u, cy, x + 7.5 * u, cy, lw, col);
		break;
	case SD_ICON_PAIR:
		sd_rect_outline(c, x, y, s, s, lw, col);
		sd_line(c, cx, y, cx, y + s, lw, col);
		break;
	case SD_ICON_FLOAT:
		sd_rect_outline(c, x, y + 3 * u, s - 3 * u, s - 3 * u, lw, col);
		sd_line(c, x + 3 * u, y, x + s, y, lw, col);
		sd_line(c, x + s, y, x + s, y + s - 3 * u, lw, col);
		break;
	case SD_ICON_FILL:
		sd_rect_outline(c, x, y, s, s, lw, col);
		sd_line(c, x, y + 2.5 * u, x + s, y + 2.5 * u, lw, col);
		break;
	case SD_ICON_CLOSE:
		sd_line(c, x, y, x + s, y + s, lw, col);
		sd_line(c, x + s, y, x, y + s, lw, col);
		break;
	case SD_ICON_PLUS:
		sd_line(c, cx, y + 1 * u, cx, y + 9 * u, lw, col);
		sd_line(c, x + 1 * u, cy, x + 9 * u, cy, lw, col);
		break;
	case SD_ICON_CHEVRON:
		sd_line(c, x + 3.5 * u, y + 2 * u, x + 6.5 * u, cy, lw, col);
		sd_line(c, x + 6.5 * u, cy, x + 3.5 * u, y + 8 * u, lw, col);
		break;
	case SD_ICON_POWER:
		sd_arc(c, cx, y + 5.5 * u, 3.8 * u, -M_PI / 2 + 0.6, 3 * M_PI / 2 - 0.6, lw, col);
		sd_line(c, cx, y + 0.5 * u, cx, y + 5 * u, lw, col);
		break;
	case SD_ICON_LOCK:
		sd_rect_outline(c, x + 1.5 * u, y + 4.5 * u, 7 * u, 5 * u, lw, col);
		sd_arc(c, cx, y + 4.5 * u, 2.3 * u, M_PI, 2 * M_PI, lw, col);
		break;
	case SD_ICON_SLEEP:
		sd_arc(c, cx, cy, 4 * u, M_PI / 4, 2 * M_PI - M_PI / 4, lw, col);
		sd_arc(c, x + 7.5 * u, y + 3 * u, 3 * u, M_PI / 2, M_PI, lw, col);
		break;
	case SD_ICON_RESTART:
		sd_arc(c, cx, cy, 4 * u, -M_PI / 2 + 0.5, 3 * M_PI / 2 - 0.2, lw, col);
		sd_line(c, cx, y + 1 * u, cx + 2 * u, y + 0.2 * u, lw, col);
		sd_line(c, cx, y + 1 * u, cx + 1.8 * u, y + 2.5 * u, lw, col);
		break;
	case SD_ICON_LOGOUT:
		sd_line(c, x + 1 * u, y + 1 * u, x + 1 * u, y + 9 * u, lw, col);
		sd_line(c, x + 1 * u, y + 1 * u, x + 5 * u, y + 1 * u, lw, col);
		sd_line(c, x + 1 * u, y + 9 * u, x + 5 * u, y + 9 * u, lw, col);
		sd_line(c, x + 3.5 * u, cy, x + 9.5 * u, cy, lw, col);
		sd_line(c, x + 7 * u, y + 2.8 * u, x + 9.5 * u, cy, lw, col);
		sd_line(c, x + 7 * u, y + 7.2 * u, x + 9.5 * u, cy, lw, col);
		break;
	case SD_ICON_CHECK:
		sd_line(c, x + 1 * u, y + 5 * u, x + 4 * u, y + 8 * u, lw, col);
		sd_line(c, x + 4 * u, y + 8 * u, x + 9 * u, y + 2 * u, lw, col);
		break;
	case SD_ICON_BRIGHTNESS:
		sd_circle(c, cx, cy, 2.2 * u, lw, col);
		for (int i = 0; i < 8; i++) {
			double a = i * M_PI / 4;
			sd_line(c, cx + cos(a) * 3.6 * u, cy + sin(a) * 3.6 * u, cx + cos(a) * 4.8 * u,
				cy + sin(a) * 4.8 * u, lw, col);
		}
		break;
	case SD_ICON_BLUETOOTH:
		sd_line(c, cx, y + 0.5 * u, cx, y + 9.5 * u, lw, col);
		sd_line(c, cx, y + 0.5 * u, x + 7.5 * u, y + 3 * u, lw, col);
		sd_line(c, x + 7.5 * u, y + 3 * u, x + 2.5 * u, y + 7 * u, lw, col);
		sd_line(c, cx, y + 9.5 * u, x + 7.5 * u, y + 7 * u, lw, col);
		sd_line(c, x + 7.5 * u, y + 7 * u, x + 2.5 * u, y + 3 * u, lw, col);
		break;
	case SD_ICON_BATTERY: {
		sd_rect_outline(c, x + 0.5 * u, y + 2.5 * u, 8 * u, 5 * u, lw, col);
		sd_fill(c, col, (int)(x + 8.5 * u), (int)(y + 4 * u), (int)(1 * u + 0.5), (int)(2 * u));
		double fw = 6.4 * u * (level < 0 ? 0 : level > 100 ? 1 : level / 100.0);
		sd_fill(c, col, (int)(x + 1.3 * u), (int)(y + 3.3 * u), (int)fw, (int)(3.4 * u));
		break;
	}
	}
}
