// SPDX-License-Identifier: GPL-3.0-or-later
/* strata-shell-v1: state for the shell, actions from the shell and strata-ctl.
 * The global is offered only to STRATA's own executables. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "server.h"
#include "strata-shell-v1-protocol.h"

struct shell_client {
	struct wl_list link;          /* server.shell_clients */
	struct wl_resource *res;
	struct server *server;
	bool is_shell;
};

static bool client_exe(struct wl_client *client, char *out, size_t outlen)
{
	pid_t pid;
	uid_t uid;
	gid_t gid;
	wl_client_get_credentials(client, &pid, &uid, &gid);
	char link[64];
	snprintf(link, sizeof link, "/proc/%d/exe", (int)pid);
	ssize_t n = readlink(link, out, outlen - 1);
	if (n <= 0)
		return false;
	out[n] = '\0';
	return true;
}

static bool trusted_exe(const char *exe)
{
	static const char *const prefixes[] = {
		"/usr/bin/strata-", "/usr/lib/strata/", "/usr/local/bin/strata-", "/usr/local/lib/strata/",
	};
	for (size_t i = 0; i < sizeof prefixes / sizeof prefixes[0]; i++)
		if (strncmp(exe, prefixes[i], strlen(prefixes[i])) == 0)
			return true;
	return false;
}

static bool global_filter(const struct wl_client *client, const struct wl_global *global, void *data)
{
	struct server *s = data;
	if (global != s->shell_global)
		return true;
	if (getenv("STRATA_IPC_ALLOW_ANY")) /* development and tests only */
		return true;
	char exe[PATH_MAX];
	return client_exe((struct wl_client *)client, exe, sizeof exe) && trusted_exe(exe);
}

static uint32_t window_flags(struct server *s, struct view *v)
{
	struct level *lv = &s->levels[v->level];
	uint32_t f = 0;
	if (s->focused == v) f |= STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_FOCUSED;
	if (v->floating) f |= STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_FLOATING;
	if (v->fullscreen) f |= STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_FULLSCREEN;
	if (v->attention) f |= STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_ATTENTION;
	if (v->type == VIEW_XWAYLAND) f |= STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_XWAYLAND;
	if (lv->layout == LAYOUT_PAIR && (lv->pair[0] == v || lv->pair[1] == v))
		f |= STRATA_SHELL_MANAGER_V1_WINDOW_FLAGS_PAIRED;
	return f;
}

static void send_state(struct server *s, struct wl_resource *res)
{
	struct output *fo = output_focused(s);
	for (int i = 0; i < s->level_count; i++) {
		struct level *lv = &s->levels[i];
		uint32_t flags = 0;
		if (fo && fo->level == i) flags |= STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_CURRENT;
		if (output_showing_level(s, i)) flags |= STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_VISIBLE;
		if (lv->attention) flags |= STRATA_SHELL_MANAGER_V1_LEVEL_FLAGS_ATTENTION;
		strata_shell_manager_v1_send_level(res, (uint32_t)i + 1, lv->name,
						   (uint32_t)wl_list_length(&lv->views), flags);
	}
	for (int i = 0; i < s->level_count; i++) {
		struct view *v;
		wl_list_for_each(v, &s->levels[i].views, level_link) {
			const char *t = v->impl->title(v), *a = v->impl->app_id(v);
			strata_shell_manager_v1_send_window(res, v->id, (uint32_t)i + 1, (uint32_t)v->slot,
							    a ? a : "", t ? t : "", window_flags(s, v));
		}
	}
	strata_shell_manager_v1_send_visual_tier(res, (uint32_t)s->tier, s->tier_reason);
	strata_shell_manager_v1_send_done(res);
}

static void handle_destroy(struct wl_client *c, struct wl_resource *res)
{
	(void)c;
	wl_resource_destroy(res);
}

static void handle_get_state(struct wl_client *c, struct wl_resource *res)
{
	(void)c;
	struct shell_client *sc = wl_resource_get_user_data(res);
	send_state(sc->server, res);
}

static void handle_run_action(struct wl_client *c, struct wl_resource *res, const char *action, const char *arg)
{
	(void)c;
	struct shell_client *sc = wl_resource_get_user_data(res);
	action_run(sc->server, action, arg);
}

static const struct strata_shell_manager_v1_interface impl = {
	.destroy = handle_destroy,
	.get_state = handle_get_state,
	.run_action = handle_run_action,
};

/* The shell is the only way to launch programs and reach the system, so if it
 * exits (a crash, an OOM kill) the compositor starts it again: after 1 s, at
 * most 3 times a minute so a shell that cannot start does not loop. */
static void shell_lost(struct server *s);

static int restart_shell(void *data)
{
	struct server *s = data;
	if (s->shell_restart_pending) {
		/* 10 s after a restart: a shell that died before it connected
		 * never sends a disconnect, so count it here. */
		s->shell_restart_pending = false;
		if (!ipc_has_shell(s))
			shell_lost(s);
		return 0;
	}
	if (!ipc_has_shell(s)) {
		LOG(INFO, "starting the shell again");
		server_spawn(s, strata_config_get(&s->config, "session", "shell", NULL));
		s->shell_restart_pending = true;
		wl_event_source_timer_update(s->shell_restart_timer, 10000);
	}
	return 0;
}

static void shell_lost(struct server *s)
{
	if (!s->shell_managed || s->greeter || s->shutting_down)
		return;
	uint64_t t = now_ms();
	if (t - s->shell_restart_window > 60000) {
		s->shell_restart_window = t;
		s->shell_restarts = 0;
	}
	if (++s->shell_restarts > 3) {
		LOG(ERROR, "the shell exited %d times within a minute; not starting it again", s->shell_restarts - 1);
		return;
	}
	if (!s->shell_restart_timer)
		s->shell_restart_timer = wl_event_loop_add_timer(s->loop, restart_shell, s);
	s->shell_restart_pending = false;
	wl_event_source_timer_update(s->shell_restart_timer, 1000);
}

static void resource_destroy(struct wl_resource *res)
{
	struct shell_client *sc = wl_resource_get_user_data(res);
	struct server *s = sc->server;
	bool was_shell = sc->is_shell;
	wl_list_remove(&sc->link);
	free(sc);
	if (was_shell)
		shell_lost(s);
}

static void bind_shell(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct server *s = data;
	struct wl_resource *res = wl_resource_create(client, &strata_shell_manager_v1_interface, (int)version, id);
	if (!res) {
		wl_client_post_no_memory(client);
		return;
	}
	struct shell_client *sc = calloc(1, sizeof *sc);
	sc->res = res;
	sc->server = s;
	char exe[PATH_MAX];
	if (client_exe(client, exe, sizeof exe)) {
		const char *base = strrchr(exe, '/');
		sc->is_shell = base && strcmp(base + 1, "strata-shell") == 0;
	}
	wl_resource_set_implementation(res, &impl, sc, resource_destroy);
	wl_list_insert(&s->shell_clients, &sc->link);
	if (s->a11y.sticky) /* a restarted shell shows the readout again */
		strata_shell_manager_v1_send_stratum(res, "sticky-mods", ";");
}

static void flush_state(void *data)
{
	struct server *s = data;
	s->state_idle = NULL;
	struct shell_client *sc;
	wl_list_for_each(sc, &s->shell_clients, link)
		send_state(s, sc->res);
}

/* Many changes happen in one event-loop iteration; send one batch. */
void ipc_state_changed(struct server *s)
{
	if (wl_list_empty(&s->shell_clients) || s->state_idle)
		return;
	s->state_idle = wl_event_loop_add_idle(s->loop, flush_state, s);
}

void ipc_send_stratum(struct server *s, const char *name, const char *arg)
{
	struct shell_client *sc;
	wl_list_for_each(sc, &s->shell_clients, link)
		strata_shell_manager_v1_send_stratum(sc->res, name, arg);
}

void ipc_send_switcher(struct server *s, uint32_t state, uint32_t view_id)
{
	struct shell_client *sc;
	wl_list_for_each(sc, &s->shell_clients, link)
		strata_shell_manager_v1_send_switcher(sc->res, state, view_id);
}

bool ipc_has_shell(struct server *s)
{
	struct shell_client *sc;
	wl_list_for_each(sc, &s->shell_clients, link)
		if (sc->is_shell)
			return true;
	return false;
}

void ipc_init(struct server *s)
{
	s->shell_global = wl_global_create(s->display, &strata_shell_manager_v1_interface, 1, s, bind_shell);
	wl_display_set_global_filter(s->display, global_filter, s);
}
