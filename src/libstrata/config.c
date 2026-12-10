// SPDX-License-Identifier: GPL-3.0-or-later
/* strata.conf and XDG paths. */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <langinfo.h>
#include <locale.h>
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
	/* System-wide choices (the installer writes the keyboard layout here):
	 * between the packaged defaults and the person's own file. */
	if (!getenv("STRATA_DATA_DIR") && strata_ini_load(&c->ini, "/etc/strata/strata.conf") == 0)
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

int strata_config_write_user(const char *section, const char *key, const char *value)
{
	char path[PATH_MAX], dir[PATH_MAX];
	strata_config_path("strata.conf", path, sizeof path);
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = '\0';
	if (strata_mkdir_p(dir, 0755) < 0)
		return -1;
	/* Read the file line by line; replace or drop the key inside SECTION,
	 * or append it at the end of SECTION (or of the file). */
	FILE *in = fopen(path, "re");
	size_t cap = 4096, len = 0;
	char *out = malloc(cap);
	if (!out)
		return -1;
	out[0] = '\0';
	bool in_section = false, done = false;
	char line[1024];
#define APPEND(str) do { size_t l_ = strlen(str); \
		if (len + l_ + 1 > cap) { cap = (len + l_ + 1) * 2; char *n_ = realloc(out, cap); if (!n_) { free(out); if (in) fclose(in); return -1; } out = n_; } \
		memcpy(out + len, str, l_ + 1); len += l_; } while (0)
	char kv[1200];
	snprintf(kv, sizeof kv, "%s = %s\n", key, value ? value : "");
	if (in) {
		while (fgets(line, sizeof line, in)) {
			char *t = line;
			while (*t == ' ' || *t == '\t') t++;
			if (*t == '[') {
				if (in_section && !done && value && *value) { APPEND(kv); done = true; }
				char name[128] = "";
				sscanf(t, "[%127[^]]", name);
				in_section = strcmp(name, section) == 0;
			} else if (in_section && !done) {
				size_t kl = strlen(key);
				if (strncmp(t, key, kl) == 0 && (t[kl] == ' ' || t[kl] == '=' || t[kl] == '\t')) {
					if (value && *value)
						APPEND(kv);
					done = true;
					continue;
				}
			}
			APPEND(line);
		}
		fclose(in);
	}
	if (!done && value && *value) {
		if (!in_section) {
			char hdr[160];
			snprintf(hdr, sizeof hdr, "%s[%s]\n", len && out[len - 1] != '\n' ? "\n" : len ? "\n" : "", section);
			APPEND(hdr);
		}
		APPEND(kv);
	}
#undef APPEND
	char tmp[PATH_MAX + 8];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "we");
	if (!f) {
		free(out);
		return -1;
	}
	fputs(out, f);
	free(out);
	if (fclose(f) != 0 || rename(tmp, path) < 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

bool strata_clock_12h(const struct strata_config *c)
{
	const char *f = strata_config_get(c, "clock", "format", "auto");
	if (!strcmp(f, "12h"))
		return true;
	if (strcmp(f, "auto"))
		return false;
	/* The locale's time format uses AM/PM (en_US: "%r"/"%I:%M:%S %p"). */
	const char *saved = setlocale(LC_TIME, NULL);
	char *keep = saved ? strdup(saved) : NULL;
	setlocale(LC_TIME, "");
	const char *t = nl_langinfo(T_FMT);
	bool twelve = t && (strstr(t, "%p") || strstr(t, "%r") || strstr(t, "%I") || strstr(t, "%l"));
	if (keep) {
		setlocale(LC_TIME, keep);
		free(keep);
	}
	return twelve;
}
