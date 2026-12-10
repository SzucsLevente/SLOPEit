// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * libstrata-draw: CPU drawing for every STRATA surface (compositor ridges,
 * shell, lock screen, greeter). pixman for fills and glyph blending, fcft for
 * fonts, and a small set of anti-aliased vector primitives for the 1.5 px
 * line icons of DESIGN.md §5.3. Colours are 0xAARRGGBB with straight alpha;
 * canvases hold premultiplied ARGB8888 (pixman a8r8g8b8 == DRM/wl_shm ARGB8888).
 */
#ifndef STRATA_DRAW_H
#define STRATA_DRAW_H

#include <pixman.h>
#include <stdbool.h>
#include <stdint.h>

struct fcft_font;

struct sd_canvas {
	pixman_image_t *img;
	uint32_t *data;
	int width, height;  /* pixels */
	int stride;         /* bytes */
	int scale;          /* buffer scale; drawing helpers take logical px * scale */
};

/* Wrap existing pixel memory (an shm buffer, a wlr_buffer). */
void sd_canvas_wrap(struct sd_canvas *c, void *data, int width, int height, int stride, int scale);
void sd_canvas_finish(struct sd_canvas *c);

void sd_init(void);
void sd_finish(void);
/* Font FAMILY at PX pixels (already multiplied by the scale). Cached. */
struct fcft_font *sd_font(const char *family, int px);

/* ---- fills ---- */
void sd_clear(struct sd_canvas *c);                                     /* transparent */
void sd_fill(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h);  /* replace */
void sd_blend(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h); /* over */
/* Rectangle with STRATA's 45° cut on the top-left corner. */
void sd_chamfer_fill(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h, int cut);
void sd_chamfer_outline(struct sd_canvas *c, uint32_t argb, int x, int y, int w, int h, int cut, double lw);

/* ---- anti-aliased strokes (coordinates in pixels, may be fractional) ---- */
void sd_line(struct sd_canvas *c, double x0, double y0, double x1, double y1, double lw, uint32_t argb);
void sd_rect_outline(struct sd_canvas *c, double x, double y, double w, double h, double lw, uint32_t argb);
void sd_circle(struct sd_canvas *c, double cx, double cy, double r, double lw, uint32_t argb);
void sd_arc(struct sd_canvas *c, double cx, double cy, double r, double a0, double a1, double lw, uint32_t argb);
void sd_disc(struct sd_canvas *c, double cx, double cy, double r, uint32_t argb);

/* ---- text ---- */
int sd_text_width(struct fcft_font *f, const char *utf8);
/* Baseline that centres the font vertically in a box starting at Y of height H. */
int sd_baseline(struct fcft_font *f, int y, int h);
/* Draw at (x, baseline), at most MAXW px wide (ellipsis when cut); returns width. */
int sd_text(struct sd_canvas *c, struct fcft_font *f, int x, int baseline, uint32_t argb,
	    const char *utf8, int maxw);
/* Draw right-aligned so the text ends at X_RIGHT. */
int sd_text_right(struct sd_canvas *c, struct fcft_font *f, int x_right, int baseline, uint32_t argb,
		  const char *utf8, int maxw);
int sd_utf8_next(const char *s, uint32_t *cp);

/* ---- icons: drawn in a SIZE x SIZE box at (x, y), stroke LW (pixels) ---- */
enum sd_icon {
	SD_ICON_LENS, SD_ICON_CONTEXT, SD_ICON_NETWORK, SD_ICON_NETWORK_OFF, SD_ICON_WIRED,
	SD_ICON_SOUND, SD_ICON_SOUND_MUTED, SD_ICON_BELL, SD_ICON_PAIR, SD_ICON_FLOAT, SD_ICON_FILL,
	SD_ICON_CLOSE, SD_ICON_PLUS, SD_ICON_CHEVRON, SD_ICON_POWER, SD_ICON_LOCK, SD_ICON_SLEEP,
	SD_ICON_RESTART, SD_ICON_LOGOUT, SD_ICON_CHECK, SD_ICON_BRIGHTNESS, SD_ICON_BLUETOOTH,
	SD_ICON_DND, SD_ICON_BATTERY,
};
/* LEVEL is used by SD_ICON_NETWORK (0..4 bars) and SD_ICON_BATTERY (0..100). */
void sd_icon(struct sd_canvas *c, enum sd_icon icon, double x, double y, double size, double lw,
	     uint32_t argb, int level);

#endif
