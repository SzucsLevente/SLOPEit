// SPDX-License-Identifier: GPL-3.0-or-later
/* X11 programs through Xwayland, started lazily: the X server only runs once
 * the first X11 client connects (ARCHITECTURE.md §2.2). Managed X windows are
 * views like any other; override-redirect windows (menus, tooltips) are drawn
 * where X places them, above the levels. */
#include "server.h"

#if HAVE_XWAYLAND
#include <stdlib.h>
#include <wlr/xwayland.h>
#include <xcb/xcb_icccm.h>

struct unmanaged {
	struct wlr_xwayland_surface *xs;
	struct server *server;
	struct wlr_scene_tree *tree;
	struct node_tag tag;
	struct wl_listener associate, dissociate, map, unmap, destroy, request_configure, set_geometry;
};

/* ------------------------------------------------------------ managed */

static void x_configure(struct view *v, int x, int y, int w, int h)
{
	wlr_xwayland_surface_configure(v->xsurface, (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
}

static void x_set_activated(struct view *v, bool on)
{
	wlr_xwayland_surface_activate(v->xsurface, on);
	if (on)
		wlr_xwayland_surface_restack(v->xsurface, NULL, XCB_STACK_MODE_ABOVE);
}

static void x_set_fullscreen(struct view *v, bool on) { wlr_xwayland_surface_set_fullscreen(v->xsurface, on); }
static void x_set_tiled(struct view *v, bool tiled) { wlr_xwayland_surface_set_maximized(v->xsurface, tiled); }
static void x_close(struct view *v) { wlr_xwayland_surface_close(v->xsurface); }
static const char *x_title(struct view *v) { return v->xsurface->title; }
static const char *x_app_id(struct view *v) { return v->xsurface->class; }
static struct wlr_surface *x_surface(struct view *v) { return v->xsurface->surface; }

static void x_preferred_size(struct view *v, int *w, int *h)
{
	*w = v->xsurface->width > 0 ? v->xsurface->width : 640;
	*h = v->xsurface->height > 0 ? v->xsurface->height : 480;
}

static bool x_wants_float(struct view *v)
{
	struct wlr_xwayland_surface *xs = v->xsurface;
	if (xs->parent || xs->modal)
		return true;
	xcb_size_hints_t *h = xs->size_hints;
	return h && h->min_width > 0 && h->min_width == h->max_width && h->min_height == h->max_height;
}

static struct view *x_parent(struct view *v)
{
	if (!v->xsurface->parent || !v->xsurface->parent->surface)
		return NULL;
	return view_from_surface(v->server, v->xsurface->parent->surface);
}

static const struct view_impl x_impl = {
	.configure = x_configure,
	.set_activated = x_set_activated,
	.set_fullscreen = x_set_fullscreen,
	.set_tiled = x_set_tiled,
	.close = x_close,
	.title = x_title,
	.app_id = x_app_id,
	.surface = x_surface,
	.preferred_size = x_preferred_size,
	.wants_float = x_wants_float,
	.parent = x_parent,
};

static void x_map(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, map);
	v->content = wlr_scene_subsurface_tree_create(v->tree, v->xsurface->surface);
	/* "No title bar" via Motif hints means the program draws its own. */
	v->ssd = !(v->xsurface->decorations & (WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE |
					       WLR_XWAYLAND_SURFACE_DECORATIONS_NO_BORDER));
	view_map(v);
}

static void x_unmap(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, unmap);
	view_unmap(v);
	if (v->content) {
		wlr_scene_node_destroy(&v->content->node);
		v->content = NULL;
	}
}

static void x_commit(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, commit);
	if (v->mapped)
		view_update_clip(v);
}

static void x_associate(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, associate);
	struct wlr_surface *surf = v->xsurface->surface;
	v->map.notify = x_map;
	wl_signal_add(&surf->events.map, &v->map);
	v->unmap.notify = x_unmap;
	wl_signal_add(&surf->events.unmap, &v->unmap);
	v->commit.notify = x_commit;
	wl_signal_add(&surf->events.commit, &v->commit);
}

static void x_dissociate(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, dissociate);
	wl_list_remove(&v->map.link);
	wl_list_remove(&v->unmap.link);
	wl_list_remove(&v->commit.link);
}

static void x_request_configure(struct wl_listener *l, void *data)
{
	struct view *v = wl_container_of(l, v, request_configure);
	struct wlr_xwayland_surface_configure_event *ev = data;
	if (!v->mapped) {
		wlr_xwayland_surface_configure(v->xsurface, ev->x, ev->y, ev->width, ev->height);
		return;
	}
	if (v->floating) {
		int rh = ridge_height(v);
		v->float_box.width = ev->width;
		v->float_box.height = ev->height + rh;
		view_set_box(v, v->float_box);
	} else {
		view_set_box(v, v->box); /* tiled: the layout decides */
	}
}

static void x_request_activate(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, request_activate);
	if (v->mapped)
		view_request_activate(v);
}

static void x_request_fullscreen(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, request_fullscreen);
	if (v->mapped)
		view_set_fullscreen(v, v->xsurface->fullscreen);
}

static void x_set_title(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, set_title);
	if (v->mapped)
		view_update_title(v);
}

static void x_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct view *v = wl_container_of(l, v, destroy);
	wl_list_remove(&v->associate.link);
	wl_list_remove(&v->dissociate.link);
	wl_list_remove(&v->destroy.link);
	wl_list_remove(&v->request_configure.link);
	wl_list_remove(&v->request_activate.link);
	wl_list_remove(&v->request_fullscreen.link);
	wl_list_remove(&v->set_title.link);
	wl_list_remove(&v->set_class.link);
	view_destroy_common(v);
	free(v);
}

/* ---------------------------------------------------------- unmanaged */

static void u_map(struct wl_listener *l, void *data)
{
	(void)data;
	struct unmanaged *u = wl_container_of(l, u, map);
	u->tree = wlr_scene_subsurface_tree_create(u->server->trees.unmanaged, u->xs->surface);
	u->tag.kind = NODE_UNMANAGED;
	u->tree->node.data = &u->tag;
	wlr_scene_node_set_position(&u->tree->node, u->xs->x, u->xs->y);
	if (wlr_xwayland_or_surface_wants_focus(u->xs))
		seat_focus_surface(u->server, u->xs->surface);
}

static void u_unmap(struct wl_listener *l, void *data)
{
	(void)data;
	struct unmanaged *u = wl_container_of(l, u, unmap);
	if (u->tree) {
		wlr_scene_node_destroy(&u->tree->node);
		u->tree = NULL;
	}
	if (u->server->seat->keyboard_state.focused_surface == u->xs->surface)
		layer_focus_exclusive(u->server);
}

static void u_set_geometry(struct wl_listener *l, void *data)
{
	(void)data;
	struct unmanaged *u = wl_container_of(l, u, set_geometry);
	if (u->tree)
		wlr_scene_node_set_position(&u->tree->node, u->xs->x, u->xs->y);
}

static void u_request_configure(struct wl_listener *l, void *data)
{
	struct unmanaged *u = wl_container_of(l, u, request_configure);
	struct wlr_xwayland_surface_configure_event *ev = data;
	wlr_xwayland_surface_configure(u->xs, ev->x, ev->y, ev->width, ev->height);
}

static void u_associate(struct wl_listener *l, void *data)
{
	(void)data;
	struct unmanaged *u = wl_container_of(l, u, associate);
	u->map.notify = u_map;
	wl_signal_add(&u->xs->surface->events.map, &u->map);
	u->unmap.notify = u_unmap;
	wl_signal_add(&u->xs->surface->events.unmap, &u->unmap);
}

static void u_dissociate(struct wl_listener *l, void *data)
{
	(void)data;
	struct unmanaged *u = wl_container_of(l, u, dissociate);
	wl_list_remove(&u->map.link);
	wl_list_remove(&u->unmap.link);
}

static void u_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct unmanaged *u = wl_container_of(l, u, destroy);
	wl_list_remove(&u->associate.link);
	wl_list_remove(&u->dissociate.link);
	wl_list_remove(&u->destroy.link);
	wl_list_remove(&u->request_configure.link);
	wl_list_remove(&u->set_geometry.link);
	free(u);
}

static void new_x_surface(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, xwayland_new_surface);
	struct wlr_xwayland_surface *xs = data;
	if (xs->override_redirect) {
		struct unmanaged *u = calloc(1, sizeof *u);
		u->xs = xs;
		u->server = s;
		u->associate.notify = u_associate;
		wl_signal_add(&xs->events.associate, &u->associate);
		u->dissociate.notify = u_dissociate;
		wl_signal_add(&xs->events.dissociate, &u->dissociate);
		u->destroy.notify = u_destroy;
		wl_signal_add(&xs->events.destroy, &u->destroy);
		u->request_configure.notify = u_request_configure;
		wl_signal_add(&xs->events.request_configure, &u->request_configure);
		u->set_geometry.notify = u_set_geometry;
		wl_signal_add(&xs->events.set_geometry, &u->set_geometry);
		return;
	}
	struct view *v = calloc(1, sizeof *v);
	v->xsurface = xs;
	view_init_common(v, s, VIEW_XWAYLAND, &x_impl);
	v->associate.notify = x_associate;
	wl_signal_add(&xs->events.associate, &v->associate);
	v->dissociate.notify = x_dissociate;
	wl_signal_add(&xs->events.dissociate, &v->dissociate);
	v->destroy.notify = x_destroy;
	wl_signal_add(&xs->events.destroy, &v->destroy);
	v->request_configure.notify = x_request_configure;
	wl_signal_add(&xs->events.request_configure, &v->request_configure);
	v->request_activate.notify = x_request_activate;
	wl_signal_add(&xs->events.request_activate, &v->request_activate);
	v->request_fullscreen.notify = x_request_fullscreen;
	wl_signal_add(&xs->events.request_fullscreen, &v->request_fullscreen);
	v->set_title.notify = x_set_title;
	wl_signal_add(&xs->events.set_title, &v->set_title);
	v->set_class.notify = x_set_title;
	wl_signal_add(&xs->events.set_class, &v->set_class);
}

static void xwayland_ready(struct wl_listener *l, void *data)
{
	(void)data;
	struct server *s = wl_container_of(l, s, xwayland_ready);
	wlr_xwayland_set_seat(s->xwayland, s->seat);
	LOG(INFO, "Xwayland ready on DISPLAY=%s", s->xwayland->display_name);
}

void xwayland_init(struct server *s)
{
	if (!strata_parse_bool(strata_config_get(&s->config, "session", "xwayland", NULL), true))
		return;
	s->xwayland = wlr_xwayland_create(s->display, s->compositor, true);
	if (!s->xwayland) {
		LOG(ERROR, "Xwayland is not available; X11 programs will not run");
		return;
	}
	s->xwayland_ready.notify = xwayland_ready;
	wl_signal_add(&s->xwayland->events.ready, &s->xwayland_ready);
	s->xwayland_new_surface.notify = new_x_surface;
	wl_signal_add(&s->xwayland->events.new_surface, &s->xwayland_new_surface);
	setenv("DISPLAY", s->xwayland->display_name, 1);
	LOG(INFO, "Xwayland (started on first use) on DISPLAY=%s", s->xwayland->display_name);
}

#else
void xwayland_init(struct server *s)
{
	(void)s;
}
#endif
