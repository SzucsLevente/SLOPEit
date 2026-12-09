// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-ctl: talk to strata-wm over strata-shell-v1.
 *
 *   strata-ctl state [--json]     levels and windows
 *   strata-ctl watch              print events as they happen
 *   strata-ctl ACTION [ARGUMENT]  run an action, e.g. "level 2", "pair left",
 *                                 "spawn terminal", "visual-mode lite"
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "strata-shell-v1-client-protocol.h"

static struct strata_shell_manager_v1 *manager;
static bool json, watch, done;
static int nlevels, nwindows;

static void print_json_string(const char *s)
{
	putchar('"');
	for (; *s; s++) {
		if (*s == '"' || *s == '\\')
			printf("\\%c", *s);
		else if ((unsigned char)*s < 0x20)
			printf("\\u%04x", *s);
		else
			putchar(*s);
	}
	putchar('"');
}

static void on_level(void *d, struct strata_shell_manager_v1 *m, uint32_t index, const char *name,
		     uint32_t windows, uint32_t flags)
{
	(void)d; (void)m;
	if (json) {
		printf("%s{\"type\":\"level\",\"index\":%u,\"name\":", nlevels + nwindows ? ",\n" : "[\n", index);
		print_json_string(name);
		printf(",\"windows\":%u,\"current\":%s,\"visible\":%s,\"attention\":%s}", windows,
		       flags & 1 ? "true" : "false", flags & 4 ? "true" : "false", flags & 2 ? "true" : "false");
	} else {
		printf("level %u%s%s%s  %u window%s%s%s\n", index, flags & 1 ? " [current]" : "",
		       flags & 2 ? " [attention]" : "", *name ? " " : "", windows, windows == 1 ? "" : "s",
		       *name ? "  " : "", name);
	}
	nlevels++;
}

static void on_window(void *d, struct strata_shell_manager_v1 *m, uint32_t id, uint32_t level,
		      uint32_t position, const char *app_id, const char *title, uint32_t flags)
{
	(void)d; (void)m;
	if (json) {
		printf("%s{\"type\":\"window\",\"id\":%u,\"level\":%u,\"position\":%u,\"app_id\":",
		       nlevels + nwindows ? ",\n" : "[\n", id, level, position);
		print_json_string(app_id);
		printf(",\"title\":");
		print_json_string(title);
		printf(",\"focused\":%s,\"floating\":%s,\"fullscreen\":%s,\"paired\":%s,\"xwayland\":%s}",
		       flags & 1 ? "true" : "false", flags & 2 ? "true" : "false", flags & 4 ? "true" : "false",
		       flags & 32 ? "true" : "false", flags & 16 ? "true" : "false");
	} else {
		printf("  %u\xc2\xb7%u  id=%u  %-16s %s%s%s%s%s\n", level, position, id, app_id, title,
		       flags & 1 ? "  [focused]" : "", flags & 2 ? "  [floating]" : "",
		       flags & 4 ? "  [fullscreen]" : "", flags & 32 ? "  [pair]" : "");
	}
	nwindows++;
}

static void on_tier(void *d, struct strata_shell_manager_v1 *m, uint32_t tier, const char *reason)
{
	(void)d; (void)m;
	static const char *const names[] = { "full", "lite", "still" };
	const char *n = tier < 3 ? names[tier] : "?";
	if (json) {
		printf("%s{\"type\":\"visual_tier\",\"tier\":\"%s\",\"reason\":", nlevels + nwindows ? ",\n" : "[\n", n);
		print_json_string(reason);
		putchar('}');
		nwindows++;
	} else {
		printf("visual tier: %s (%s)\n", n, reason);
	}
}

static void on_done(void *d, struct strata_shell_manager_v1 *m)
{
	(void)d; (void)m;
	if (json)
		printf("\n]\n");
	if (watch) {
		printf("--\n");
		nlevels = nwindows = 0;
		fflush(stdout);
	} else {
		done = true;
	}
}

static void on_stratum(void *d, struct strata_shell_manager_v1 *m, const char *name, const char *arg)
{
	(void)d; (void)m;
	if (watch) {
		printf("stratum %s%s%s\n", name, arg ? " " : "", arg ? arg : "");
		fflush(stdout);
	}
}

static void on_switcher(void *d, struct strata_shell_manager_v1 *m, uint32_t state, uint32_t id)
{
	(void)d; (void)m;
	if (watch) {
		static const char *const st[] = { "update", "commit", "cancel" };
		printf("switcher %s %u\n", state < 3 ? st[state] : "?", id);
		fflush(stdout);
	}
}

static const struct strata_shell_manager_v1_listener listener = {
	.level = on_level,
	.window = on_window,
	.visual_tier = on_tier,
	.done = on_done,
	.stratum = on_stratum,
	.switcher = on_switcher,
};

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version)
{
	(void)d; (void)version;
	if (strcmp(iface, strata_shell_manager_v1_interface.name) == 0)
		manager = wl_registry_bind(r, name, &strata_shell_manager_v1_interface, 1);
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name)
{
	(void)d; (void)r; (void)name;
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char **argv)
{
	if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
		fprintf(argc < 2 ? stderr : stdout,
			"Usage: strata-ctl state [--json] | watch | ACTION [ARGUMENT]\n"
			"Actions are the ones used in keys.conf, e.g.\n"
			"  strata-ctl level 2        strata-ctl pair left      strata-ctl float\n"
			"  strata-ctl spawn terminal strata-ctl visual-mode lite\n"
			"  strata-ctl stats          frame statistics since start or \"stats reset\"\n");
		return argc < 2 ? 2 : 0;
	}
	struct wl_display *dpy = wl_display_connect(NULL);
	if (!dpy) {
		fprintf(stderr, "strata-ctl: cannot connect to the Wayland display\n");
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &registry_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!manager) {
		fprintf(stderr, "strata-ctl: the compositor does not offer strata-shell-v1 to this program\n"
				"(is this strata-wm, and is strata-ctl installed in /usr/bin?)\n");
		return 1;
	}
	strata_shell_manager_v1_add_listener(manager, &listener, NULL);

	if (!strcmp(argv[1], "state") || !strcmp(argv[1], "watch")) {
		json = argc > 2 && !strcmp(argv[2], "--json");
		watch = !strcmp(argv[1], "watch");
		strata_shell_manager_v1_get_state(manager);
		while (!done && wl_display_dispatch(dpy) != -1)
			;
	} else {
		strata_shell_manager_v1_run_action(manager, argv[1], argc > 2 ? argv[2] : NULL);
		wl_display_roundtrip(dpy);
		/* "stats": the compositor has written the file by the time the
		 * roundtrip returns; print it. */
		if (!strcmp(argv[1], "stats") && argc < 3) {
			const char *rt = getenv("XDG_RUNTIME_DIR");
			char path[512], line[512];
			snprintf(path, sizeof path, "%s/strata-wm-stats", rt ? rt : "/tmp");
			FILE *f = fopen(path, "r");
			if (!f) {
				fprintf(stderr, "strata-ctl: no statistics at %s\n", path);
				return 1;
			}
			while (fgets(line, sizeof line, f))
				fputs(line, stdout);
			fclose(f);
		}
	}
	strata_shell_manager_v1_destroy(manager);
	wl_display_disconnect(dpy);
	return 0;
}
