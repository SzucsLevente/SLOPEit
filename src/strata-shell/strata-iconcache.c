// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-iconcache: renders the icons named by the installed applications
 * (Icon= in .desktop files) at one pixel size into a flat file the shell maps
 * read-only:  $XDG_CACHE_HOME/strata/icons-SIZE.cache
 *
 * This lives in its own short-lived process so the shell never loads
 * gdk-pixbuf, librsvg and the image codecs (about 12 MB of private memory that
 * would otherwise stay resident all session for a one-off job). The shell runs
 * it at start and whenever the application list changes; when nothing changed
 * it exits after a few stat() calls.
 *
 * File format (native endian, all offsets from the start of the file):
 *   char magic[4] = "SIC1"; uint32 size; uint32 count; uint32 reserved;
 *   struct { char name[112]; uint32 offset; uint32 flags; } entry[count]  (sorted by name)
 *   pixels: count * size * size premultiplied ARGB32 (pixman a8r8g8b8)
 *
 * Lookup order (a pragmatic subset of the XDG icon theme spec): absolute path,
 * then the Adwaita theme, then hicolor, then /usr/share/pixmaps; inside a theme
 * the exact size wins, then scalable, then the closest larger, then the
 * closest smaller raster. Symbolic icons are skipped: they are monochrome and
 * meant to be recoloured, which the lens does not do.
 */
#include <dirent.h>
#include <errno.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define NAME_MAX_LEN 112

struct cache_entry {
	char name[NAME_MAX_LEN];
	uint32_t offset;
	uint32_t flags;
};

struct candidate {
	char *path;
	int theme;   /* 0 Adwaita, 1 hicolor, 2 pixmaps */
	int size;    /* nominal size; 0 = scalable */
	double score;
	/* Best non-SVG image, used when the SVG loader (librsvg2-common) is missing. */
	char *raster;
	int raster_size;
	double raster_score;
};

static int target;
static GHashTable *best; /* icon name -> struct candidate* */
static GPtrArray *watched; /* directories whose mtime decides staleness */

static double score_of(int theme, int size)
{
	double s = theme * 10000.0;
	if (size == target)
		return s;
	if (size == 0)
		return s + 1;
	if (size > target)
		return s + 2 + (size - target) / 1000.0;
	return s + 100 + (target - size);
}

static void offer(const char *name, const char *path, int theme, int size)
{
	double sc = score_of(theme, size);
	struct candidate *c = g_hash_table_lookup(best, name);
	if (!c) {
		c = g_new0(struct candidate, 1);
		c->score = c->raster_score = 1e9;
		g_hash_table_insert(best, g_strdup(name), c);
	}
	if (!g_str_has_suffix(path, ".svg") && sc < c->raster_score) {
		g_free(c->raster);
		c->raster = g_strdup(path);
		c->raster_size = size;
		c->raster_score = sc;
	}
	if (c->score <= sc)
		return;
	g_free(c->path);
	c->path = g_strdup(path);
	c->theme = theme;
	c->size = size;
	c->score = sc;
}

static bool image_ext(const char *f, char *stem, size_t n)
{
	const char *dot = strrchr(f, '.');
	if (!dot || (strcmp(dot, ".png") && strcmp(dot, ".svg") && strcmp(dot, ".xpm")))
		return false;
	if ((size_t)(dot - f) >= n)
		return false;
	memcpy(stem, f, (size_t)(dot - f));
	stem[dot - f] = '\0';
	return !g_str_has_suffix(stem, "-symbolic");
}

/* Index every image in DIR (one size/context directory of a theme). */
static void scan_images(const char *dir, int theme, int size)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	g_ptr_array_add(watched, g_strdup(dir));
	struct dirent *e;
	char stem[NAME_MAX_LEN], path[4096];
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || !image_ext(e->d_name, stem, sizeof stem))
			continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		offer(stem, path, theme, size);
	}
	closedir(d);
}

/* Size directory names: "48x48", "48x48@2", "scalable"; others are ignored. */
static int dir_size(const char *n)
{
	if (!strcmp(n, "scalable"))
		return 0;
	int w, h, sc = 1;
	if (sscanf(n, "%dx%d@%d", &w, &h, &sc) >= 2 && w == h && w > 0)
		return w * (sc > 0 ? sc : 1);
	return -1;
}

static void scan_theme(const char *root, int theme)
{
	DIR *d = opendir(root);
	if (!d)
		return;
	g_ptr_array_add(watched, g_strdup(root));
	static const char *contexts[] = { "apps", "categories", "devices", "places", "mimetypes", "status", "legacy" };
	struct dirent *e;
	while ((e = readdir(d))) {
		int size = dir_size(e->d_name);
		if (size < 0)
			continue;
		for (size_t i = 0; i < G_N_ELEMENTS(contexts); i++) {
			char *sub = g_strdup_printf("%s/%s/%s", root, e->d_name, contexts[i]);
			scan_images(sub, theme, size);
			g_free(sub);
		}
	}
	closedir(d);
}

static GPtrArray *data_dirs(void)
{
	GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(a, g_strdup(g_get_user_data_dir()));
	for (const char *const *d = g_get_system_data_dirs(); *d; d++)
		g_ptr_array_add(a, g_strdup(*d));
	return a;
}

/* ---------------------------------------------------- names from .desktop */

static void add_name(GHashTable *names, const char *icon)
{
	if (!icon || !*icon)
		return;
	if (icon[0] != '/') {
		/* Tolerate the common mistake "Icon=foo.png". */
		char stem[NAME_MAX_LEN];
		if (image_ext(icon, stem, sizeof stem))
			icon = stem;
		if (strlen(icon) >= NAME_MAX_LEN)
			return;
	} else if (strlen(icon) >= NAME_MAX_LEN) {
		return;
	}
	g_hash_table_add(names, g_strdup(icon));
}

static void scan_desktop_dir(GHashTable *names, const char *dir, int depth)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	g_ptr_array_add(watched, g_strdup(dir));
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char *path = g_strdup_printf("%s/%s", dir, e->d_name);
		if (g_str_has_suffix(e->d_name, ".desktop")) {
			GKeyFile *kf = g_key_file_new();
			if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
				char *icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
				add_name(names, icon);
				g_free(icon);
			}
			g_key_file_free(kf);
		} else if (depth < 2 && g_file_test(path, G_FILE_TEST_IS_DIR)) {
			scan_desktop_dir(names, path, depth + 1);
		}
		g_free(path);
	}
	closedir(d);
}

/* Icons the shell asks for by name besides application icons. */
static const char *const extra_names[] = {
	"drive-removable-media", "media-removable", "drive-harddisk-usb", "media-optical",
	"camera-photo", "phone", "audio-headphones", "input-gaming", "system-software-install",
};

/* ------------------------------------------------------------- rendering */

static GdkPixbuf *load_icon(const struct candidate *c)
{
	GError *err = NULL;
	GdkPixbuf *pb;
	if (c->size == 0 || g_str_has_suffix(c->path, ".svg")) {
		pb = gdk_pixbuf_new_from_file_at_scale(c->path, target, target, TRUE, &err);
	} else {
		GdkPixbuf *raw = gdk_pixbuf_new_from_file(c->path, &err);
		pb = NULL;
		if (raw) {
			int w = gdk_pixbuf_get_width(raw), h = gdk_pixbuf_get_height(raw);
			if (w == target && h == target) {
				pb = raw;
				raw = NULL;
			} else {
				double f = (double)target / (w > h ? w : h);
				int nw = MAX(1, (int)(w * f + 0.5)), nh = MAX(1, (int)(h * f + 0.5));
				/* HYPER filters properly when shrinking 256 px artwork to 18. */
				pb = gdk_pixbuf_scale_simple(raw, nw, nh, f < 1 ? GDK_INTERP_HYPER : GDK_INTERP_BILINEAR);
			}
			if (raw)
				g_object_unref(raw);
		}
	}
	if (!pb) {
		g_printerr("strata-iconcache: %s: %s\n", c->path, err ? err->message : "cannot load");
		g_clear_error(&err);
	}
	return pb;
}

/* Copy PB centred into a SIZE x SIZE premultiplied ARGB32 block. */
static void to_argb(GdkPixbuf *pb, uint32_t *out)
{
	memset(out, 0, (size_t)target * target * 4);
	int w = MIN(gdk_pixbuf_get_width(pb), target), h = MIN(gdk_pixbuf_get_height(pb), target);
	int ox = (target - w) / 2, oy = (target - h) / 2;
	int nch = gdk_pixbuf_get_n_channels(pb), stride = gdk_pixbuf_get_rowstride(pb);
	bool alpha = gdk_pixbuf_get_has_alpha(pb);
	const guchar *px = gdk_pixbuf_read_pixels(pb);
	for (int y = 0; y < h; y++) {
		const guchar *row = px + (size_t)y * stride;
		for (int x = 0; x < w; x++) {
			const guchar *p = row + x * nch;
			uint32_t a = alpha ? p[3] : 255;
			uint32_t r = (p[0] * a + 127) / 255, g = (p[1] * a + 127) / 255, b = (p[2] * a + 127) / 255;
			out[(size_t)(oy + y) * target + ox + x] = a << 24 | r << 16 | g << 8 | b;
		}
	}
}

static int cmp_entry(const void *a, const void *b)
{
	return strcmp(((const struct cache_entry *)a)->name, ((const struct cache_entry *)b)->name);
}

static bool up_to_date(const char *cache)
{
	struct stat cs;
	if (stat(cache, &cs) < 0)
		return false;
	for (guint i = 0; i < watched->len; i++) {
		struct stat st;
		if (stat(watched->pdata[i], &st) == 0 && st.st_mtim.tv_sec >= cs.st_mtim.tv_sec)
			return false;
	}
	return true;
}

int main(int argc, char **argv)
{
	gboolean force = FALSE, verbose = FALSE;
	int size = 18;
	char *output = NULL;
	GOptionEntry opts[] = {
		{ "size", 's', 0, G_OPTION_ARG_INT, &size, "Icon size in pixels (default 18)", "PX" },
		{ "output", 'o', 0, G_OPTION_ARG_FILENAME, &output, "Cache file (default $XDG_CACHE_HOME/strata/icons-PX.cache)", "FILE" },
		{ "force", 'f', 0, G_OPTION_ARG_NONE, &force, "Rebuild even when nothing changed", NULL },
		{ "verbose", 'v', 0, G_OPTION_ARG_NONE, &verbose, "List the icon chosen for each name", NULL },
		{ NULL },
	};
	GOptionContext *ctx = g_option_context_new("- render application icons for strata-shell");
	g_option_context_add_main_entries(ctx, opts, NULL);
	GError *err = NULL;
	if (!g_option_context_parse(ctx, &argc, &argv, &err)) {
		g_printerr("strata-iconcache: %s\n", err->message);
		return 2;
	}
	g_option_context_free(ctx);
	if (size < 8 || size > 256) {
		g_printerr("strata-iconcache: --size must be 8..256\n");
		return 2;
	}
	target = size;
	if (!output) {
		char *dir = g_build_filename(g_get_user_cache_dir(), "strata", NULL);
		g_mkdir_with_parents(dir, 0700);
		output = g_strdup_printf("%s/icons-%d.cache", dir, size);
		g_free(dir);
	}

	best = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	watched = g_ptr_array_new_with_free_func(g_free);
	GHashTable *names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GPtrArray *dirs = data_dirs();
	for (guint i = 0; i < dirs->len; i++) {
		char *app = g_build_filename(dirs->pdata[i], "applications", NULL);
		scan_desktop_dir(names, app, 0);
		g_free(app);
	}
	for (size_t i = 0; i < G_N_ELEMENTS(extra_names); i++)
		add_name(names, extra_names[i]);

	/* Theme directories, in priority order across all data dirs. */
	static const char *themes[] = { "Adwaita", "hicolor" };
	for (int t = 0; t < 2; t++)
		for (guint i = 0; i < dirs->len; i++) {
			char *root = g_build_filename(dirs->pdata[i], "icons", themes[t], NULL);
			scan_theme(root, t);
			g_free(root);
		}
	scan_images("/usr/share/pixmaps", 2, 48);

	if (!force && up_to_date(output)) {
		if (verbose)
			g_print("strata-iconcache: %s is up to date\n", output);
		return 0;
	}

	GArray *entries = g_array_new(FALSE, TRUE, sizeof(struct cache_entry));
	GByteArray *pixels = g_byte_array_new();
	uint32_t *block = g_malloc((size_t)target * target * 4);
	GHashTableIter it;
	gpointer key;
	g_hash_table_iter_init(&it, names);
	while (g_hash_table_iter_next(&it, &key, NULL)) {
		const char *name = key;
		struct candidate abs = { 0 };
		const struct candidate *c;
		if (name[0] == '/') {
			if (!g_file_test(name, G_FILE_TEST_IS_REGULAR))
				continue;
			abs.path = (char *)name;
			abs.size = g_str_has_suffix(name, ".svg") ? 0 : 1;
			c = &abs;
		} else if (!(c = g_hash_table_lookup(best, name))) {
			if (verbose)
				g_print("%-40s (not found)\n", name);
			continue;
		}
		GdkPixbuf *pb = load_icon(c);
		struct candidate r = { 0 };
		if (!pb && c->raster && strcmp(c->raster, c->path)) {
			r.path = c->raster;
			r.size = c->raster_size;
			if ((pb = load_icon(&r)))
				c = &r; /* only for the verbose line below */
		}
		if (!pb)
			continue;
		to_argb(pb, block);
		g_object_unref(pb);
		struct cache_entry e = { 0 };
		g_strlcpy(e.name, name, sizeof e.name);
		e.offset = pixels->len; /* relative for now */
		g_array_append_val(entries, e);
		g_byte_array_append(pixels, (const guint8 *)block, (guint)((size_t)target * target * 4));
		if (verbose)
			g_print("%-40s %s\n", name, c->path);
	}
	g_free(block);
	g_array_sort(entries, cmp_entry);
	uint32_t base = 16 + entries->len * (uint32_t)sizeof(struct cache_entry);
	for (guint i = 0; i < entries->len; i++)
		g_array_index(entries, struct cache_entry, i).offset += base;

	char *tmp = g_strdup_printf("%s.XXXXXX", output);
	int fd = g_mkstemp(tmp);
	if (fd < 0) {
		g_printerr("strata-iconcache: %s: %s\n", tmp, g_strerror(errno));
		return 1;
	}
	FILE *f = fdopen(fd, "wb");
	uint32_t hdr[4] = { 0, (uint32_t)target, entries->len, 0 };
	memcpy(hdr, "SIC1", 4);
	bool ok = fwrite(hdr, sizeof hdr, 1, f) == 1
		&& (entries->len == 0 || fwrite(entries->data, sizeof(struct cache_entry), entries->len, f) == entries->len)
		&& (pixels->len == 0 || fwrite(pixels->data, 1, pixels->len, f) == pixels->len);
	ok = fclose(f) == 0 && ok;
	if (!ok || g_rename(tmp, output) < 0) {
		g_printerr("strata-iconcache: cannot write %s\n", output);
		g_unlink(tmp);
		return 1;
	}
	if (verbose)
		g_print("strata-iconcache: %u icons, %u KiB -> %s\n", entries->len,
			(unsigned)((base + pixels->len) / 1024), output);
	return 0;
}
