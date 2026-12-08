// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Lens calculator: + - * / ^ mod, parentheses, unary minus, factorial,
 * functions (sqrt sin cos tan asin acos atan ln log log2 exp abs floor ceil
 * round), constants (pi e), "X % of Y", number bases (0x 0b 0o, "to hex"),
 * and unit conversion "EXPR [unit] in|to unit" for length, mass, data,
 * time, speed, volume and temperature. Returns false on any leftover input
 * so a typo never shows a wrong answer.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "shell.h"

struct parser {
	const char *p;
	bool err;
};

static void skip(struct parser *ps)
{
	while (*ps->p == ' ' || *ps->p == '\t')
		ps->p++;
}

static double expr(struct parser *ps);

static double number(struct parser *ps)
{
	const char *s = ps->p;
	char *end;
	double v;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		v = (double)strtoull(s + 2, &end, 16);
	else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B'))
		v = (double)strtoull(s + 2, &end, 2);
	else if (s[0] == '0' && (s[1] == 'o' || s[1] == 'O'))
		v = (double)strtoull(s + 2, &end, 8);
	else
		v = strtod(s, &end);
	if (end == s) {
		ps->err = true;
		return 0;
	}
	ps->p = end;
	return v;
}

static const struct { const char *name; double (*fn)(double); } funcs[] = {
	{ "sqrt", sqrt }, { "sin", sin }, { "cos", cos }, { "tan", tan }, { "asin", asin }, { "acos", acos },
	{ "atan", atan }, { "ln", log }, { "log2", log2 }, { "log", log10 }, { "exp", exp }, { "abs", fabs },
	{ "floor", floor }, { "ceil", ceil }, { "round", round },
};

static double primary(struct parser *ps)
{
	skip(ps);
	if (*ps->p == '(') {
		ps->p++;
		double v = expr(ps);
		skip(ps);
		if (*ps->p != ')')
			ps->err = true;
		else
			ps->p++;
		return v;
	}
	if (isalpha((unsigned char)*ps->p)) {
		const char *s = ps->p;
		while (isalnum((unsigned char)*ps->p))
			ps->p++;
		size_t n = (size_t)(ps->p - s);
		if (n == 2 && !strncmp(s, "pi", 2)) return M_PI;
		if (n == 1 && *s == 'e') return M_E;
		for (size_t i = 0; i < sizeof funcs / sizeof funcs[0]; i++)
			if (strlen(funcs[i].name) == n && !strncmp(s, funcs[i].name, n)) {
				skip(ps);
				double a = primary(ps);
				return funcs[i].fn(a);
			}
		ps->err = true;
		return 0;
	}
	return number(ps);
}

static double postfix(struct parser *ps)
{
	double v = primary(ps);
	skip(ps);
	while (*ps->p == '!') {
		ps->p++;
		if (v < 0 || v > 170 || v != floor(v)) {
			ps->err = true;
			return 0;
		}
		double f = 1;
		for (int i = 2; i <= (int)v; i++)
			f *= i;
		v = f;
		skip(ps);
	}
	return v;
}

static double unary(struct parser *ps)
{
	skip(ps);
	if (*ps->p == '-') { ps->p++; return -unary(ps); }
	if (*ps->p == '+') { ps->p++; return unary(ps); }
	return postfix(ps);
}

static double power(struct parser *ps)
{
	double b = unary(ps);
	skip(ps);
	if (*ps->p == '^' || (ps->p[0] == '*' && ps->p[1] == '*')) {
		ps->p += *ps->p == '^' ? 1 : 2;
		return pow(b, power(ps)); /* right-associative */
	}
	return b;
}

static double term(struct parser *ps)
{
	double v = power(ps);
	for (;;) {
		skip(ps);
		char c = *ps->p;
		if (c == '*' && ps->p[1] != '*') { ps->p++; v *= power(ps); }
		else if (c == '/') {
			ps->p++;
			double d = power(ps);
			if (d == 0) { ps->err = true; return 0; }
			v /= d;
		} else if (c == '%' || !strncmp(ps->p, "mod ", 4)) {
			ps->p += c == '%' ? 1 : 3;
			double d = power(ps);
			if (d == 0) { ps->err = true; return 0; }
			v = fmod(v, d);
		} else if (c == '(' ) {
			v *= power(ps); /* 2(3+4) */
		} else
			return v;
	}
}

static double expr(struct parser *ps)
{
	double v = term(ps);
	for (;;) {
		skip(ps);
		if (*ps->p == '+') { ps->p++; v += term(ps); }
		else if (*ps->p == '-') { ps->p++; v -= term(ps); }
		else return v;
	}
}

static bool eval(const char *s, double *out)
{
	struct parser ps = { .p = s };
	double v = expr(&ps);
	skip(&ps);
	if (ps.err || *ps.p || !isfinite(v))
		return false;
	*out = v;
	return true;
}

/* ---------------------------------------------------------------- units */

enum dim { D_LEN, D_MASS, D_DATA, D_TIME, D_SPEED, D_VOL, D_TEMP };

static const struct unit { const char *name; enum dim dim; double f; } units[] = {
	{ "m", D_LEN, 1 }, { "km", D_LEN, 1000 }, { "cm", D_LEN, 0.01 }, { "mm", D_LEN, 0.001 },
	{ "mi", D_LEN, 1609.344 }, { "ft", D_LEN, 0.3048 }, { "in", D_LEN, 0.0254 }, { "yd", D_LEN, 0.9144 },
	{ "nmi", D_LEN, 1852 },
	{ "kg", D_MASS, 1 }, { "g", D_MASS, 0.001 }, { "mg", D_MASS, 1e-6 }, { "t", D_MASS, 1000 },
	{ "lb", D_MASS, 0.45359237 }, { "oz", D_MASS, 0.028349523125 },
	{ "B", D_DATA, 1 }, { "KB", D_DATA, 1e3 }, { "MB", D_DATA, 1e6 }, { "GB", D_DATA, 1e9 }, { "TB", D_DATA, 1e12 },
	{ "KiB", D_DATA, 1024 }, { "MiB", D_DATA, 1048576 }, { "GiB", D_DATA, 1073741824.0 },
	{ "TiB", D_DATA, 1099511627776.0 }, { "bit", D_DATA, 0.125 }, { "kbit", D_DATA, 125 },
	{ "Mbit", D_DATA, 125000 }, { "Gbit", D_DATA, 125000000 },
	{ "s", D_TIME, 1 }, { "ms", D_TIME, 0.001 }, { "min", D_TIME, 60 }, { "h", D_TIME, 3600 },
	{ "day", D_TIME, 86400 }, { "days", D_TIME, 86400 }, { "week", D_TIME, 604800 },
	{ "m/s", D_SPEED, 1 }, { "km/h", D_SPEED, 1 / 3.6 }, { "mph", D_SPEED, 0.44704 }, { "kn", D_SPEED, 0.514444 },
	{ "l", D_VOL, 1 }, { "ml", D_VOL, 0.001 }, { "gal", D_VOL, 3.785411784 },
	{ "C", D_TEMP, 0 }, { "F", D_TEMP, 0 }, { "K", D_TEMP, 0 },
};

static const struct unit *find_unit(const char *s)
{
	for (size_t i = 0; i < sizeof units / sizeof units[0]; i++)
		if (!strcmp(units[i].name, s))
			return &units[i];
	/* Case-insensitive fallback, except where case is meaningful (MB/Mbit, m/M). */
	for (size_t i = 0; i < sizeof units / sizeof units[0]; i++)
		if (!strcasecmp(units[i].name, s) && units[i].dim != D_DATA)
			return &units[i];
	return NULL;
}

static double to_kelvin(double v, char u) { return u == 'C' ? v + 273.15 : u == 'F' ? (v - 32) * 5 / 9 + 273.15 : v; }
static double from_kelvin(double k, char u) { return u == 'C' ? k - 273.15 : u == 'F' ? (k - 273.15) * 9 / 5 + 32 : k; }

static void fmt(double v, char *out, size_t n)
{
	if (v != 0 && (fabs(v) >= 1e15 || fabs(v) < 1e-6))
		snprintf(out, n, "%.6g", v);
	else
		snprintf(out, n, "%.10g", v);
}

/* 4196352 -> "4 196 352" (narrow groups, easy to read). */
static void grouped(double v, char *out, size_t n)
{
	char raw[64];
	snprintf(raw, sizeof raw, "%.0f", fabs(v));
	size_t len = strlen(raw), o = 0;
	if (v < 0 && o + 1 < n) out[o++] = '-';
	for (size_t i = 0; i < len && o + 2 < n; i++) {
		if (i && (len - i) % 3 == 0) out[o++] = ' ';
		out[o++] = raw[i];
	}
	out[o] = '\0';
}

/* Strip a trailing unit from LEFT; returns it or NULL. */
static const struct unit *split_unit(char *left)
{
	char *e = left + strlen(left);
	while (e > left && e[-1] == ' ') *--e = '\0';
	char *s = e;
	while (s > left && (isalpha((unsigned char)s[-1]) || s[-1] == '/'))
		s--;
	if (s == e)
		return NULL;
	const struct unit *u = find_unit(s);
	if (u)
		*s = '\0';
	return u;
}

bool calc_eval(const char *input, char *out, size_t outlen, char *alt, size_t altlen)
{
	char buf[256];
	g_strlcpy(buf, input, sizeof buf);
	alt[0] = '\0';
	double v, w;

	/* "30 % of 1850" */
	char *of = strstr(buf, "% of ");
	if (of) {
		*of = '\0';
		if (eval(buf, &v) && eval(of + 5, &w)) {
			fmt(v / 100 * w, out, outlen);
			return true;
		}
		return false;
	}

	/* "EXPR [unit] in|to unit" */
	char *conv = NULL;
	for (char *p = buf; (p = strstr(p, " in ")) || (p = NULL); p++)
		conv = p, p += 3;
	if (!conv)
		for (char *p = buf; (p = strstr(p, " to ")); p += 3)
			conv = p;
	if (conv) {
		char right[64];
		g_strlcpy(right, conv + 4, sizeof right);
		*conv = '\0';
		char *r = right;
		while (*r == ' ') r++;
		char *re = r + strlen(r);
		while (re > r && re[-1] == ' ') *--re = '\0';
		if (!strcasecmp(r, "hex") || !strcasecmp(r, "dec") || !strcasecmp(r, "bin") || !strcasecmp(r, "oct")) {
			if (!eval(buf, &v) || v != floor(v) || fabs(v) > 9e15)
				return false;
			unsigned long long u = (unsigned long long)llabs((long long)v);
			if (!strcasecmp(r, "hex")) snprintf(out, outlen, "%s0x%llX", v < 0 ? "-" : "", u);
			else if (!strcasecmp(r, "oct")) snprintf(out, outlen, "%s0o%llo", v < 0 ? "-" : "", u);
			else if (!strcasecmp(r, "dec")) snprintf(out, outlen, "%.0f", v);
			else {
				char bits[72];
				int nb = 0;
				do { bits[nb++] = (char)('0' + (u & 1)); u >>= 1; } while (u && nb < 70);
				char rev[80] = "0b";
				for (int i = 0; i < nb; i++) rev[2 + i] = bits[nb - 1 - i];
				rev[2 + nb] = '\0';
				snprintf(out, outlen, "%s%s", v < 0 ? "-" : "", rev);
			}
			return true;
		}
		const struct unit *to = find_unit(r);
		const struct unit *from = split_unit(buf);
		if (to && from && to->dim == from->dim && eval(buf, &v)) {
			double res;
			if (from->dim == D_TEMP)
				res = from_kelvin(to_kelvin(v, from->name[0]), to->name[0]);
			else
				res = v * from->f / to->f;
			char num[64];
			fmt(res, num, sizeof num);
			snprintf(out, outlen, "%s %s", num, to->name);
			if (from->dim == D_DATA) {
				char g[64], mb[64];
				grouped(v * from->f, g, sizeof g);
				fmt(v * from->f / 1e6, mb, sizeof mb);
				snprintf(alt, altlen, "%s B · %s MB", g, mb);
			} else if (from->dim != D_TEMP) {
				char a[64];
				snprintf(a, sizeof a, "%.4g", res);
				snprintf(alt, altlen, "%s %s (rounded)", a, to->name);
			}
			return true;
		}
		return false;
	}

	if (!eval(buf, &v))
		return false;
	fmt(v, out, outlen);
	if (v == floor(v) && fabs(v) < 1e15) {
		char g[64];
		grouped(v, g, sizeof g);
		if (fabs(v) >= 10000)
			snprintf(alt, altlen, "%s · 0x%llX", g, (unsigned long long)llabs((long long)v));
		else if (v >= 16)
			snprintf(alt, altlen, "0x%llX", (unsigned long long)v);
	}
	return true;
}
