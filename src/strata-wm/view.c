// SPDX-License-Identifier: GPL-3.0-or-later
/* Views (windows): the parts shared by xdg-shell and Xwayland windows, and
 * the xdg-shell implementation. */
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/util/edges.h>

#include "server.h"

static struct wl_list all_views = { &all_views, &all_views }; /* view.level_link is per level; this is global */

struct view_entry {
	struct wl_list link;
	struct view *view;
};

static void track(struct view *v, bool add)
{
	if (add) {
		struct view_entry *e = calloc(1, sizeof *e);
		e->view = v;
		wl_list_insert(&all_views, &e->link);
		return;
	}
	struct view_entry *e, *tmp;
	wl_list_for_each_safe(e, tmp, &all_views, link)
		if (e->view == v) {
			wl_list_remove(&e->link);
			free(e);
		}
}

static struct view_entry *find_xdg(struct wlr_xdg_toplevel *t)
{
	struct view_entry *e;
	wl_list_for_each(e, &all_views, link)
		if (e->view->type == VIEW_XDG && e->view->xdg == t)
			return e;
	return NULL;
}

static struct wlr_box xdg_geometry(struct view *v)
{
	struct wlr_box geo = { 0 };
	if (v->type == VIEW_XDG)
		wlr_xdg_surface_get_geometry(v->xdg->base, &geo);
	return geo;
}

/* ------------------------------------------------------------ common part */

void view_init_common(struct view *v, struct server *s, enum view_type type, const struct view_impl *impl)
{
	v->server = s;
	v->type = type;
	v->impl = impl;
	v->id = ++s->next_view_id;
	v->level = -1;
	v->ssd = true;
	v->open_progress = 1.0;
	wl_list_init(&v->level_link);
	v->tree = wlr_scene_tree_create(s->trees.levels);
	wlr_scene_node_set_enabled(&v->tree->node, false);
	struct node_tag *tag = calloc(1, sizeof *tag);
	tag->kind = NODE_VIEW;
	tag->view = v;
	v->tree->node.data = tag;
	float c[4] = { 0, 0, 0, 1 };
	uint32_t shade = s->theme.color[STRATA_COLOR_VOID];
	c[0] = (float)strata_r(shade);
	c[1] = (float)strata_g(shade);
	c[2] = (float)strata_b(shade);
	v->shelf = wlr_scene_rect_create(v->tree, 1, 1, c);
	wlr_scene_node_set_enabled(&v->shelf->node, false);
	track(v, true);
}

void view_destroy_common(struct view *v)
{
	track(v, false);
	free(v->tree->node.data);
	v->tree->node.data = NULL;
	wlr_scene_node_destroy(&v->tree->node);
}

struct view *view_from_surface(struct server *s, struct wlr_surface *surface)
{
	(void)s;
	struct view_entry *e;
	wl_list_for_each(e, &all_views, link)
		if (e->view->mapped && e->view->impl->surface(e->view) == surface)
			return e->view;
	return NULL;
}

static struct wlr_scene_node *content_clip_node(struct view *v)
{
	if (!v->content)
		return NULL;
	if (v->type == VIEW_XWAYLAND)
		return &v->content->node;
	/* An xdg scene tree's first child is the surface's subsurface tree. */
	struct wlr_scene_node *n;
	wl_list_for_each(n, &v->content->children, link)
		return n;
	return NULL;
}

void view_update_clip(struct view *v)
{
	struct wlr_scene_node *n = content_clip_node(v);
	if (!n)
		return;
	struct wlr_box geo = xdg_geometry(v);
	int h = (int)(v->content_h * v->open_progress + 0.5);
	struct wlr_box clip = { geo.x, geo.y, v->content_w, h > 0 ? h : 1 };
	if (v->content_w <= 0 || v->content_h <= 0)
		wlr_scene_subsurface_tree_set_clip(n, NULL);
	else
		wlr_scene_subsurface_tree_set_clip(n, &clip);
}

static void position_content(struct view *v)
{
	if (!v->content)
		return;
	int rh = ridge_height(v);
	struct wlr_box geo = xdg_geometry(v);
	wlr_scene_node_set_position(&v->content->node, -geo.x, rh - geo.y);
}

void view_set_box(struct view *v, struct wlr_box box)
{
	v->box = box;
	int rh = ridge_height(v);
	v->content_w = box.width;
	v->content_h = box.height - rh > 1 ? box.height - rh : 1;
	wlr_scene_node_set_position(&v->tree->node, box.x, box.y);
	position_content(v);
	v->impl->configure(v, box.x, box.y + rh, v->content_w, v->content_h);
	ridge_update(v, false);

	bool shelf = v->floating && !v->fullscreen && v->server->tier == TIER_FULL;
	int off = v->server->theme.shelf;
	wlr_scene_node_set_enabled(&v->shelf->node, shelf);
	if (shelf) {
		wlr_scene_rect_set_size(v->shelf, box.width, box.height);
		wlr_scene_node_set_position(&v->shelf->node, off, off);
		wlr_scene_node_lower_to_bottom(&v->shelf->node);
	}
	view_update_clip(v);
}

void view_update_title(struct view *v)
{
	if (v->foreign) {
		const char *t = v->impl->title(v), *a = v->impl->app_id(v);
		wlr_foreign_toplevel_handle_v1_set_title(v->foreign, t ? t : "");
		wlr_foreign_toplevel_handle_v1_set_app_id(v->foreign, a ? a : "");
	}
	ridge_update(v, false);
	ipc_state_changed(v->server);
}

void view_focus(struct view *v)
{
	struct server *s = v ? v->server : NULL;
	if (!v)
		return;
	struct view *prev = s->focused;
	if (prev == v) {
		if (!s->exclusive_layer && !s->lock.locked)
			seat_focus_surface(s, v->impl->surface(v));
		return;
	}
	if (prev && prev->mapped) {
		prev->impl->set_activated(prev, false);
		if (prev->foreign)
			wlr_foreign_toplevel_handle_v1_set_activated(prev->foreign, false);
	}
	s->focused = v;
	v->attention = false;
	struct level *lv = &s->levels[v->level];
	/* In a PAIR, a window that is not one of the two takes the place of the
	 * half that had focus (DESIGN.md §4). */
	if (lv->layout == LAYOUT_PAIR && !v->floating && lv->pair[0] != v && lv->pair[1] != v) {
		int side = prev && lv->pair[1] == prev ? 1 : 0;
		lv->pair[side] = v;
	}
	wl_list_remove(&v->level_link);
	wl_list_insert(&lv->views, &v->level_link);
	if (v->floating)
		wlr_scene_node_raise_to_top(&v->tree->node);
	v->impl->set_activated(v, true);
	if (v->foreign)
		wlr_foreign_toplevel_handle_v1_set_activated(v->foreign, true);
	if (!s->exclusive_layer && !s->lock.locked)
		seat_focus_surface(s, v->impl->surface(v));
	if (prev && prev->mapped)
		ridge_update(prev, false);
	ridge_update(v, false);
	lv->attention = false;
	arrange_level(s, v->level);
	ipc_state_changed(s);
}

void view_set_attention(struct view *v)
{
	v->attention = true;
	v->server->levels[v->level].attention = true;
	ridge_update(v, false);
	ipc_state_changed(v->server);
}

/* xdg-activation and foreign-toplevel activation: focus only within the
 * level on screen; never pull the user to another level (DESIGN.md §4). */
void view_request_activate(struct view *v)
{
	struct server *s = v->server;
	struct output *o = output_focused(s);
	if (o && o->level == v->level)
		view_focus(v);
	else
		view_set_attention(v);
}

static void open_step(struct anim *a, double t)
{
	struct view *v = a->data;
	v->open_progress = t;
	view_update_clip(v);
}

static void open_done(struct anim *a)
{
	struct view *v = a->data;
	v->open_progress = 1.0;
	view_update_clip(v);
}

static void foreign_activate(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, foreign_activate);
	struct output *o = output_focused(v->server);
	if (o && o->level != v->level)
		level_go(v->server, v->level, true);
	view_focus(v);
}

static void foreign_close(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, foreign_close);
	v->impl->close(v);
}

static void foreign_fullscreen(struct wl_listener *l, void *data)
{
	struct view *v = wl_container_of(l, v, foreign_fullscreen);
	const struct wlr_foreign_toplevel_handle_v1_fullscreen_event *ev = data;
	view_set_fullscreen(v, ev->fullscreen);
}

void view_map(struct view *v)
{
	struct server *s = v->server;
	v->mapped = true;
	struct view *parent = v->impl->parent ? v->impl->parent(v) : NULL;
	v->floating = v->impl->wants_float(v);
	int level = parent && parent->mapped ? parent->level : level_current_index(s);
	level_add_view(s, v, level);

	v->foreign = wlr_foreign_toplevel_handle_v1_create(s->foreign);
	if (v->foreign) {
		v->foreign_activate.notify = foreign_activate;
		wl_signal_add(&v->foreign->events.request_activate, &v->foreign_activate);
		v->foreign_close.notify = foreign_close;
		wl_signal_add(&v->foreign->events.request_close, &v->foreign_close);
		v->foreign_fullscreen.notify = foreign_fullscreen;
		wl_signal_add(&v->foreign->events.request_fullscreen, &v->foreign_fullscreen);
		struct output *o = output_showing_level(s, level);
		if (o)
			wlr_foreign_toplevel_handle_v1_output_enter(v->foreign, o->wlr);
	}
	view_update_title(v);

	struct output *fo = output_focused(s);
	int ms = tier_duration(s, s->theme.motion.window_open);
	if (ms > 0 && !v->floating) {
		v->open_progress = 0.0;
		anim_start(s, &v->open_anim, ms, EASE_DECEL, open_step, open_done, v);
	}
	if (fo && fo->level == level)
		view_focus(v);
	else
		view_set_attention(v);
	arrange_level(s, level);
	ipc_state_changed(s);
}

/* ------------------------------------------------------- close animation */

/* The client's buffers go away with the window, so closing animates a copy:
 * new scene buffers that hold (and lock) the same wlr_buffers, fading and
 * dropping a few pixels, then freed. FULL only: blending a whole window every
 * frame is the cost LITE and STILL avoid (DESIGN.md §6-7). */
struct close_snapshot {
	struct anim anim;
	struct wlr_scene_tree *tree;
	int buffers;
};

static void snapshot_buffer(struct wlr_scene_buffer *sb, int sx, int sy, void *data)
{
	struct close_snapshot *c = data;
	if (!sb->buffer)
		return;
	struct wlr_scene_buffer *copy = wlr_scene_buffer_create(c->tree, sb->buffer);
	if (!copy)
		return;
	wlr_scene_buffer_set_dest_size(copy, sb->dst_width, sb->dst_height);
	wlr_scene_buffer_set_source_box(copy, &sb->src_box);
	wlr_scene_buffer_set_transform(copy, sb->transform);
	wlr_scene_node_set_position(&copy->node, sx, sy);
	c->buffers++;
}

static void close_step(struct anim *a, double t)
{
	struct close_snapshot *c = a->data;
	struct wlr_scene_node *n;
	wl_list_for_each(n, &c->tree->children, link)
		if (n->type == WLR_SCENE_NODE_BUFFER)
			wlr_scene_buffer_set_opacity(wlr_scene_buffer_from_node(n), (float)(1.0 - t));
	wlr_scene_node_set_position(&c->tree->node, 0, (int)(t * 16));
}

static void close_done(struct anim *a)
{
	struct close_snapshot *c = a->data;
	wlr_scene_node_destroy(&c->tree->node);
	free(c);
}

static void close_animate(struct view *v)
{
	struct server *s = v->server;
	int ms = tier_duration(s, s->theme.motion.window_close);
	struct output *o = output_showing_level(s, v->level);
	if (ms <= 0 || s->tier != TIER_FULL || !o || v->fullscreen || !v->tree->node.parent)
		return;
	struct close_snapshot *c = calloc(1, sizeof *c);
	c->tree = wlr_scene_tree_create(v->tree->node.parent);
	wlr_scene_node_place_above(&c->tree->node, &v->tree->node);
	wlr_scene_node_for_each_buffer(&v->tree->node, snapshot_buffer, c);
	if (c->buffers == 0) {
		wlr_scene_node_destroy(&c->tree->node);
		free(c);
		return;
	}
	anim_start(s, &c->anim, ms, EASE_ACCEL, close_step, close_done, c);
}

void view_unmap(struct view *v)
{
	struct server *s = v->server;
	if (!v->mapped)
		return;
	close_animate(v);
	anim_cancel(s, &v->open_anim);
	v->open_progress = 1.0;
	if (s->switcher.active)
		switcher_finish(s, false);
	if (s->grab_view == v) {
		s->cursor_mode = CURSOR_PASSTHROUGH;
		s->grab_view = NULL;
	}
	v->mapped = false;
	if (v->foreign) {
		wl_list_remove(&v->foreign_activate.link);
		wl_list_remove(&v->foreign_close.link);
		wl_list_remove(&v->foreign_fullscreen.link);
		wlr_foreign_toplevel_handle_v1_destroy(v->foreign);
		v->foreign = NULL;
	}
	int level = v->level;
	level_remove_view(s, v);
	if (s->focused == v) {
		s->focused = NULL;
		focus_level_top(s);
	}
	arrange_level(s, level);
	level_prune(s);
	ipc_state_changed(s);
}

struct view *view_at(struct server *s, double lx, double ly, struct wlr_surface **surface,
		     double *sx, double *sy, enum ridge_part *part)
{
	*surface = NULL;
	if (part)
		*part = PART_NONE;
	struct wlr_scene_node *node = wlr_scene_node_at(&s->scene->tree.node, lx, ly, sx, sy);
	if (!node)
		return NULL;
	if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(node);
		struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(b);
		if (ss)
			*surface = ss->surface;
	}
	for (struct wlr_scene_node *n = node; n; n = n->parent ? &n->parent->node : NULL) {
		struct node_tag *tag = n->data;
		if (!tag)
			continue;
		if (tag->kind == NODE_RIDGE && part) {
			*part = ridge_hit(tag->view, lx - tag->view->box.x, ly - tag->view->box.y);
			return tag->view;
		}
		if (tag->kind == NODE_VIEW)
			return tag->view;
		return NULL; /* layer surface, unmanaged X window, lock surface */
	}
	return NULL;
}

/* ------------------------------------------------------------ xdg-shell */

static struct view *xdg_parent(struct view *v)
{
	if (!v->xdg->parent)
		return NULL;
	struct view_entry *e = find_xdg(v->xdg->parent);
	return e ? e->view : NULL;
}

static void xdg_configure(struct view *v, int x, int y, int w, int h)
{
	(void)x;
	(void)y;
	if (v->xdg->base->initialized)
		wlr_xdg_toplevel_set_size(v->xdg, w, h);
}

static void xdg_set_activated(struct view *v, bool on)
{
	if (v->xdg->base->initialized)
		wlr_xdg_toplevel_set_activated(v->xdg, on);
}

static void xdg_set_fullscreen(struct view *v, bool on)
{
	if (v->xdg->base->initialized)
		wlr_xdg_toplevel_set_fullscreen(v->xdg, on);
}

static void xdg_set_tiled(struct view *v, bool tiled)
{
	if (!v->xdg->base->initialized)
		return;
	wlr_xdg_toplevel_set_tiled(v->xdg, tiled ? WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT
						: WLR_EDGE_NONE);
	/* Clients without the tiled state (xdg-shell v1) understand maximized. */
	wlr_xdg_toplevel_set_maximized(v->xdg, tiled);
}

static void xdg_close(struct view *v) { wlr_xdg_toplevel_send_close(v->xdg); }
static const char *xdg_title(struct view *v) { return v->xdg->title; }
static const char *xdg_app_id(struct view *v) { return v->xdg->app_id; }
static struct wlr_surface *xdg_surface(struct view *v) { return v->xdg->base->surface; }

static void xdg_preferred_size(struct view *v, int *w, int *h)
{
	struct wlr_box geo = xdg_geometry(v);
	*w = geo.width > 0 ? geo.width : 640;
	*h = geo.height > 0 ? geo.height : 480;
	if (v->xdg->current.min_width > *w)
		*w = v->xdg->current.min_width;
	if (v->xdg->current.min_height > *h)
		*h = v->xdg->current.min_height;
}

static bool xdg_wants_float(struct view *v)
{
	struct wlr_xdg_toplevel_state *st = &v->xdg->current;
	if (v->xdg->parent)
		return true; /* dialogs float, centred on their parent */
	return st->min_width > 0 && st->min_height > 0 &&
	       st->min_width == st->max_width && st->min_height == st->max_height;
}

static const struct view_impl xdg_impl = {
	.configure = xdg_configure,
	.set_activated = xdg_set_activated,
	.set_fullscreen = xdg_set_fullscreen,
	.set_tiled = xdg_set_tiled,
	.close = xdg_close,
	.title = xdg_title,
	.app_id = xdg_app_id,
	.surface = xdg_surface,
	.preferred_size = xdg_preferred_size,
	.wants_float = xdg_wants_float,
	.parent = xdg_parent,
};

static void xdg_map(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, map);
	view_map(v);
}

static void xdg_unmap(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, unmap);
	view_unmap(v);
}

static void xdg_commit(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, commit);
	struct server *s = v->server;
	if (v->xdg->base->initial_commit) {
		/* Size the first buffer for where the window will go, so it does
		 * not appear at one size and jump to another. */
		if (v->xdg_deco)
			wlr_xdg_toplevel_decoration_v1_set_mode(v->xdg_deco,
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
		struct output *o = output_focused(s);
		if (!xdg_wants_float(v) && o) {
			int rh = s->theme.ridge;
			wlr_xdg_toplevel_set_size(v->xdg, o->usable.width, o->usable.height - rh);
			xdg_set_tiled(v, true);
		} else {
			wlr_xdg_toplevel_set_size(v->xdg, 0, 0);
		}
		return;
	}
	if (!v->mapped)
		return;
	position_content(v);
	if (v->floating && !v->fullscreen) {
		/* Floating windows choose their own size. */
		struct wlr_box geo = xdg_geometry(v);
		int rh = ridge_height(v);
		if (geo.width > 0 && (geo.width != v->content_w || geo.height != v->content_h)) {
			v->box.width = geo.width;
			v->box.height = geo.height + rh;
			v->float_box = v->box;
			v->content_w = geo.width;
			v->content_h = geo.height;
			ridge_update(v, false);
			if (v->shelf->node.enabled)
				wlr_scene_rect_set_size(v->shelf, v->box.width, v->box.height);
		}
	}
	view_update_clip(v);
}

static void xdg_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, destroy);
	wl_list_remove(&v->map.link);
	wl_list_remove(&v->unmap.link);
	wl_list_remove(&v->commit.link);
	wl_list_remove(&v->destroy.link);
	wl_list_remove(&v->request_fullscreen.link);
	wl_list_remove(&v->request_maximize.link);
	wl_list_remove(&v->request_move.link);
	wl_list_remove(&v->request_resize.link);
	wl_list_remove(&v->set_title.link);
	wl_list_remove(&v->set_app_id.link);
	if (v->xdg_deco) {
		wl_list_remove(&v->deco_request_mode.link);
		wl_list_remove(&v->deco_destroy.link);
	}
	view_destroy_common(v);
	free(v);
}

static void xdg_request_fullscreen(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, request_fullscreen);
	if (v->mapped)
		view_set_fullscreen(v, v->xdg->requested.fullscreen);
	else if (v->xdg->base->initialized)
		wlr_xdg_surface_schedule_configure(v->xdg->base);
}

static void xdg_request_maximize(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, request_maximize);
	/* "Maximize" means "take the whole Focus stratum": unfloat. */
	if (v->mapped && v->floating && v->xdg->requested.maximized)
		view_toggle_float(v);
	if (v->xdg->base->initialized)
		wlr_xdg_surface_schedule_configure(v->xdg->base);
}

static void xdg_request_move(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, request_move);
	if (v->floating)
		cursor_begin_grab(v->server, v, CURSOR_MOVE, 0);
}

static void xdg_request_resize(struct wl_listener *l, void *data)
{
	struct view *v = wl_container_of(l, v, request_resize);
	const struct wlr_xdg_toplevel_resize_event *ev = data;
	if (v->floating)
		cursor_begin_grab(v->server, v, CURSOR_RESIZE, ev->edges);
}

static void xdg_set_title(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, set_title);
	if (v->mapped)
		view_update_title(v);
}

static void xdg_set_app_id(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, set_app_id);
	if (v->mapped)
		view_update_title(v);
}

static void new_xdg_toplevel(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_xdg_toplevel);
	struct wlr_xdg_toplevel *t = data;
	struct view *v = calloc(1, sizeof *v);
	v->xdg = t;
	view_init_common(v, s, VIEW_XDG, &xdg_impl);
	/* Our unmap listener goes first: the close animation snapshots the
	 * window's buffers before the scene hides them. */
	v->unmap.notify = xdg_unmap;
	wl_signal_add(&t->base->surface->events.unmap, &v->unmap);
	v->content = wlr_scene_xdg_surface_create(v->tree, t->base);
	t->base->data = v->content; /* parent tree for its popups */

	v->map.notify = xdg_map;
	wl_signal_add(&t->base->surface->events.map, &v->map);
	v->commit.notify = xdg_commit;
	wl_signal_add(&t->base->surface->events.commit, &v->commit);
	v->destroy.notify = xdg_destroy;
	wl_signal_add(&t->events.destroy, &v->destroy);
	v->request_fullscreen.notify = xdg_request_fullscreen;
	wl_signal_add(&t->events.request_fullscreen, &v->request_fullscreen);
	v->request_maximize.notify = xdg_request_maximize;
	wl_signal_add(&t->events.request_maximize, &v->request_maximize);
	v->request_move.notify = xdg_request_move;
	wl_signal_add(&t->events.request_move, &v->request_move);
	v->request_resize.notify = xdg_request_resize;
	wl_signal_add(&t->events.request_resize, &v->request_resize);
	v->set_title.notify = xdg_set_title;
	wl_signal_add(&t->events.set_title, &v->set_title);
	v->set_app_id.notify = xdg_set_app_id;
	wl_signal_add(&t->events.set_app_id, &v->set_app_id);
}

/* ----------------------------------------------------------------- popups */

struct popup {
	struct wlr_xdg_popup *popup;
	struct server *server;
	struct wl_listener commit, destroy;
};

static void popup_unconstrain(struct popup *p)
{
	struct server *s = p->server;
	struct wlr_surface *root = p->popup->parent;
	/* Find the toplevel (or layer surface) at the root of the popup chain. */
	struct wlr_xdg_surface *xs;
	while ((xs = wlr_xdg_surface_try_from_wlr_surface(root)) && xs->role == WLR_XDG_SURFACE_ROLE_POPUP)
		root = xs->popup->parent;
	int ox = 0, oy = 0;
	struct view *v = view_from_surface(s, root);
	if (v) {
		ox = v->box.x;
		oy = v->box.y + ridge_height(v);
	} else {
		struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(root);
		if (ls && ls->data) {
			struct wlr_scene_tree *t = ls->data;
			wlr_scene_node_coords(&t->node, &ox, &oy);
		}
	}
	struct output *o = output_at(s, ox + 1, oy + 1);
	if (!o)
		o = output_focused(s);
	if (!o)
		return;
	struct wlr_box box = { o->full.x - ox, o->full.y - oy, o->full.width, o->full.height };
	wlr_xdg_popup_unconstrain_from_box(p->popup, &box);
}

static void popup_commit(struct wl_listener *l, void *data)
{
	(void)data;
	struct popup *p = wl_container_of(l, p, commit);
	if (p->popup->base->initial_commit) {
		popup_unconstrain(p);
		wlr_xdg_surface_schedule_configure(p->popup->base);
	}
}

static void popup_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct popup *p = wl_container_of(l, p, destroy);
	wl_list_remove(&p->commit.link);
	wl_list_remove(&p->destroy.link);
	free(p);
}

static void new_xdg_popup(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_xdg_popup);
	struct wlr_xdg_popup *xp = data;
	struct wlr_scene_tree *parent_tree = NULL;
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xp->parent);
	if (parent)
		parent_tree = parent->data;
	else {
		struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(xp->parent);
		if (ls)
			parent_tree = ls->data;
	}
	if (!parent_tree)
		return;
	xp->base->data = wlr_scene_xdg_surface_create(parent_tree, xp->base);
	struct popup *p = calloc(1, sizeof *p);
	p->popup = xp;
	p->server = s;
	p->commit.notify = popup_commit;
	wl_signal_add(&xp->base->surface->events.commit, &p->commit);
	p->destroy.notify = popup_destroy;
	wl_signal_add(&xp->events.destroy, &p->destroy);
}

/* ------------------------------------------------------------ decorations */

static void deco_request_mode(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, deco_request_mode);
	/* STRATA always decorates: the ridge carries the level tag and the
	 * window controls, in the same place for every window. */
	if (v->xdg->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(v->xdg_deco, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void deco_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, deco_destroy);
	wl_list_remove(&v->deco_request_mode.link);
	wl_list_remove(&v->deco_destroy.link);
	v->xdg_deco = NULL;
}

static void new_xdg_decoration(struct wl_listener *l, void *data)
{
	(void)l;
	struct wlr_xdg_toplevel_decoration_v1 *d = data;
	struct view_entry *e = find_xdg(d->toplevel);
	if (!e)
		return;
	struct view *v = e->view;
	v->xdg_deco = d;
	v->deco_request_mode.notify = deco_request_mode;
	wl_signal_add(&d->events.request_mode, &v->deco_request_mode);
	v->deco_destroy.notify = deco_destroy;
	wl_signal_add(&d->events.destroy, &v->deco_destroy);
	if (d->toplevel->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(d, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

void xdg_init(struct server *s)
{
	s->xdg_shell = wlr_xdg_shell_create(s->display, 6);
	s->new_xdg_toplevel.notify = new_xdg_toplevel;
	wl_signal_add(&s->xdg_shell->events.new_toplevel, &s->new_xdg_toplevel);
	s->new_xdg_popup.notify = new_xdg_popup;
	wl_signal_add(&s->xdg_shell->events.new_popup, &s->new_xdg_popup);

	struct wlr_xdg_decoration_manager_v1 *deco = wlr_xdg_decoration_manager_v1_create(s->display);
	s->new_xdg_decoration.notify = new_xdg_decoration;
	wl_signal_add(&deco->events.new_toplevel_decoration, &s->new_xdg_decoration);
	/* GTK 3 negotiates decorations with KDE's older protocol. */
	struct wlr_server_decoration_manager *kde = wlr_server_decoration_manager_create(s->display);
	wlr_server_decoration_manager_set_default_mode(kde, WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	s->foreign = wlr_foreign_toplevel_manager_v1_create(s->display);
}
