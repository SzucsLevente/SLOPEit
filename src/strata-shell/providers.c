// SPDX-License-Identifier: GPL-3.0-or-later
/* Lens result providers: apps, windows, files (recent + plocate), settings,
 * calculator, commands, web, clipboard, processes, session, screenshots,
 * display modes. Ranking = match quality boosted by frecency. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "shell.h"

const char *scope_name(enum lens_scope s)
{
	static const char *const n[] = { "ALL", "APPS", "WINDOWS", "FILES", "SETTINGS", "COMMAND", "CALC",
		"CLIPBOARD", "PROCESSES", "SESSION", "SCREENSHOT", "DISPLAY" };
	return s < SCOPE_COUNT ? n[s] : "?";
}

/* --------------------------------------------------------------- matching */

static bool word_start(const char *hay, const char *at)
{
	if (at == hay)
		return true;
	char p = at[-1];
	return p == ' ' || p == '-' || p == '_' || p == '.' || p == '/' || p == '(';
}

/* 0 = no match; higher is better. Case-insensitive for ASCII. */
static double match(const char *hay, const char *needle)
{
	if (!*needle)
		return 1;
	if (!hay || !*hay)
		return 0;
	const char *at = strcasestr(hay, needle);
	if (at)
		return at == hay ? 100 : word_start(hay, at) ? 80 : 55;
	/* Subsequence: "ffx" matches "Firefox". */
	const char *h = hay;
	int gaps = 0;
	for (const char *n = needle; *n; n++) {
		while (*h && tolower((unsigned char)*h) != tolower((unsigned char)*n)) {
			h++;
			gaps++;
		}
		if (!*h)
			return 0;
		h++;
	}
	double s = 30 - gaps * 0.7;
	return s < 8 ? 8 : s;
}

static void add_row(struct lens_row *rows, int *n, int max, enum row_kind k, const char *tag, const char *text,
		    const char *sub, const char *hint, const char *arg, double score)
{
	if (*n >= max)
		return;
	struct lens_row *r = &rows[(*n)++];
	*r = (struct lens_row){ .kind = k, .score = score };
	g_strlcpy(r->tag, tag, sizeof r->tag);
	g_strlcpy(r->text, text ? text : "", sizeof r->text);
	g_strlcpy(r->sub, sub ? sub : "", sizeof r->sub);
	g_strlcpy(r->hint, hint ? hint : "", sizeof r->hint);
	g_strlcpy(r->arg, arg ? arg : "", sizeof r->arg);
}

static int by_score(const void *a, const void *b)
{
	const struct lens_row *x = a, *y = b;
	return x->score < y->score ? 1 : x->score > y->score ? -1 : strcmp(x->text, y->text);
}

/* -------------------------------------------------------------- frecency */

struct frec {
	double count;
	int64_t last;
};

static char frec_path[512];

void frecency_load(void)
{
	shell->frecency = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	char dir[400];
	state_dir(dir, sizeof dir);
	snprintf(frec_path, sizeof frec_path, "%s/lens.frecency", dir);
	FILE *f = fopen(frec_path, "re");
	if (!f)
		return;
	char line[1200];
	while (fgets(line, sizeof line, f)) {
		double count;
		long long last;
		int off = 0;
		if (sscanf(line, "%lf\t%lld\t%n", &count, &last, &off) != 2 || !off)
			continue;
		line[strcspn(line, "\n")] = '\0';
		struct frec *fr = g_new(struct frec, 1);
		fr->count = count;
		fr->last = last;
		g_hash_table_replace(shell->frecency, g_strdup(line + off), fr);
	}
	fclose(f);
}

static gboolean frecency_save(gpointer data)
{
	(void)data;
	shell->frecency_dirty = 0;
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%s.tmp", frec_path);
	FILE *f = fopen(tmp, "we");
	if (!f)
		return G_SOURCE_REMOVE;
	GHashTableIter it;
	gpointer k, v;
	g_hash_table_iter_init(&it, shell->frecency);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		struct frec *fr = v;
		fprintf(f, "%.2f\t%lld\t%s\n", fr->count, (long long)fr->last, (char *)k);
	}
	fclose(f);
	rename(tmp, frec_path);
	return G_SOURCE_REMOVE;
}

void frecency_bump(enum row_kind kind, const char *arg)
{
	char *key = g_strdup_printf("%d:%s", kind, arg);
	struct frec *fr = g_hash_table_lookup(shell->frecency, key);
	if (!fr) {
		fr = g_new0(struct frec, 1);
		g_hash_table_insert(shell->frecency, key, fr);
	} else
		g_free(key);
	fr->count += 1;
	fr->last = g_get_real_time() / G_USEC_PER_SEC;
	/* At most one write a minute: no disk activity per keystroke (HDDs). */
	if (!shell->frecency_dirty) {
		shell->frecency_dirty = 1;
		g_timeout_add_seconds(60, frecency_save, NULL);
	}
}

double frecency_score(enum row_kind kind, const char *arg)
{
	char key[1100];
	snprintf(key, sizeof key, "%d:%s", kind, arg);
	struct frec *fr = g_hash_table_lookup(shell->frecency, key);
	if (!fr)
		return 0;
	int64_t age = g_get_real_time() / G_USEC_PER_SEC - fr->last;
	double w = age < 86400 ? 1.0 : age < 7 * 86400 ? 0.7 : 0.4;
	return log2(1 + fr->count) * 12 * w;
}

/* ------------------------------------------------------------------ apps */

static int64_t apps_loaded_at;

static void strip_field_codes(const char *in, char *out, size_t n)
{
	size_t o = 0;
	for (const char *p = in; *p && o + 1 < n; p++) {
		if (*p == '%' && p[1]) {
			p++;
			if (*p == '%')
				out[o++] = '%';
			continue; /* %f %F %u %U %i %c %k %d ... */
		}
		out[o++] = *p;
	}
	while (o && out[o - 1] == ' ')
		o--;
	out[o] = '\0';
}

static void load_dir(GArray *arr, GHashTable *seen, const char *dir, const char *prefix)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char path[1024], id[256];
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		snprintf(id, sizeof id, "%s%s", prefix, e->d_name);
		struct stat st;
		if (stat(path, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			char sub[256];
			g_strlcpy(sub, prefix, sizeof sub);
			g_strlcat(sub, e->d_name, sizeof sub);
			g_strlcat(sub, "-", sizeof sub);
			load_dir(arr, seen, path, sub);
			continue;
		}
		size_t l = strlen(id);
		if (l < 9 || strcmp(id + l - 8, ".desktop") || g_hash_table_contains(seen, id))
			continue;
		g_hash_table_add(seen, g_strdup(id));
		GKeyFile *kf = g_key_file_new();
		if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
			g_key_file_free(kf);
			continue;
		}
		const char *g = G_KEY_FILE_DESKTOP_GROUP;
		char *type = g_key_file_get_string(kf, g, "Type", NULL);
		char *exec = g_key_file_get_string(kf, g, "Exec", NULL);
		gboolean nodisplay = g_key_file_get_boolean(kf, g, "NoDisplay", NULL);
		gboolean hidden = g_key_file_get_boolean(kf, g, "Hidden", NULL);
		char **only = g_key_file_get_string_list(kf, g, "OnlyShowIn", NULL, NULL);
		char **not = g_key_file_get_string_list(kf, g, "NotShowIn", NULL, NULL);
		bool show = type && !strcmp(type, "Application") && exec && !nodisplay && !hidden;
		if (only && !g_strv_contains((const char *const *)only, "STRATA"))
			show = false;
		if (not && g_strv_contains((const char *const *)not, "STRATA"))
			show = false;
		if (show) {
			struct app_entry a = { 0 };
			snprintf(a.id, sizeof a.id, "%.*s", (int)(l - 8), id);
			char *s;
#define LS(field, key) s = g_key_file_get_locale_string(kf, g, key, NULL, NULL); \
	g_strlcpy(a.field, s ? s : "", sizeof a.field); g_free(s)
			LS(name, "Name");
			LS(generic, "GenericName");
			LS(comment, "Comment");
			LS(keywords, "Keywords");
#undef LS
			s = g_key_file_get_string(kf, g, "Categories", NULL);
			g_strlcpy(a.categories, s ? s : "", sizeof a.categories);
			g_free(s);
			strip_field_codes(exec, a.exec, sizeof a.exec);
			s = g_key_file_get_string(kf, g, "Icon", NULL);
			if (s && s[0] != '/') {
				char *dot = strrchr(s, '.'); /* "Icon=foo.png", as strata-iconcache stores it */
				if (dot && (!strcmp(dot, ".png") || !strcmp(dot, ".svg") || !strcmp(dot, ".xpm")))
					*dot = '\0';
			}
			g_strlcpy(a.icon, s ? s : "", sizeof a.icon);
			g_free(s);
			a.terminal = g_key_file_get_boolean(kf, g, "Terminal", NULL);
			if (a.name[0])
				g_array_append_val(arr, a);
		}
		g_free(type);
		g_free(exec);
		g_strfreev(only);
		g_strfreev(not);
		g_key_file_free(kf);
	}
	closedir(d);
}

void apps_load(void)
{
	GArray *arr = g_array_new(FALSE, TRUE, sizeof(struct app_entry));
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char dir[1024];
	snprintf(dir, sizeof dir, "%s/applications", g_get_user_data_dir());
	load_dir(arr, seen, dir, "");
	for (const char *const *d = g_get_system_data_dirs(); *d; d++) {
		snprintf(dir, sizeof dir, "%s/applications", *d);
		load_dir(arr, seen, dir, "");
	}
	g_hash_table_destroy(seen);
	free(shell->apps);
	shell->napps = (int)arr->len;
	shell->apps = (struct app_entry *)g_array_free(arr, FALSE);
	apps_loaded_at = g_get_monotonic_time();
	icons_refresh(0); /* the helper exits at once when nothing changed */
}

static const struct { const char *label, *cat; } categories[] = {
	{ "Accessories", "Utility" }, { "Internet", "Network" }, { "Office", "Office" },
	{ "Graphics", "Graphics" }, { "Sound & Video", "AudioVideo" }, { "Development", "Development" },
	{ "Games", "Game" }, { "Education", "Education" }, { "System", "System" },
};

static bool in_category(const struct app_entry *a, const char *cat)
{
	char needle[64];
	snprintf(needle, sizeof needle, "%s;", cat);
	return strstr(a->categories, needle) || (strstr(a->categories, cat) && !strcmp(a->categories + strlen(a->categories) - strlen(cat), cat));
}

/* ----------------------------------------------------------- recent files */

static void rel_time(int64_t when, char *out, size_t n)
{
	int64_t d = g_get_real_time() / G_USEC_PER_SEC - when;
	if (d < 120) snprintf(out, n, "now");
	else if (d < 3600) snprintf(out, n, "%lld min", (long long)(d / 60));
	else if (d < 86400) snprintf(out, n, "%lld h", (long long)(d / 3600));
	else {
		GDateTime *dt = g_date_time_new_from_unix_local(when);
		char *s = g_date_time_format(dt, d < 7 * 86400 ? "%a" : "%-d %b");
		snprintf(out, n, "%s", g_strstrip(s));
		g_free(s);
		g_date_time_unref(dt);
	}
}

static int by_time_desc(const void *a, const void *b)
{
	const struct lens_row *x = a, *y = b;
	return x->score < y->score ? 1 : x->score > y->score ? -1 : 0;
}

static char *attr(const char *tag, const char *name)
{
	char key[32];
	snprintf(key, sizeof key, " %s=\"", name);
	const char *p = strstr(tag, key);
	if (!p)
		return NULL;
	p += strlen(key);
	const char *e = strchr(p, '"');
	return e ? g_strndup(p, (gsize)(e - p)) : NULL;
}

void recent_files(struct lens_row *rows, int *n, int max)
{
	*n = 0;
	char path[1024];
	snprintf(path, sizeof path, "%s/recently-used.xbel", g_get_user_data_dir());
	char *xml = NULL;
	if (!g_file_get_contents(path, &xml, NULL, NULL))
		return;
	struct lens_row all[200];
	int na = 0;
	for (char *p = strstr(xml, "<bookmark "); p && na < 200; p = strstr(p + 1, "<bookmark ")) {
		char *end = strchr(p, '>');
		if (!end)
			break;
		char *tag = g_strndup(p, (gsize)(end - p));
		char *href = attr(tag, "href"), *mod = attr(tag, "modified");
		char *file = href ? g_filename_from_uri(href, NULL, NULL) : NULL;
		if (file && access(file, F_OK) == 0) {
			GDateTime *dt = mod ? g_date_time_new_from_iso8601(mod, NULL) : NULL;
			int64_t t = dt ? g_date_time_to_unix(dt) : 0;
			if (dt)
				g_date_time_unref(dt);
			char *base = g_path_get_basename(file);
			char when[32];
			rel_time(t, when, sizeof when);
			struct lens_row *r = &all[na++];
			*r = (struct lens_row){ .kind = ROW_FILE, .score = (double)t };
			snprintf(r->tag, sizeof r->tag, "FILE");
			g_strlcpy(r->text, base, sizeof r->text);
			g_strlcpy(r->sub, when, sizeof r->sub);
			g_strlcpy(r->arg, file, sizeof r->arg);
			g_free(base);
		}
		g_free(file);
		g_free(href);
		g_free(mod);
		g_free(tag);
	}
	g_free(xml);
	qsort(all, (size_t)na, sizeof all[0], by_time_desc);
	for (int i = 0; i < na && *n < max; i++)
		rows[(*n)++] = all[i];
}

/* --------------------------------------------------------- plocate search */

static char locate_query[256];

static void locate_done(GPid pid, gint status, gpointer data)
{
	(void)status; (void)data;
	g_spawn_close_pid(pid);
	if (shell->lens.locate_pid == pid)
		shell->lens.locate_pid = 0;
}

/* Child output is read as it arrives: a blocking read of a whole buffer
 * would stall the shell until the child wrote that much or exited. */
static void nonblocking(GIOChannel *ch)
{
	g_io_channel_set_buffered(ch, FALSE);
	g_io_channel_set_flags(ch, G_IO_FLAG_NONBLOCK, NULL);
}

static gboolean locate_read(GIOChannel *ch, GIOCondition cond, gpointer data)
{
	(void)data;
	gsize got = 0;
	if (cond & G_IO_IN) {
		size_t room = sizeof shell->lens.locate_buf - 1 - shell->lens.locate_len;
		GIOStatus st = room > 0 ? g_io_channel_read_chars(ch, shell->lens.locate_buf + shell->lens.locate_len, room,
								  &got, NULL) : G_IO_STATUS_EOF;
		if (st == G_IO_STATUS_NORMAL || st == G_IO_STATUS_AGAIN) {
			shell->lens.locate_len += got;
			return G_SOURCE_CONTINUE;
		}
	}
	/* EOF: parse the paths. */
	shell->lens.locate_buf[shell->lens.locate_len] = '\0';
	shell->lens.nfiles = 0;
	const char *home = g_get_home_dir();
	for (char *line = strtok(shell->lens.locate_buf, "\n"); line && shell->lens.nfiles < 32; line = strtok(NULL, "\n")) {
		struct lens_row *r = &shell->lens.files[shell->lens.nfiles++];
		bool dir = g_file_test(line, G_FILE_TEST_IS_DIR);
		char *base = g_path_get_basename(line), *dn = g_path_get_dirname(line);
		*r = (struct lens_row){ .kind = dir ? ROW_DIR : ROW_FILE };
		g_strlcpy(r->tag, dir ? "DIR" : "FILE", sizeof r->tag);
		g_strlcpy(r->text, base, sizeof r->text);
		if (home && g_str_has_prefix(dn, home))
			snprintf(r->sub, sizeof r->sub, "~%s", dn + strlen(home));
		else
			g_strlcpy(r->sub, dn, sizeof r->sub);
		g_strlcpy(r->arg, line, sizeof r->arg);
		snprintf(r->hint, sizeof r->hint, "⏎ open");
		g_free(base);
		g_free(dn);
	}
	shell->lens.locate_len = 0;
	g_io_channel_unref(ch);
	shell->lens.locate_io = NULL;
	lens_files_ready();
	return G_SOURCE_REMOVE;
}

static gboolean locate_fire(gpointer data)
{
	(void)data;
	shell->lens.locate_timer = 0;
	if (shell->lens.locate_pid)
		kill(shell->lens.locate_pid, SIGTERM);
	if (!g_file_test("/usr/bin/plocate", G_FILE_TEST_IS_EXECUTABLE))
		return G_SOURCE_REMOVE;
	char *argv[] = { "plocate", "-i", "-l", "30", "--", locate_query, NULL };
	GPid pid;
	gint out;
	if (!g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
				      G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pid, NULL, &out, NULL, NULL))
		return G_SOURCE_REMOVE;
	shell->lens.locate_pid = pid;
	g_child_watch_add(pid, locate_done, NULL);
	shell->lens.locate_len = 0;
	GIOChannel *ch = g_io_channel_unix_new(out);
	g_io_channel_set_close_on_unref(ch, TRUE);
	g_io_channel_set_encoding(ch, NULL, NULL);
	nonblocking(ch);
	shell->lens.locate_io = ch;
	g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, locate_read, NULL);
	return G_SOURCE_REMOVE;
}

void locate_start(const char *q)
{
	const char *s = q;
	if (*s == '/' || *s == '~')
		s = g_path_get_basename(q); /* "~/Doc" searches "Doc" */
	if (strlen(s) < 2 || !strcmp(s, locate_query))
		return;
	g_strlcpy(locate_query, s, sizeof locate_query);
	/* Debounce: one plocate run per pause in typing, not per keystroke. */
	if (shell->lens.locate_timer)
		g_source_remove(shell->lens.locate_timer);
	shell->lens.locate_timer = g_timeout_add(150, locate_fire, NULL);
}

/* -------------------------------------------------------------- clipboard */

static char clip_buf[8192];
static size_t clip_len;

static void clip_push(const char *text)
{
	if (!*text)
		return;
	for (int i = 0; i < shell->nclip; i++)
		if (!strcmp(shell->clip[i], text)) {
			memmove(shell->clip[1], shell->clip[0], sizeof shell->clip[0] * (size_t)i);
			g_strlcpy(shell->clip[0], text, sizeof shell->clip[0]);
			return;
		}
	int n = shell->nclip < 20 ? shell->nclip : 19;
	memmove(shell->clip[1], shell->clip[0], sizeof shell->clip[0] * (size_t)n);
	g_strlcpy(shell->clip[0], text, sizeof shell->clip[0]);
	shell->nclip = n + 1;
}

static gboolean clip_read(GIOChannel *ch, GIOCondition cond, gpointer data)
{
	(void)data;
	if (!(cond & G_IO_IN))
		return G_SOURCE_REMOVE;
	gsize got = 0;
	if (clip_len >= sizeof clip_buf - 1)
		clip_len = 0;
	GIOStatus st = g_io_channel_read_chars(ch, clip_buf + clip_len, sizeof clip_buf - 1 - clip_len, &got, NULL);
	if (st == G_IO_STATUS_AGAIN)
		return G_SOURCE_CONTINUE;
	if (st != G_IO_STATUS_NORMAL)
		return G_SOURCE_REMOVE;
	clip_len += got;
	clip_buf[clip_len] = '\0';
	char *rs;
	while ((rs = memchr(clip_buf, 0x1e, clip_len))) {
		*rs = '\0';
		clip_push(clip_buf);
		size_t rest = clip_len - (size_t)(rs + 1 - clip_buf);
		memmove(clip_buf, rs + 1, rest);
		clip_len = rest;
		clip_buf[clip_len] = '\0';
	}
	return G_SOURCE_CONTINUE;
}

/* Clipboard history: text only, kept in memory, never written to disk.
 * wl-paste --watch runs the given command on every selection change. */
void clipboard_start(void)
{
	if (!g_file_test("/usr/bin/wl-paste", G_FILE_TEST_IS_EXECUTABLE))
		return;
	char *argv[] = { "wl-paste", "--no-newline", "--type", "text", "--watch", "sh", "-c",
		"head -c 1000; printf '\\036'", NULL };
	gint out;
	if (!g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
				      NULL, NULL, &out, NULL, NULL))
		return;
	GIOChannel *ch = g_io_channel_unix_new(out);
	g_io_channel_set_encoding(ch, NULL, NULL);
	nonblocking(ch);
	g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, clip_read, NULL);
}

/* -------------------------------------------------------------- processes */

struct proc_sample {
	int pid;
	unsigned long long ticks;
};
static struct proc_sample last_samples[512];
static int nlast;
static int64_t last_sample_us;

static void proc_rows(const char *q, struct lens_row *rows, int *n, int max)
{
	DIR *d = opendir("/proc");
	if (!d)
		return;
	uid_t me = getuid();
	long page = sysconf(_SC_PAGESIZE), hz = sysconf(_SC_CLK_TCK);
	int64_t now = g_get_monotonic_time();
	double dt = last_sample_us ? (double)(now - last_sample_us) / 1e6 : 0;
	struct proc_sample cur[512];
	int ncur = 0;
	struct dirent *e;
	while ((e = readdir(d)) && *n < max) {
		int pid = atoi(e->d_name);
		if (pid <= 0)
			continue;
		char path[64], buf[1024];
		struct stat st;
		snprintf(path, sizeof path, "/proc/%d", pid);
		if (stat(path, &st) < 0 || st.st_uid != me)
			continue;
		snprintf(path, sizeof path, "/proc/%d/stat", pid);
		FILE *f = fopen(path, "re");
		if (!f)
			continue;
		size_t len = fread(buf, 1, sizeof buf - 1, f);
		fclose(f);
		buf[len] = '\0';
		char *lp = strchr(buf, '('), *rp = strrchr(buf, ')');
		if (!lp || !rp)
			continue;
		char name[64];
		snprintf(name, sizeof name, "%.*s", (int)(rp - lp - 1), lp + 1);
		unsigned long long ut = 0, stt = 0;
		long rss = 0;
		/* Fields after ")": state ppid ... utime(14) stime(15) ... rss(24) */
		sscanf(rp + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %*u %*u %ld",
		       &ut, &stt, &rss);
		unsigned long long ticks = ut + stt;
		double cpu = 0;
		for (int i = 0; i < nlast; i++)
			if (last_samples[i].pid == pid && dt > 0)
				cpu = (double)(ticks - last_samples[i].ticks) / (double)hz / dt * 100.0;
		if (ncur < 512)
			cur[ncur++] = (struct proc_sample){ pid, ticks };
		double sc = match(name, q);
		if (sc <= 0 || !strcmp(name, "strata-shell"))
			continue;
		char sub[64], arg[16];
		snprintf(sub, sizeof sub, "%.0f MB · %.1f %% CPU", (double)rss * page / 1048576.0, cpu);
		snprintf(arg, sizeof arg, "%d", pid);
		add_row(rows, n, max, ROW_PROC, "PROC", name, sub, "⏎ stop", arg, (double)rss);
	}
	closedir(d);
	memcpy(last_samples, cur, sizeof cur[0] * (size_t)ncur);
	nlast = ncur;
	last_sample_us = now;
	qsort(rows, (size_t)*n, sizeof rows[0], by_score);
}

/* --------------------------------------------------------------- settings */

static const struct { const char *name, *page, *keywords; } settings[] = {
	{ "Wi-Fi and network", "network", "wifi wlan wireless internet ethernet vpn proxy hidden airplane" },
	{ "Bluetooth", "bluetooth", "bluetooth pair headset mouse keyboard" },
	{ "Display", "display", "screen resolution scale monitor projector night light" },
	{ "Sound", "sound", "volume speaker microphone audio output input" },
	{ "Appearance", "appearance", "theme accent dark light colour color font text size" },
	{ "Performance and visual mode", "performance", "low-end animations motion lite still full zram logs speed" },
	{ "Keyboard and mouse", "keyboard", "layout keymap repeat shortcuts touchpad tap scroll pointer" },
	{ "Accessibility", "accessibility", "screen reader orca magnifier zoom high contrast text size sticky keys" },
	{ "Power", "power", "battery suspend sleep lid hibernate" },
	{ "Printers", "printers", "print printer scanner" },
	{ "Users", "users", "account password user login" },
	{ "Updates", "updates", "update upgrade security packages" },
	{ "Software", "software", "install apps flatpak packages store" },
	{ "Date and time", "datetime", "clock timezone ntp time calendar" },
	{ "About this computer", "about", "system version memory cpu hardware" },
	{ "Visual mode: next (Auto, Full, Lite, Still)", "!visual-mode", "low-end animations performance" },
	{ "Reduce motion on or off", "!reduce-motion", "animations motion accessibility" },
	{ "Do Not Disturb on or off", "!dnd", "notifications quiet silence" },
	{ "High contrast on or off", "!high-contrast", "accessibility contrast colours" },
};

/* ------------------------------------------------------------------ main */

static void index_rows(struct lens_row *rows, int *n, int max)
{
	/* Pinned apps from strata.conf [lens] pinned (desktop ids). */
	const char *pinned = strata_config_get(&shell->cfg, "lens", "pinned",
		"org.codeberg.dnkl.foot;foot;pcmanfm;falkon;firefox-esr;mousepad;strata-settings");
	char **ids = g_strsplit(pinned, ";", 0);
	int npin = 0;
	for (char **id = ids; *id && npin < 5; id++)
		for (int i = 0; i < shell->napps; i++)
			if (!strcmp(shell->apps[i].id, *id)) {
				add_row(rows, n, max, ROW_APP, "PINNED", shell->apps[i].name, shell->apps[i].generic,
					"⏎ open", shell->apps[i].id, 0);
				npin++;
				break;
			}
	g_strfreev(ids);
	struct lens_row rec[3];
	int nrec = 0;
	recent_files(rec, &nrec, 3);
	for (int i = 0; i < nrec; i++) {
		snprintf(rec[i].tag, sizeof rec[i].tag, "RECENT");
		snprintf(rec[i].hint, sizeof rec[i].hint, "⏎ open");
		if (*n < max)
			rows[(*n)++] = rec[i];
	}
	for (size_t c = 0; c < sizeof categories / sizeof categories[0]; c++) {
		int count = 0;
		for (int i = 0; i < shell->napps; i++)
			if (in_category(&shell->apps[i], categories[c].cat))
				count++;
		if (!count)
			continue;
		char sub[32], arg[64];
		snprintf(sub, sizeof sub, "%d app%s", count, count == 1 ? "" : "s");
		snprintf(arg, sizeof arg, "cat:%s", categories[c].cat);
		add_row(rows, n, max, ROW_CATEGORY, "APPS", categories[c].label, sub, "⏎ list", arg, 0);
	}
	int here = 0;
	for (int i = 0; i < shell->nwindows; i++)
		here += shell->windows[i].level == shell->current_level;
	char t[96];
	snprintf(t, sizeof t, "%d on this level · %d elsewhere", here, shell->nwindows - here);
	add_row(rows, n, max, ROW_CATEGORY, "WINDOWS", t, NULL, "⏎ list", "@", 0);
	add_row(rows, n, max, ROW_SETTING, "SYSTEM", "Settings", NULL, "⏎ open", "about", 0);
	add_row(rows, n, max, ROW_SESSION, "SYSTEM", "Lock", NULL, "⏎", "lock", 0);
	add_row(rows, n, max, ROW_SESSION, "SYSTEM", "Log out", NULL, "⏎", "logout", 0);
	add_row(rows, n, max, ROW_SESSION, "SYSTEM", "Restart", NULL, "⏎", "reboot", 0);
	add_row(rows, n, max, ROW_SESSION, "SYSTEM", "Shut down", NULL, "⏎", "poweroff", 0);
}

static bool looks_like_math(const char *q)
{
	bool digit = false, op = false;
	for (const char *p = q; *p; p++) {
		if (isdigit((unsigned char)*p)) digit = true;
		if (strchr("+-*/^%()", *p)) op = true;
	}
	return digit && (op || strstr(q, " in ") || strstr(q, " to ") || !strncmp(q, "0x", 2) || !strncmp(q, "0b", 2));
}

void lens_collect(const char *q, enum lens_scope scope, struct lens_row *rows, int *n, int max)
{
	*n = 0;
	if (g_get_monotonic_time() - apps_loaded_at > 60 * G_USEC_PER_SEC)
		apps_load(); /* pick up newly installed programs */
	char res[256], alt[256];
	switch (scope) {
	case SCOPE_SESSION: {
		static const char *const s[][3] = { { "Lock", "Super+L", "lock" }, { "Sleep", "suspend to RAM", "suspend" },
			{ "Log out", "end the session", "logout" }, { "Restart", NULL, "reboot" }, { "Shut down", NULL, "poweroff" },
			{ "Task monitor", "Super+Shift+Esc", "taskmon" } };
		for (size_t i = 0; i < sizeof s / sizeof s[0]; i++)
			if (match(s[i][0], q) > 0)
				add_row(rows, n, max, i == 5 ? ROW_CATEGORY : ROW_SESSION, "SESSION", s[i][0], s[i][1], "⏎",
					i == 5 ? "proc:" : s[i][2], 0);
		return;
	}
	case SCOPE_SHOT: {
		const char *dir = "${XDG_PICTURES_DIR:-$HOME/Pictures}/Screenshots";
		char cmd[5][512];
		snprintf(cmd[0], sizeof cmd[0], "mkdir -p \"%s\" && grim \"%s/$(date +%%Y-%%m-%%d_%%H-%%M-%%S).png\"", dir, dir);
		snprintf(cmd[1], sizeof cmd[1], "strata-ctl screenshot window");
		snprintf(cmd[2], sizeof cmd[2], "mkdir -p \"%s\" && g=$(slurp) && grim -g \"$g\" \"%s/$(date +%%Y-%%m-%%d_%%H-%%M-%%S).png\"", dir, dir);
		snprintf(cmd[3], sizeof cmd[3], "grim - | wl-copy --type image/png");
		snprintf(cmd[4], sizeof cmd[4], "g=$(slurp) && grim -g \"$g\" - | wl-copy --type image/png");
		static const char *const t[][2] = { { "Whole screen", "save to Pictures/Screenshots" },
			{ "Focused window", "save to Pictures/Screenshots" }, { "Area", "drag to select, then save" },
			{ "Whole screen to clipboard", "copy" }, { "Area to clipboard", "drag, then copy" } };
		for (int i = 0; i < 5; i++)
			if (match(t[i][0], q) > 0)
				add_row(rows, n, max, ROW_SHOT, "SHOT", t[i][0], t[i][1], "⏎", cmd[i], 0);
		return;
	}
	case SCOPE_DISPLAY: {
		struct wl_list *outs = sui_app_outputs(shell->app);
		int count = wl_list_length(outs);
		if (count < 2) {
			add_row(rows, n, max, ROW_NOTICE, "DISPLAY", "Only one display is connected", NULL, NULL, NULL, 0);
			return;
		}
		const char *internal = NULL, *external = NULL;
		struct sui_output *o;
		wl_list_for_each(o, outs, link) {
			bool in = !strncmp(o->name, "eDP", 3) || !strncmp(o->name, "LVDS", 4) || !strncmp(o->name, "DSI", 3);
			if (in && !internal) internal = o->name;
			else if (!external) external = o->name;
		}
		if (!internal) internal = external;
		char c[4][512];
		snprintf(c[0], sizeof c[0], "wlr-randr --output %s --on --pos 0,0 --output %s --on --pos 0,0", internal, external);
		snprintf(c[1], sizeof c[1], "wlr-randr --output %s --on --output %s --on --right-of %s", internal, external, internal);
		snprintf(c[2], sizeof c[2], "wlr-randr --output %s --on --output %s --off", external, internal);
		snprintf(c[3], sizeof c[3], "wlr-randr --output %s --on --output %s --off", internal, external);
		static const char *const t[] = { "Mirror", "Extend", "External only", "Built-in only" };
		for (int i = 0; i < 4; i++)
			add_row(rows, n, max, ROW_DISPLAY, "DISPLAY", t[i], i == 1 ? "external to the right" : NULL, "⏎", c[i], 0);
		return;
	}
	case SCOPE_PROC:
		proc_rows(q, rows, n, max);
		return;
	case SCOPE_CLIP:
		for (int i = 0; i < shell->nclip; i++)
			if (match(shell->clip[i], q) > 0) {
				char t[160];
				snprintf(t, sizeof t, "%.150s", shell->clip[i]);
				for (char *p = t; *p; p++)
					if (*p == '\n' || *p == '\t') *p = ' ';
				add_row(rows, n, max, ROW_CLIP, "CLIP", t, NULL, "⏎ copy", shell->clip[i], 0);
			}
		if (!*n)
			add_row(rows, n, max, ROW_NOTICE, "CLIP", shell->nclip ? "no match" : "nothing copied yet", NULL, NULL, NULL, 0);
		return;
	case SCOPE_CALC:
		if (*q && calc_eval(q, res, sizeof res, alt, sizeof alt)) {
			char t[300];
			snprintf(t, sizeof t, "= %s", res);
			add_row(rows, n, max, ROW_CALC, "=", t, NULL, "⏎ copy", res, 0);
			if (alt[0]) {
				snprintf(t, sizeof t, "≈ %s", alt);
				add_row(rows, n, max, ROW_CALC, "≈", t, NULL, "⏎ copy", alt, 0);
			}
		} else
			add_row(rows, n, max, ROW_NOTICE, "=", "e.g. 12 km in mi · 0x1F to dec · 30 % of 1850", NULL, NULL, NULL, 0);
		return;
	case SCOPE_COMMAND:
		if (*q)
			add_row(rows, n, max, ROW_COMMAND, ">", q, "run in the background", "⏎ run", q, 0);
		else
			add_row(rows, n, max, ROW_NOTICE, ">", "type a command, e.g. foot htop", NULL, NULL, NULL, 0);
		return;
	default:
		break;
	}

	if (scope == SCOPE_ALL && !*q) {
		index_rows(rows, n, max);
		return;
	}
	if (!strncmp(q, "proc:", 5)) { /* from the session list */
		proc_rows("", rows, n, max);
		return;
	}

	if (scope == SCOPE_ALL && looks_like_math(q) && calc_eval(q, res, sizeof res, alt, sizeof alt)) {
		char t[300];
		snprintf(t, sizeof t, "= %s", res);
		add_row(rows, n, max, ROW_CALC, "=", t, alt[0] ? alt : NULL, "⏎ copy", res, 1000);
	}
	if (scope == SCOPE_ALL || scope == SCOPE_APPS) {
		bool cat = !strncmp(q, "cat:", 4);
		for (int i = 0; i < shell->napps; i++) {
			struct app_entry *a = &shell->apps[i];
			double s;
			if (cat)
				s = in_category(a, q + 4) ? 50 : 0;
			else {
				char exe[128];
				g_strlcpy(exe, a->exec, sizeof exe);
				char *sp = strchr(exe, ' ');
				if (sp) *sp = '\0';
				char *base = strrchr(exe, '/');
				s = fmax(fmax(match(a->name, q), match(a->generic, q) * 0.8),
					 fmax(match(a->keywords, q) * 0.7, match(base ? base + 1 : exe, q) * 0.6));
			}
			if (s > 0)
				add_row(rows, n, max, ROW_APP, "APP", a->name, a->generic[0] ? a->generic : a->comment,
					"⏎ open", a->id, s + frecency_score(ROW_APP, a->id) + 5);
		}
	}
	if (scope == SCOPE_ALL || scope == SCOPE_WINDOWS) {
		for (int i = 0; i < shell->nwindows; i++) {
			struct sh_window *w = &shell->windows[i];
			double s = fmax(match(w->title, q), match(w->app_id, q));
			if (scope == SCOPE_WINDOWS && !*q)
				s = 1;
			if (s > 0) {
				char sub[160], arg[16];
				snprintf(sub, sizeof sub, "level %d · %s", w->level, w->app_id);
				snprintf(arg, sizeof arg, "%u", w->id);
				add_row(rows, n, max, ROW_WINDOW, "WIN", w->title[0] ? w->title : w->app_id, sub, "⏎ go", arg, s);
			}
		}
	}
	if (scope == SCOPE_ALL || scope == SCOPE_SETTINGS) {
		for (size_t i = 0; i < sizeof settings / sizeof settings[0]; i++) {
			double s = fmax(match(settings[i].name, q), match(settings[i].keywords, q) * 0.75);
			if (scope == SCOPE_SETTINGS && !*q)
				s = 1;
			if (s > 0) {
				char sub[96];
				if (settings[i].page[0] == '!')
					snprintf(sub, sizeof sub, "toggle");
				else
					snprintf(sub, sizeof sub, "Settings › %s", settings[i].name);
				add_row(rows, n, max, ROW_SETTING, "SET", settings[i].name, sub, "⏎", settings[i].page,
					s * 0.9 + frecency_score(ROW_SETTING, settings[i].page));
			}
		}
	}
	if (scope == SCOPE_ALL || scope == SCOPE_FILES) {
		struct lens_row rec[20];
		int nrec = 0;
		recent_files(rec, &nrec, 20);
		const char *fq = q;
		if (*fq == '/' || *fq == '~') {
			const char *slash = strrchr(fq, '/');
			fq = slash ? slash + 1 : fq + 1;
		}
		for (int i = 0; i < nrec; i++) {
			double s = match(rec[i].text, fq);
			if (s > 0 && *n < max) {
				rec[i].score = s * 0.7 + 10 + frecency_score(ROW_FILE, rec[i].arg);
				snprintf(rec[i].hint, sizeof rec[i].hint, "⏎ open");
				rows[(*n)++] = rec[i];
			}
		}
		for (int i = 0; i < shell->lens.nfiles && *n < max; i++) {
			double s = match(shell->lens.files[i].text, fq);
			bool dup = false;
			for (int j = 0; j < *n; j++)
				dup |= !strcmp(rows[j].arg, shell->lens.files[i].arg);
			if (s > 0 && !dup) {
				rows[*n] = shell->lens.files[i];
				rows[*n].score = s * 0.5 + frecency_score(shell->lens.files[i].kind, shell->lens.files[i].arg);
				(*n)++;
			}
		}
	}
	qsort(rows, (size_t)*n, sizeof rows[0], by_score);
	if (*n > max - 1)
		*n = max - 1;
	/* The web row is last, never selected first, and only when not known offline. */
	if (scope == SCOPE_ALL && *q && shell->net.state != 1 && shell->net.state != 2) {
		char *esc = g_uri_escape_string(q, NULL, FALSE);
		const char *base = strata_config_get(&shell->cfg, "lens", "web-search", "https://duckduckgo.com/?q=");
		char url[1024], t[200];
		snprintf(url, sizeof url, "%s%s", base, esc);
		snprintf(t, sizeof t, "Search the web for “%s”", q);
		g_free(esc);
		add_row(rows, n, max + 1, ROW_WEB, "WEB", t, NULL, "⏎ open", url, -1);
	}
}
