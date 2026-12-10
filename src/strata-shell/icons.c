// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Application icons for the lens and notifications, read from the flat cache
 * strata-iconcache writes (see that file for the format). The file is mapped
 * read-only, so its pages are clean, shared with the page cache and dropped
 * first under memory pressure; nothing is decoded in the shell.
 */
#include "shell.h"

#include <fcntl.h>
#include <pixman.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct cache_entry {
	char name[112];
	uint32_t offset;
	uint32_t flags;
};

static struct {
	void *map;
	size_t len;
	int size;
	uint32_t count;
	const struct cache_entry *entries;
	GPid pid;
	int want;       /* pixel size requested */
	bool rerun;     /* another refresh was asked for while one ran */
} ic;

static void unmap(void)
{
	if (ic.map)
		munmap(ic.map, ic.len);
	ic.map = NULL;
	ic.entries = NULL;
	ic.count = 0;
	ic.size = 0;
}

static void map_cache(int px)
{
	char path[1024];
	snprintf(path, sizeof path, "%s/strata/icons-%d.cache", g_get_user_cache_dir(), px);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	struct stat st;
	void *m = MAP_FAILED;
	if (fstat(fd, &st) == 0 && st.st_size >= 16)
		m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED)
		return;
	const uint32_t *h = m;
	size_t len = (size_t)st.st_size;
	uint32_t size = h[1], count = h[2];
	size_t need = 16 + (size_t)count * sizeof(struct cache_entry);
	bool ok = !memcmp(m, "SIC1", 4) && size == (uint32_t)px && need <= len;
	const struct cache_entry *e = (const struct cache_entry *)((const char *)m + 16);
	for (uint32_t i = 0; ok && i < count; i++)
		ok = e[i].name[sizeof e[i].name - 1] == '\0'
			&& (size_t)e[i].offset + (size_t)size * size * 4 <= len && e[i].offset % 4 == 0;
	if (!ok) {
		g_warning("icon cache %s is damaged; ignoring it", path);
		munmap(m, len);
		return;
	}
	unmap();
	ic.map = m;
	ic.len = len;
	ic.size = (int)size;
	ic.count = count;
	ic.entries = e;
}

static void refresh_done(GPid pid, int status, gpointer data)
{
	g_spawn_close_pid(pid);
	ic.pid = 0;
	if (g_spawn_check_wait_status(status, NULL))
		map_cache(ic.want);
	if (ic.rerun) {
		ic.rerun = false;
		icons_refresh(ic.want);
	} else {
		sui_app_redraw_all(shell->app);
	}
}

void icons_refresh(int px)
{
	if (px <= 0)
		px = ic.want > 0 ? ic.want : ICON_PX;
	if (px < 8)
		px = 8;
	if (px > 256)
		px = 256;
	if (ic.pid) {
		ic.want = px;
		ic.rerun = true;
		return;
	}
	ic.want = px;
	if (ic.size != px)
		map_cache(px); /* whatever is on disk now; the helper only rewrites if stale */
	char sz[16];
	snprintf(sz, sizeof sz, "%d", px);
	/* STRATA_ICONCACHE: tests run the helper from a scratch prefix. */
	const char *helper = getenv("STRATA_ICONCACHE");
	char *argv[] = { (char *)(helper ? helper : STRATA_LIBEXECDIR "/strata-iconcache"), "--size", sz, NULL };
	GError *err = NULL;
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL,
			   NULL, NULL, &ic.pid, &err)) {
		g_message("icons: %s", err->message);
		g_error_free(err);
		ic.pid = 0;
		return;
	}
	g_child_watch_add(ic.pid, refresh_done, NULL);
}

static int cmp_name(const void *key, const void *e)
{
	return strcmp(key, ((const struct cache_entry *)e)->name);
}

bool icons_has(const char *name)
{
	return ic.map && name && *name && bsearch(name, ic.entries, ic.count, sizeof *ic.entries, cmp_name);
}

bool icons_draw(struct sd_canvas *c, const char *name, int x, int y, int size)
{
	if (!ic.map || !name || !*name || size <= 0)
		return false;
	/* A HiDPI output wants sharper icons: render the cache at the largest size drawn. */
	if (size > ic.want && !ic.rerun)
		icons_refresh(size);
	const struct cache_entry *e = bsearch(name, ic.entries, ic.count, sizeof *ic.entries, cmp_name);
	if (!e)
		return false;
	/* pixman only reads a source image; the cast drops const for its API. */
	pixman_image_t *src = pixman_image_create_bits(PIXMAN_a8r8g8b8, ic.size, ic.size,
		(uint32_t *)((char *)ic.map + e->offset), ic.size * 4);
	if (!src)
		return false;
	if (size != ic.size) {
		pixman_transform_t t;
		pixman_transform_init_scale(&t, pixman_double_to_fixed((double)ic.size / size),
					    pixman_double_to_fixed((double)ic.size / size));
		pixman_image_set_transform(src, &t);
		pixman_image_set_filter(src, PIXMAN_FILTER_BILINEAR, NULL, 0);
	}
	pixman_image_composite32(PIXMAN_OP_OVER, src, NULL, c->img, 0, 0, 0, 0, x, y, size, size);
	pixman_image_unref(src);
	return true;
}

/* The icon of the application with desktop id ID ("org.example.App", ".desktop" optional). */
const char *icons_for_app(const char *id)
{
	if (!id || !*id)
		return NULL;
	size_t l = strlen(id);
	if (l > 8 && !strcmp(id + l - 8, ".desktop"))
		l -= 8;
	for (int i = 0; i < shell->napps; i++)
		if (!strncmp(shell->apps[i].id, id, l) && shell->apps[i].id[l] == '\0')
			return shell->apps[i].icon[0] ? shell->apps[i].icon : NULL;
	return NULL;
}

void icons_finish(void)
{
	unmap();
}
