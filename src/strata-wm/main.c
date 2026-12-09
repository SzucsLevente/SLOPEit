// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-wm: the STRATA Wayland compositor.
 *
 * Start-up order: configuration and theme -> backend -> renderer (chosen per
 * GPU, pixman for weak or unknown hardware, never llvmpipe) -> scene graph ->
 * protocols -> outputs/input -> the shell and autostart programs.
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xf86drm.h>
#if HAVE_XWAYLAND
#include <wlr/xwayland.h>
#endif
#include <wlr/render/pixman.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>

#include "server.h"

#ifndef STRATA_VERSION
#define STRATA_VERSION "dev"
#endif

uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* ------------------------------------------------------------- processes */

void server_spawn(struct server *s, const char *command)
{
	(void)s;
	if (!command || !*command)
		return;
	LOG(INFO, "spawn: %s", command);
	pid_t pid = fork();
	if (pid < 0) {
		LOG(ERROR, "fork: %s", strerror(errno));
		return;
	}
	if (pid > 0) {
		waitpid(pid, NULL, 0); /* the intermediate child exits at once */
		return;
	}
	/* Intermediate child: detach so the program is reparented to init or the
	 * user manager and no zombie stays with the compositor. */
	setsid();
	sigset_t set;
	sigemptyset(&set);
	sigprocmask(SIG_SETMASK, &set, NULL);
	signal(SIGCHLD, SIG_DFL);
	signal(SIGPIPE, SIG_DFL);
	if (fork() != 0)
		_exit(0);
	int devnull = open("/dev/null", O_RDONLY);
	if (devnull >= 0) {
		dup2(devnull, STDIN_FILENO);
		close(devnull);
	}
	/* One transient systemd scope per application: per-app accounting and a
	 * clean target for earlyoom. Falls back to a plain exec without a user
	 * manager (live sessions on a TTY, tests). */
	char path[PATH_MAX];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(path, sizeof path, "%s/systemd/private", rt ? rt : "/nonexistent");
	if (access("/usr/bin/systemd-run", X_OK) == 0 && access(path, F_OK) == 0 &&
	    !getenv("STRATA_NO_SCOPES")) {
		execl("/usr/bin/systemd-run", "systemd-run", "--user", "--scope", "--quiet",
		      "--collect", "--slice=app.slice", "--", "/bin/sh", "-c", command, (char *)NULL);
	}
	execl("/bin/sh", "/bin/sh", "-c", command, (char *)NULL);
	_exit(127);
}

/* --------------------------------------------------------------- renderer */

/* Intel gen3 (915/945/G33/Q35/Pineview): Mesa's i915 GLES2 is too buggy to
 * composite with (ARCHITECTURE.md §4.3). */
static const uint16_t intel_gen3_ids[] = {
	0x2582, 0x258a, 0x2592, 0x2772, 0x27a2, 0x27ae, 0x29b2, 0x29c2, 0x29d2,
	0xa001, 0xa011,
};

static bool gpu_wants_pixman(int fd, char *why, size_t whylen)
{
	if (fd < 0) {
		snprintf(why, whylen, "no DRM device");
		return true;
	}
	drmVersionPtr ver = drmGetVersion(fd);
	char drv[64] = "?";
	if (ver) {
		snprintf(drv, sizeof drv, "%s", ver->name);
		drmFreeVersion(ver);
	}
	char *render = drmGetRenderDeviceNameFromFd(fd);
	bool has_render = render != NULL;
	free(render);
	if (!has_render) {
		snprintf(why, whylen, "%s has no render node (no 3D acceleration)", drv);
		return true;
	}
	static const char *const sw[] = { "gma500", "simpledrm", "bochs-drm", "cirrus", "mgag200",
		"ast", "vboxvideo", "udl", "hyperv_drm" };
	for (size_t i = 0; i < sizeof sw / sizeof sw[0]; i++)
		if (strcmp(drv, sw[i]) == 0) {
			snprintf(why, whylen, "%s: KMS without usable 3D", drv);
			return true;
		}
	if (strcmp(drv, "i915") == 0) {
		drmDevicePtr dev = NULL;
		if (drmGetDevice2(fd, 0, &dev) == 0 && dev) {
			if (dev->bustype == DRM_BUS_PCI)
				for (size_t i = 0; i < sizeof intel_gen3_ids / sizeof intel_gen3_ids[0]; i++)
					if (dev->deviceinfo.pci->device_id == intel_gen3_ids[i]) {
						snprintf(why, whylen, "Intel gen3 (0x%04x): GLES2 driver unreliable",
							 intel_gen3_ids[i]);
						drmFreeDevice(&dev);
						return true;
					}
			drmFreeDevice(&dev);
		}
	}
	snprintf(why, whylen, "%s with a render node", drv);
	return false;
}

static void renderer_create(struct server *s)
{
	char why[160] = "";
	const char *want = getenv("STRATA_RENDERER");
	if (!want || !*want)
		want = strata_config_get(&s->config, "display", "renderer", "auto");
	if (strcmp(want, "auto") == 0)
		want = gpu_wants_pixman(wlr_backend_get_drm_fd(s->backend), why, sizeof why) ? "pixman" : "gles2";
	else
		snprintf(why, sizeof why, "set in configuration");

	if (strcmp(want, "gles2") == 0) {
		setenv("WLR_RENDERER", "gles2", 1);
		s->renderer = wlr_renderer_autocreate(s->backend);
		if (!s->renderer)
			LOG(INFO, "GLES2 renderer failed, falling back to pixman");
	}
	if (!s->renderer) {
		setenv("WLR_RENDERER", "pixman", 1);
		s->renderer = wlr_renderer_autocreate(s->backend);
	}
	if (!s->renderer) {
		LOG(ERROR, "no renderer could be created");
		exit(1);
	}
	s->software = wlr_renderer_is_pixman(s->renderer);
	s->renderer_name = s->software ? "pixman" : "gles2";
	LOG(INFO, "renderer: %s (%s)", s->renderer_name, why);
	unsetenv("WLR_RENDERER");
}

/* ------------------------------------------------------------ environment */

static void setup_environment(struct server *s)
{
	setenv("WAYLAND_DISPLAY", s->socket, 1);
	setenv("XDG_CURRENT_DESKTOP", "STRATA", 0);
	setenv("XDG_SESSION_DESKTOP", "strata", 0);
	setenv("XDG_SESSION_TYPE", "wayland", 1);
	setenv("QT_QPA_PLATFORM", "wayland;xcb", 0);
	/* Qt programs take the STRATA palette and Fusion style from qt6ct. */
	setenv("QT_QPA_PLATFORMTHEME", "qt6ct", 0);
	setenv("MOZ_ENABLE_WAYLAND", "1", 0);
	setenv("_JAVA_AWT_WM_NONREPARENTING", "1", 0);
	/* QtWebEngine browsers (Falkon): fewer renderer processes and a 128 MB
	 * disk cache; Chromium's low-end mode (smaller caches, less
	 * prerendering) below 1.5 GB of memory. ARCHITECTURE.md T8. */
	long mem_kb = 0;
	FILE *mi = fopen("/proc/meminfo", "re");
	if (mi) {
		if (fscanf(mi, "MemTotal: %ld", &mem_kb) != 1)
			mem_kb = 0;
		fclose(mi);
	}
	setenv("QTWEBENGINE_CHROMIUM_FLAGS",
	       mem_kb > 0 && mem_kb < 1536L * 1024
		       ? "--renderer-process-limit=2 --enable-low-end-device-mode --disk-cache-size=134217728"
		       : "--renderer-process-limit=4 --disk-cache-size=134217728",
	       0);
	if (s->software) {
		/* Without hardware GL, GPU toolkits would render through llvmpipe:
		 * slower and larger than their own software paths. */
		setenv("GSK_RENDERER", "cairo", 0);
		setenv("QT_QUICK_BACKEND", "software", 0);
	}
	unsetenv("DISPLAY"); /* set again by Xwayland */
}

static void export_to_user_manager(struct server *s)
{
	/* D-Bus- and systemd-activated programs (portals, notification clients)
	 * need to find this display. */
	/* Then the XDG autostart entries of installed programs (/etc/xdg/autostart),
	 * which systemd turns into user units: OnlyShowIn/NotShowIn follow
	 * XDG_CURRENT_DESKTOP=STRATA. */
	char cmd[512];
	snprintf(cmd, sizeof cmd,
		 "command -v systemctl >/dev/null && systemctl --user import-environment "
		 "WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE STRATA_VISUAL_TIER "
		 "GSK_RENDERER QT_QUICK_BACKEND QT_QPA_PLATFORMTHEME QTWEBENGINE_CHROMIUM_FLAGS 2>/dev/null && "
		 "systemctl --user start --no-block xdg-desktop-autostart.target 2>/dev/null");
	server_spawn(s, cmd);
}

/* ---------------------------------------------------------------- signals */

static int on_signal(int sig, void *data)
{
	struct server *s = data;
	if (sig == SIGHUP) {
		LOG(INFO, "SIGHUP: reloading configuration");
		server_reload(s);
	} else {
		LOG(INFO, "signal %d: exiting", sig);
		wl_display_terminate(s->display);
	}
	return 0;
}

void server_reload(struct server *s)
{
	strata_config_finish(&s->config);
	strata_config_load(&s->config);
	struct strata_theme t;
	char err[256];
	if (strata_theme_load(&t, s->config.theme, s->config.accent, err, sizeof err) == 0) {
		strata_theme_finish(&s->theme);
		s->theme = t;
	} else {
		LOG(ERROR, "keeping the current theme: %s", err);
	}
	bindings_free(s);
	bindings_load(s);
	input_apply_keyboard_config(s);
	outputs_apply_config(s);
	cursor_apply_config(s);
	input_apply_pointer_config(s);
	tier_init(s);
	arrange_all(s);
	theme_apply(s);
	ipc_state_changed(s);
}

/* --------------------------------------------------------------- shutdown */

static void unlisten(struct wl_listener *l)
{
	if (l->link.next) /* registered (structs are zeroed, so unused ones are NULL) */
		wl_list_remove(&l->link);
	l->link.next = l->link.prev = NULL;
}

/* wlroots 0.18 asserts that no listener is left on a signal when its object is
 * destroyed, so tear down in dependency order with every listener removed. */
static void server_finish(struct server *s)
{
	wl_display_destroy_clients(s->display);
	struct wl_listener *ls[] = {
		&s->new_output, &s->new_input, &s->new_xdg_toplevel, &s->new_xdg_popup,
		&s->new_layer_surface, &s->new_xdg_decoration, &s->request_cursor,
		&s->request_set_selection, &s->request_set_primary_selection, &s->request_start_drag,
		&s->start_drag, &s->cursor_motion, &s->cursor_motion_absolute, &s->cursor_button,
		&s->cursor_axis, &s->cursor_frame, &s->output_layout_change, &s->output_manager_apply,
		&s->output_manager_test, &s->new_lock, &s->xwayland_ready, &s->xwayland_new_surface,
		&s->activation_request, &s->new_idle_inhibitor, &s->cursor_shape_request, &s->gamma_set,
		&s->new_virtual_keyboard,
	};
	for (size_t i = 0; i < sizeof ls / sizeof ls[0]; i++)
		unlisten(ls[i]);
#if HAVE_XWAYLAND
	if (s->xwayland)
		wlr_xwayland_destroy(s->xwayland);
#endif
	/* The backend first: destroying outputs and input devices runs our
	 * handlers, which still use the scene graph and the cursor. */
	wlr_backend_destroy(s->backend);
	wlr_scene_node_destroy(&s->scene->tree.node);
	wlr_xcursor_manager_destroy(s->xcursor);
	wlr_cursor_destroy(s->cursor);
	wlr_allocator_destroy(s->allocator);
	wlr_renderer_destroy(s->renderer);
	wl_display_destroy(s->display);
	bindings_free(s);
	draw_finish();
	strata_theme_finish(&s->theme);
	strata_config_finish(&s->config);
}

/* ---------------------------------------------------------------- greeter */

/* greetd starts "strata-wm --greeter": the greeter is a direct child (not a
 * detached scope like apps), so its exit, after greetd has started the user
 * session, ends the compositor. */
static pid_t spawn_greeter(const char *command)
{
	pid_t pid = fork();
	if (pid < 0) {
		LOG(ERROR, "fork: %s", strerror(errno));
		return -1;
	}
	if (pid == 0) {
		sigset_t set;
		sigemptyset(&set);
		sigprocmask(SIG_SETMASK, &set, NULL);
		signal(SIGPIPE, SIG_DFL);
		execl("/bin/sh", "/bin/sh", "-c", command, (char *)NULL);
		_exit(127);
	}
	LOG(INFO, "greeter: %s (pid %d)", command, (int)pid);
	return pid;
}

static int on_child(int sig, void *data)
{
	(void)sig;
	struct server *s = data;
	int status;
	if (s->greeter_pid > 0 && waitpid(s->greeter_pid, &status, WNOHANG) == s->greeter_pid) {
		LOG(INFO, "greeter exited (status %d): exiting", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		s->greeter_pid = 0;
		wl_display_terminate(s->display);
	}
	return 0;
}

/* ------------------------------------------------------------------- main */

static void usage(FILE *f)
{
	fprintf(f,
		"Usage: strata-wm [options]\n"
		"  -s, --startup CMD   run CMD once the compositor is ready (repeatable)\n"
		"      --no-shell      do not start the shell from strata.conf\n"
		"      --greeter[=CMD] login screen: run CMD (default strata-greet) with no\n"
		"                      bindings, shell or autostart, and exit when it exits\n"
		"      --probe WxH     run the visual-tier benchmark for a WxH output and exit\n"
		"  -d, --debug         verbose log\n"
		"  -v, --version\n"
		"  -h, --help\n");
}

int main(int argc, char **argv)
{
	static const struct option longopts[] = {
		{ "startup", required_argument, NULL, 's' },
		{ "no-shell", no_argument, NULL, 'n' },
		{ "greeter", optional_argument, NULL, 'g' },
		{ "probe", required_argument, NULL, 'p' },
		{ "debug", no_argument, NULL, 'd' },
		{ "version", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 },
	};
	char *startup[16];
	int nstartup = 0, c;
	bool no_shell = false, debug = false;
	const char *greeter = NULL;
	while ((c = getopt_long(argc, argv, "s:dvh", longopts, NULL)) != -1) {
		switch (c) {
		case 's':
			if (nstartup < 16)
				startup[nstartup++] = optarg;
			break;
		case 'n': no_shell = true; break;
		case 'g': greeter = optarg ? optarg : "strata-greet"; break;
		case 'd': debug = true; break;
		case 'p': {
			int w = 0, h = 0;
			if (sscanf(optarg, "%dx%d", &w, &h) != 2 || w < 64 || h < 64 || w > 8192 || h > 8192) {
				fprintf(stderr, "--probe expects WIDTHxHEIGHT\n");
				return 2;
			}
			struct probe_result r;
			probe_run(&r, w, h, true);
			printf("tier=%s frame_ms=%.2f mem_mb=%lu reason=\"%s\"\n",
			       r.tier == TIER_FULL ? "full" : r.tier == TIER_LITE ? "lite" : "still",
			       r.frame_ms, r.mem_mb, r.reason);
			return 0;
		}
		case 'v': printf("strata-wm %s\n", STRATA_VERSION); return 0;
		case 'h': usage(stdout); return 0;
		default: usage(stderr); return 2;
		}
	}

	wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);
	struct server s = { 0 };
	s.greeter = greeter != NULL;
	wl_list_init(&s.outputs);
	wl_list_init(&s.keyboards);
	wl_list_init(&s.pointers);
	wl_list_init(&s.anims);
	wl_list_init(&s.shell_clients);

	if (strata_config_load(&s.config) < 0)
		LOG(INFO, "no strata.conf found, using built-in defaults");
	char err[256];
	if (strata_theme_load(&s.theme, s.config.theme, s.config.accent, err, sizeof err) < 0 &&
	    strata_theme_load(&s.theme, "basalt", NULL, err, sizeof err) < 0) {
		LOG(ERROR, "%s (install strata-theme or set STRATA_DATA_DIR)", err);
		return 1;
	}
	const char *worst = "";
	double contrast = strata_theme_min_contrast(&s.theme, &worst);
	if (contrast < 4.5)
		LOG(ERROR, "theme %s/%s: %s contrast is only %.1f:1", s.theme.id, s.theme.accent_name, worst, contrast);

	s.display = wl_display_create();
	s.loop = wl_display_get_event_loop(s.display);
	s.backend = wlr_backend_autocreate(s.loop, &s.session);
	if (!s.backend) {
		LOG(ERROR, "cannot create a backend (no seat or DRM device?)");
		return 1;
	}
	renderer_create(&s);
	wlr_renderer_init_wl_display(s.renderer, s.display);
	s.allocator = wlr_allocator_autocreate(s.backend, s.renderer);
	if (!s.allocator) {
		LOG(ERROR, "cannot create an allocator");
		return 1;
	}
	s.compositor = wlr_compositor_create(s.display, 6, s.renderer);
	wlr_subcompositor_create(s.display);
	wlr_data_device_manager_create(s.display);

	/* Scene graph, bottom to top (DESIGN.md §2). */
	s.scene = wlr_scene_create();
	s.trees.background = wlr_scene_tree_create(&s.scene->tree);
	s.trees.bottom = wlr_scene_tree_create(&s.scene->tree);
	s.trees.levels = wlr_scene_tree_create(&s.scene->tree);
	s.trees.top = wlr_scene_tree_create(&s.scene->tree);
	s.trees.fullscreen = wlr_scene_tree_create(&s.scene->tree);
	s.trees.unmanaged = wlr_scene_tree_create(&s.scene->tree);
	s.trees.dim = wlr_scene_tree_create(&s.scene->tree);
	s.trees.overlay = wlr_scene_tree_create(&s.scene->tree);
	s.trees.drag = wlr_scene_tree_create(&s.scene->tree);
	s.trees.lock = wlr_scene_tree_create(&s.scene->tree);

	draw_init();
	levels_init(&s);
	output_init(&s);
	xdg_init(&s);
	layer_init(&s);
	input_init(&s);
	input_apply_a11y_config(&s);
	bindings_load(&s);
	protocols_init(&s);
	lock_init(&s);
	ipc_init(&s);

	const char *sock = wl_display_add_socket_auto(s.display);
	if (!sock) {
		LOG(ERROR, "cannot create a Wayland socket");
		return 1;
	}
	snprintf(s.socket, sizeof s.socket, "%s", sock);
	setup_environment(&s);
	if (!s.greeter)
		xwayland_init(&s);

	if (!wlr_backend_start(s.backend)) {
		LOG(ERROR, "cannot start the backend");
		return 1;
	}
	if (!s.tier_reason[0]) /* not already probed when the first output appeared */
		tier_init(&s);
	LOG(INFO, "strata-wm %s on WAYLAND_DISPLAY=%s, theme %s/%s, tier %d (%s)", STRATA_VERSION,
	    s.socket, s.theme.id, s.theme.accent_name, s.tier, s.tier_reason);

	struct wl_event_source *sig[5] = {
		wl_event_loop_add_signal(s.loop, SIGTERM, on_signal, &s),
		wl_event_loop_add_signal(s.loop, SIGINT, on_signal, &s),
		wl_event_loop_add_signal(s.loop, SIGHUP, on_signal, &s),
		NULL, NULL,
	};
	signal(SIGPIPE, SIG_IGN);

	if (s.greeter) {
		sig[3] = wl_event_loop_add_signal(s.loop, SIGCHLD, on_child, &s);
		s.greeter_pid = spawn_greeter(greeter);
		if (s.greeter_pid < 0)
			wl_display_terminate(s.display);
	} else {
		export_to_user_manager(&s);
	}
	if (!no_shell && !s.greeter) {
		s.shell_managed = true;
		server_spawn(&s, strata_config_get(&s.config, "session", "shell", NULL));
	}
	/* Session helpers (the polkit agent), ";"-separated, before the user's autostart. */
	const char *agents = s.greeter ? NULL : strata_config_get(&s.config, "session", "agents", NULL);
	if (agents) {
		char *copy = strdup(agents), *save = NULL;
		for (char *a = strtok_r(copy, ";", &save); a; a = strtok_r(NULL, ";", &save)) {
			while (*a == ' ')
				a++;
			if (*a)
				server_spawn(&s, a);
		}
		free(copy);
	}
	const char *autostart = s.greeter ? NULL : strata_config_get(&s.config, "session", "autostart", NULL);
	if (autostart)
		server_spawn(&s, autostart);
	for (int i = 0; i < nstartup && !s.greeter; i++)
		server_spawn(&s, startup[i]);

	wl_display_run(s.display);
	s.shutting_down = true; /* clients going away now must not restart the shell */

	for (int i = 0; sig[i]; i++)
		wl_event_source_remove(sig[i]);
	server_finish(&s);
	return 0;
}
