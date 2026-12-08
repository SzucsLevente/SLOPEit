// SPDX-License-Identifier: GPL-3.0-or-later
/* Theme tokens (theme/themes/NAME.theme) and colour helpers. */
#define _GNU_SOURCE
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "strata.h"

const char *const strata_color_names[STRATA_COLOR_COUNT] = {
	"void", "base", "raise", "ridge", "line", "text", "muted", "faint",
	"ok", "warn", "crit", "accent",
};

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	c = tolower(c);
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

bool strata_parse_color(const char *s, uint32_t *argb)
{
	if (!s || s[0] != '#')
		return false;
	size_t n = strlen(s + 1);
	if (n != 6 && n != 8)
		return false;
	uint32_t v = 0;
	for (size_t i = 1; i <= n; i++) {
		int h = hexval((unsigned char)s[i]);
		if (h < 0)
			return false;
		v = (v << 4) | (uint32_t)h;
	}
	/* #RRGGBB is opaque; #RRGGBBAA carries alpha last (CSS order). */
	*argb = n == 6 ? (0xff000000u | v) : ((v & 0xff) << 24) | (v >> 8);
	return true;
}

static double lin(double c)
{
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

double strata_luminance(uint32_t c)
{
	return 0.2126 * lin(strata_r(c)) + 0.7152 * lin(strata_g(c)) + 0.0722 * lin(strata_b(c));
}

double strata_contrast(uint32_t a, uint32_t b)
{
	double la = strata_luminance(a), lb = strata_luminance(b);
	if (la < lb) {
		double t = la;
		la = lb;
		lb = t;
	}
	return (la + 0.05) / (lb + 0.05);
}

uint32_t strata_mix(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0;
	for (int shift = 0; shift <= 24; shift += 8) {
		double x = (a >> shift) & 0xff, y = (b >> shift) & 0xff;
		out |= (uint32_t)lround(x + (y - x) * t) << shift;
	}
	return out;
}

static const char *tok(const struct strata_theme *t, const char *section, const char *key)
{
	return strata_ini_get(&t->tokens, section, key);
}

static int tok_int(const struct strata_theme *t, const char *section, const char *key, int fb)
{
	return strata_parse_int(tok(t, section, key), fb, 0, 10000);
}

int strata_theme_load(struct strata_theme *t, const char *id, const char *accent, char *err, size_t errlen)
{
	memset(t, 0, sizeof *t);
	char rel[160], path[4096];
	snprintf(rel, sizeof rel, "themes/%s.theme", id && *id ? id : "basalt");
	if (!strata_find_data_file(rel, path, sizeof path) || strata_ini_load(&t->tokens, path) < 0) {
		if (err)
			snprintf(err, errlen, "theme '%s' not found in the STRATA data directories", id);
		return -1;
	}
	snprintf(t->id, sizeof t->id, "%s", id && *id ? id : "basalt");
	snprintf(t->name, sizeof t->name, "%s", tok(t, "theme", "name") ? tok(t, "theme", "name") : t->id);
	const char *variant = tok(t, "theme", "variant");
	t->dark = !variant || strcmp(variant, "light") != 0;

	for (int i = 0; i < STRATA_COLOR_ACCENT; i++) {
		if (!strata_parse_color(tok(t, "color", strata_color_names[i]), &t->color[i])) {
			if (err)
				snprintf(err, errlen, "%s: [color] %s missing or invalid", path, strata_color_names[i]);
			strata_ini_finish(&t->tokens);
			return -1;
		}
	}
	const char *acc = accent && *accent ? accent : tok(t, "theme", "default-accent");
	if (!acc || !strata_parse_color(tok(t, "accent", acc), &t->color[STRATA_COLOR_ACCENT])) {
		const char *def = tok(t, "theme", "default-accent");
		if (!def || !strata_parse_color(tok(t, "accent", def), &t->color[STRATA_COLOR_ACCENT])) {
			if (err)
				snprintf(err, errlen, "%s: no usable accent colour", path);
			strata_ini_finish(&t->tokens);
			return -1;
		}
		acc = def;
	}
	snprintf(t->accent_name, sizeof t->accent_name, "%s", acc);

	snprintf(t->font_sans, sizeof t->font_sans, "%s", tok(t, "font", "sans") ? tok(t, "font", "sans") : "sans-serif");
	snprintf(t->font_mono, sizeof t->font_mono, "%s", tok(t, "font", "mono") ? tok(t, "font", "mono") : "monospace");
	t->font_size = tok_int(t, "font", "size", 13);
	t->label_size = tok_int(t, "font", "label-size", 11);
	t->title_size = tok_int(t, "font", "title-size", 12);
	t->lens_size = tok_int(t, "font", "lens-size", 18);
	t->clock_size = tok_int(t, "font", "clock-size", 64);

	t->grid = tok_int(t, "shape", "grid", 4);
	t->line = tok_int(t, "shape", "line", 1);
	t->focus_line = tok_int(t, "shape", "focus-line", 2);
	t->chamfer = tok_int(t, "shape", "chamfer", 8);
	t->shelf = tok_int(t, "shape", "shelf", 4);
	t->spine = tok_int(t, "shape", "spine", 36);
	t->spine_compact = tok_int(t, "shape", "spine-compact", 30);
	t->ridge = tok_int(t, "shape", "ridge", 24);
	t->ridge_compact = tok_int(t, "shape", "ridge-compact", 20);
	t->row = tok_int(t, "shape", "row", 24);
	t->panel_padding = tok_int(t, "shape", "panel-padding", 12);

	t->motion.lens_open = tok_int(t, "motion", "lens-open", 120);
	t->motion.lens_close = tok_int(t, "motion", "lens-close", 90);
	t->motion.panel_in = tok_int(t, "motion", "panel-in", 150);
	t->motion.panel_out = tok_int(t, "motion", "panel-out", 120);
	t->motion.toast_in = tok_int(t, "motion", "toast-in", 150);
	t->motion.toast_out = tok_int(t, "motion", "toast-out", 120);
	t->motion.level = tok_int(t, "motion", "level", 180);
	t->motion.window_open = tok_int(t, "motion", "window-open", 120);
	t->motion.window_close = tok_int(t, "motion", "window-close", 90);
	t->motion.layout = tok_int(t, "motion", "layout", 150);
	t->motion.dim_alpha = strata_parse_double(tok(t, "motion", "dim-alpha"), 0.55, 0.0, 1.0);
	return 0;
}

void strata_theme_finish(struct strata_theme *t)
{
	strata_ini_finish(&t->tokens);
}

double strata_theme_min_contrast(const struct strata_theme *t, const char **worst)
{
	static const struct { int fg, bg; const char *what; } pairs[] = {
		{ STRATA_COLOR_TEXT, STRATA_COLOR_BASE, "text on base" },
		{ STRATA_COLOR_TEXT, STRATA_COLOR_RAISE, "text on raise" },
		{ STRATA_COLOR_TEXT, STRATA_COLOR_RIDGE, "text on ridge" },
		{ STRATA_COLOR_MUTED, STRATA_COLOR_RAISE, "muted on raise" },
		{ STRATA_COLOR_MUTED, STRATA_COLOR_VOID, "muted on void" },
		{ STRATA_COLOR_ACCENT, STRATA_COLOR_RAISE, "accent on raise" },
		{ STRATA_COLOR_ACCENT, STRATA_COLOR_BASE, "accent on base" },
		{ STRATA_COLOR_WARN, STRATA_COLOR_VOID, "warn on void" },
		{ STRATA_COLOR_CRIT, STRATA_COLOR_VOID, "crit on void" },
	};
	double min = 1e9;
	for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
		double c = strata_contrast(t->color[pairs[i].fg], t->color[pairs[i].bg]);
		if (c < min) {
			min = c;
			if (worst)
				*worst = pairs[i].what;
		}
	}
	return min;
}
