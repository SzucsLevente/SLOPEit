// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * libstrata: configuration, theme tokens and paths shared by STRATA's
 * compositor, shell and tools. Plain C, no dependencies beyond libc/libm.
 */
#ifndef STRATA_H
#define STRATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ INI */

struct strata_ini_entry {
	char *section;
	char *key;
	char *value;
};

struct strata_ini {
	struct strata_ini_entry *entries;
	size_t len, cap;
};

/* Parse PATH and merge it into INI; keys already present are replaced, so
 * loading defaults first and user files after gives user precedence.
 * Returns 0, or -1 if the file cannot be read (INI is left unchanged). */
int strata_ini_load(struct strata_ini *ini, const char *path);
int strata_ini_load_string(struct strata_ini *ini, const char *text, const char *origin);
const char *strata_ini_get(const struct strata_ini *ini, const char *section, const char *key);
void strata_ini_set(struct strata_ini *ini, const char *section, const char *key, const char *value);
void strata_ini_finish(struct strata_ini *ini);

bool strata_parse_bool(const char *s, bool fallback);
int strata_parse_int(const char *s, int fallback, int min, int max);
double strata_parse_double(const char *s, double fallback, double min, double max);

/* ---------------------------------------------------------------- colour */

/* Colours are stored as 0xAARRGGBB, straight (not premultiplied) alpha. */
bool strata_parse_color(const char *s, uint32_t *argb);
double strata_luminance(uint32_t argb);              /* WCAG relative luminance */
double strata_contrast(uint32_t a, uint32_t b);       /* WCAG contrast ratio */
uint32_t strata_mix(uint32_t a, uint32_t b, double t); /* t = 0 -> a, 1 -> b */
static inline double strata_r(uint32_t c) { return ((c >> 16) & 0xff) / 255.0; }
static inline double strata_g(uint32_t c) { return ((c >> 8) & 0xff) / 255.0; }
static inline double strata_b(uint32_t c) { return (c & 0xff) / 255.0; }
static inline double strata_a(uint32_t c) { return ((c >> 24) & 0xff) / 255.0; }

/* ----------------------------------------------------------------- theme */

enum strata_color_role {
	STRATA_COLOR_VOID,
	STRATA_COLOR_BASE,
	STRATA_COLOR_RAISE,
	STRATA_COLOR_RIDGE,
	STRATA_COLOR_LINE,
	STRATA_COLOR_TEXT,
	STRATA_COLOR_MUTED,
	STRATA_COLOR_FAINT,
	STRATA_COLOR_OK,
	STRATA_COLOR_WARN,
	STRATA_COLOR_CRIT,
	STRATA_COLOR_ACCENT,
	STRATA_COLOR_COUNT,
};

extern const char *const strata_color_names[STRATA_COLOR_COUNT];

struct strata_theme {
	char id[64];
	char name[96];
	bool dark;
	char accent_name[32];
	uint32_t color[STRATA_COLOR_COUNT];

	char font_sans[96];
	char font_mono[96];
	int font_size, label_size, title_size, lens_size, clock_size;

	int grid, line, focus_line, chamfer, shelf;
	int spine, spine_compact, ridge, ridge_compact, row, panel_padding;

	struct {
		int lens_open, lens_close, panel_in, panel_out, toast_in, toast_out;
		int level, window_open, window_close, layout;
		double dim_alpha;
	} motion;

	struct strata_ini tokens; /* raw file, for the theme generator */
};

/* Load theme ID (e.g. "basalt") with accent ACCENT (NULL or "" = the theme's
 * default). Searches strata_data_dirs()/themes. Returns 0 or -1 with a message
 * in ERR (if not NULL). */
int strata_theme_load(struct strata_theme *t, const char *id, const char *accent,
		      char *err, size_t errlen);
void strata_theme_finish(struct strata_theme *t);
/* Lowest contrast between text-bearing colours and their backgrounds; used to
 * refuse themes or accents that would be unreadable (DESIGN.md §5.1). */
double strata_theme_min_contrast(const struct strata_theme *t, const char **worst);

/* ---------------------------------------------------------------- config */

enum strata_visual_mode {
	STRATA_VISUAL_AUTO,
	STRATA_VISUAL_FULL,
	STRATA_VISUAL_LITE,
	STRATA_VISUAL_STILL,
};

struct strata_config {
	struct strata_ini ini; /* defaults merged with the user's file */
	char theme[64];
	char accent[32];
	double text_scale;
	enum strata_visual_mode visual_mode;
	bool reduce_motion;
};

/* Loads <datadir>/defaults/strata.conf then $XDG_CONFIG_HOME/strata/strata.conf. */
int strata_config_load(struct strata_config *c);
void strata_config_finish(struct strata_config *c);
const char *strata_config_get(const struct strata_config *c, const char *section,
			      const char *key, const char *fallback);
enum strata_visual_mode strata_visual_mode_parse(const char *s);
const char *strata_visual_mode_name(enum strata_visual_mode m);
/* Set SECTION.KEY = VALUE in the user's strata.conf, keeping everything else
 * (other keys, comments, order). An empty VALUE removes the key. Returns 0. */
int strata_config_write_user(const char *section, const char *key, const char *value);
/* [clock] format: 24h | 12h | auto (auto follows the locale's LC_TIME). */
bool strata_clock_12h(const struct strata_config *c);

/* ----------------------------------------------------------------- paths */

/* Data directories in priority order: $STRATA_DATA_DIR (development),
 * $XDG_DATA_HOME/strata, /usr/local/share/strata, /usr/share/strata.
 * Returns a NULL-terminated static array. */
const char *const *strata_data_dirs(void);
/* First existing file <datadir>/<relpath>; writes it to OUT. */
bool strata_find_data_file(const char *relpath, char *out, size_t outlen);
/* $XDG_CONFIG_HOME/strata (or ~/.config/strata) + "/" + name. */
void strata_config_path(const char *name, char *out, size_t outlen);
/* Expand a leading "~/" using $HOME. */
void strata_expand_home(const char *in, char *out, size_t outlen);
int strata_mkdir_p(const char *dir, unsigned mode);

#endif
