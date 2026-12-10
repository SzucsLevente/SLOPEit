// SPDX-License-Identifier: GPL-3.0-or-later
/* Session lock (ext-session-lock-v1), used by strata-lock (Phase 4).
 * While locked, only lock surfaces get input. If the lock client dies without
 * unlocking, the screen stays covered and locked and the locker restarts
 * (DESIGN.md §3.11). */
#include <stdlib.h>
#include <wlr/types/wlr_session_lock_v1.h>

#include "server.h"

struct lock_surface {
	struct wlr_session_lock_surface_v1 *ls;
	struct wlr_scene_tree *tree;
	struct server *server;
	struct wl_listener destroy, map;
};

static void set_covers(struct server *s, bool on)
{
	struct output *o;
	wl_list_for_each(o, &s->outputs, link)
		wlr_scene_node_set_enabled(&o->lock_cover->node, on);
	/* Hide everything below the lock so nothing can be read through it. */
	wlr_scene_node_set_enabled(&s->trees.levels->node, !on);
	wlr_scene_node_set_enabled(&s->trees.top->node, !on);
	wlr_scene_node_set_enabled(&s->trees.fullscreen->node, !on);
	wlr_scene_node_set_enabled(&s->trees.overlay->node, !on);
	wlr_scene_node_set_enabled(&s->trees.unmanaged->node, !on);
	wlr_scene_node_set_enabled(&s->trees.dim->node, !on);
	outputs_schedule_frame(s);
}

static void lock_surface_map(struct wl_listener *l, void *data)
{
	(void)data;
	struct lock_surface *ls = wl_container_of(l, ls, map);
	seat_focus_surface(ls->server, ls->ls->surface);
}

static void lock_surface_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct lock_surface *ls = wl_container_of(l, ls, destroy);
	wl_list_remove(&ls->destroy.link);
	wl_list_remove(&ls->map.link);
	free(ls);
}

static void new_lock_surface(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, lock.new_surface);
	struct wlr_session_lock_surface_v1 *surf = data;
	struct output *o = surf->output->data;
	struct lock_surface *ls = calloc(1, sizeof *ls);
	ls->ls = surf;
	ls->server = s;
	ls->tree = wlr_scene_subsurface_tree_create(s->trees.lock, surf->surface);
	if (o) {
		wlr_scene_node_set_position(&ls->tree->node, o->full.x, o->full.y);
		wlr_session_lock_surface_v1_configure(surf, (uint32_t)o->full.width, (uint32_t)o->full.height);
	}
	ls->map.notify = lock_surface_map;
	wl_signal_add(&surf->surface->events.map, &ls->map);
	ls->destroy.notify = lock_surface_destroy;
	wl_signal_add(&surf->events.destroy, &ls->destroy);
}

static void lock_finish(struct server *s)
{
	wl_list_remove(&s->lock.new_surface.link);
	wl_list_remove(&s->lock.unlock.link);
	wl_list_remove(&s->lock.destroy.link);
	s->lock.lock = NULL;
}

static void lock_unlock(struct wl_listener *l, void *data)
{
	(void)data;
	struct server *s = wl_container_of(l, s, lock.unlock);
	lock_finish(s);
	s->lock.locked = false;
	set_covers(s, false);
	layer_focus_exclusive(s);
	LOG(INFO, "session unlocked");
}

static void lock_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct server *s = wl_container_of(l, s, lock.destroy);
	/* Destroyed without unlock: the locker crashed. Stay locked. */
	lock_finish(s);
	if (s->lock.locked) {
		LOG(ERROR, "lock client went away without unlocking; staying locked and restarting it");
		server_spawn(s, strata_config_get(&s->config, "session", "lock", "strata-lock"));
	}
}

static void new_lock(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (s->lock.lock) {
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	if (s->switcher.active)
		switcher_finish(s, false);
	s->lock.lock = lock;
	s->lock.locked = true;
	s->lock.new_surface.notify = new_lock_surface;
	wl_signal_add(&lock->events.new_surface, &s->lock.new_surface);
	s->lock.unlock.notify = lock_unlock;
	wl_signal_add(&lock->events.unlock, &s->lock.unlock);
	s->lock.destroy.notify = lock_destroy;
	wl_signal_add(&lock->events.destroy, &s->lock.destroy);
	set_covers(s, true);
	seat_focus_surface(s, NULL);
	wlr_session_lock_v1_send_locked(lock);
	LOG(INFO, "session locked");
}

void lock_init(struct server *s)
{
	s->lock_manager = wlr_session_lock_manager_v1_create(s->display);
	s->new_lock.notify = new_lock;
	wl_signal_add(&s->lock_manager->events.new_lock, &s->new_lock);
}
