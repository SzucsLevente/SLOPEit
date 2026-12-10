// SPDX-License-Identifier: GPL-3.0-or-later
/* Minimal INI parser: [section], key = value, '#' or ';' comments at line
 * start, surrounding whitespace trimmed, optional double quotes stripped. */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "strata.h"

static char *xstrdup(const char *s)
{
	char *r = strdup(s ? s : "");
	if (!r) {
		fputs("libstrata: out of memory\n", stderr);
		abort();
	}
	return r;
}

static char *trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	char *e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return s;
}

void strata_ini_set(struct strata_ini *ini, const char *section, const char *key, const char *value)
{
	for (size_t i = 0; i < ini->len; i++) {
		struct strata_ini_entry *e = &ini->entries[i];
		if (strcmp(e->section, section) == 0 && strcmp(e->key, key) == 0) {
			free(e->value);
			e->value = xstrdup(value);
			return;
		}
	}
	if (ini->len == ini->cap) {
		ini->cap = ini->cap ? ini->cap * 2 : 32;
		ini->entries = realloc(ini->entries, ini->cap * sizeof *ini->entries);
		if (!ini->entries) {
			fputs("libstrata: out of memory\n", stderr);
			abort();
		}
	}
	ini->entries[ini->len++] = (struct strata_ini_entry){
		.section = xstrdup(section), .key = xstrdup(key), .value = xstrdup(value),
	};
}

const char *strata_ini_get(const struct strata_ini *ini, const char *section, const char *key)
{
	for (size_t i = 0; i < ini->len; i++)
		if (strcmp(ini->entries[i].section, section) == 0 && strcmp(ini->entries[i].key, key) == 0)
			return ini->entries[i].value;
	return NULL;
}

int strata_ini_load_string(struct strata_ini *ini, const char *text, const char *origin)
{
	char *copy = xstrdup(text), *save = NULL, section[128] = "";
	int lineno = 0;
	for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		lineno++;
		char *s = trim(line);
		if (!*s || *s == '#' || *s == ';')
			continue;
		if (*s == '[') {
			char *end = strchr(s, ']');
			if (!end) {
				fprintf(stderr, "%s:%d: missing ']'\n", origin, lineno);
				continue;
			}
			*end = '\0';
			snprintf(section, sizeof section, "%s", trim(s + 1));
			continue;
		}
		char *eq = strchr(s, '=');
		if (!eq) {
			fprintf(stderr, "%s:%d: expected key = value\n", origin, lineno);
			continue;
		}
		*eq = '\0';
		char *key = trim(s), *val = trim(eq + 1);
		size_t vl = strlen(val);
		if (vl >= 2 && val[0] == '"' && val[vl - 1] == '"') {
			val[vl - 1] = '\0';
			val++;
		}
		if (*key)
			strata_ini_set(ini, section, key, val);
	}
	free(copy);
	return 0;
}

int strata_ini_load(struct strata_ini *ini, const char *path)
{
	FILE *f = fopen(path, "re");
	if (!f)
		return -1;
	char *buf = NULL;
	size_t cap = 0, len = 0, n;
	char chunk[4096];
	while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) {
		if (len + n + 1 > cap) {
			cap = (len + n + 1) * 2;
			char *nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				fclose(f);
				return -1;
			}
			buf = nb;
		}
		memcpy(buf + len, chunk, n);
		len += n;
	}
	fclose(f);
	if (!buf)
		return 0;
	buf[len] = '\0';
	strata_ini_load_string(ini, buf, path);
	free(buf);
	return 0;
}

void strata_ini_finish(struct strata_ini *ini)
{
	for (size_t i = 0; i < ini->len; i++) {
		free(ini->entries[i].section);
		free(ini->entries[i].key);
		free(ini->entries[i].value);
	}
	free(ini->entries);
	*ini = (struct strata_ini){ 0 };
}

bool strata_parse_bool(const char *s, bool fallback)
{
	if (!s || !*s)
		return fallback;
	if (!strcasecmp(s, "true") || !strcasecmp(s, "yes") || !strcasecmp(s, "on") || !strcmp(s, "1"))
		return true;
	if (!strcasecmp(s, "false") || !strcasecmp(s, "no") || !strcasecmp(s, "off") || !strcmp(s, "0"))
		return false;
	return fallback;
}

int strata_parse_int(const char *s, int fallback, int min, int max)
{
	if (!s || !*s)
		return fallback;
	char *end;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno || *end || v < min || v > max)
		return fallback;
	return (int)v;
}

double strata_parse_double(const char *s, double fallback, double min, double max)
{
	if (!s || !*s)
		return fallback;
	char *end;
	errno = 0;
	double v = strtod(s, &end);
	if (errno || *end || !isfinite(v) || v < min || v > max)
		return fallback;
	return v;
}
