// SPDX-License-Identifier: GPL-3.0-or-later
/* strata.conf and XDG paths. */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "strata.h"

const char *const *strata_data_dirs(void)
{
	static char dev[PATH_MAX], user[PATH_MAX];
	static const char *dirs[5];
	static bool done;
	if (done)
		return dirs;
	done = true;
	size_t n = 0;
	const char *d = getenv("STRATA_DATA_DIR");
	if (d && *d) {
		snprintf(dev, sizeof dev, "%s", d);
		dirs[n++] = dev;
	}
	const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (xdg && *xdg)
		snprintf(user, sizeof user, "%s/strata", xdg);
	else
		snprintf(user, sizeof user, "%s/.local/share/strata", home ? home : "/nonexistent");
	dirs[n++] = user;
	dirs[n++] = "/usr/local/share/strata";
	dirs[n++] = "/usr/share/strata";
	dirs[n] = NULL;
	return dirs;
}

bool strata_find_data_file(const char *relpath, char *out, size_t outlen)
{
	for (const char *const *d = strata_data_dirs(); *d; d++) {
		snprintf(out, outlen, "%s/%s", *d, relpath);
		if (access(out, R_OK) == 0)
			return true;
	}
	return false;
}

void strata_config_path(const char *name, char *out, size_t outlen)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && *xdg)
		snprintf(out, outlen, "%s/strata/%s", xdg, name);
	else
		snprintf(out, outlen, "%s/.config/strata/%s", home ? home : "/nonexistent", name);
}

void strata_expand_home(const char *in, char *out, size_t outlen)
{
	const char *home = getenv("HOME");
	if (in[0] == '~' && in[1] == '/' && home)
		snprintf(out, outlen, "%s%s", home, in + 1);
	else
		snprintf(out, outlen, "%s", in);
}

int strata_mkdir_p(const char *dir, unsigned mode)
{
	char tmp[PATH_MAX];
	snprintf(tmp, sizeof tmp, "%s", dir);
	for (char *p = tmp + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(tmp, mode) < 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	if (mkdir(tmp, mode) < 0 && errno != EEXIST)
		return -1;
	return 0;
}

enum strata_visual_mode strata_visual_mode_parse(const char *s)
{
	if (!s) return STRATA_VISUAL_AUTO;
	if (!strcmp(s, "full")) return STRATA_VISUAL_FULL;
	if (!strcmp(s, "lite")) return STRATA_VISUAL_LITE;
	if (!strcmp(s, "still")) return STRATA_VISUAL_STILL;
	return STRATA_VISUAL_AUTO;
}

const char *strata_visual_mode_name(enum strata_visual_mode m)
{
	static const char *const names[] = { "auto", "full", "lite", "still" };
	return names[m];
}

int strata_config_load(struct strata_config *c)
{
	memset(c, 0, sizeof *c);
	char path[PATH_MAX];
	int found = 0;
	if (strata_find_data_file("defaults/strata.conf", path, sizeof path) &&
	    strata_ini_load(&c->ini, path) == 0)
		found++;
	strata_config_path("strata.conf", path, sizeof path);
	if (strata_ini_load(&c->ini, path) == 0)
		found++;

	snprintf(c->theme, sizeof c->theme, "%s", strata_config_get(c, "appearance", "theme", "basalt"));
	snprintf(c->accent, sizeof c->accent, "%s", strata_config_get(c, "appearance", "accent", ""));
	c->text_scale = strata_parse_double(strata_config_get(c, "appearance", "text-scale", NULL), 1.0, 0.75, 2.0);
	c->visual_mode = strata_visual_mode_parse(strata_config_get(c, "performance", "visual-mode", "auto"));
	c->reduce_motion = strata_parse_bool(strata_config_get(c, "performance", "reduce-motion", NULL), false);
	return found ? 0 : -1;
}

void strata_config_finish(struct strata_config *c)
{
	strata_ini_finish(&c->ini);
}

const char *strata_config_get(const struct strata_config *c, const char *section, const char *key, const char *fallback)
{
	const char *v = strata_ini_get(&c->ini, section, key);
	return v && *v ? v : fallback;
}
