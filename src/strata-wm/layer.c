// SPDX-License-Identifier: GPL-3.0-or-later
/* Layer-shell surfaces: the shell's Spine, strata, lens and toasts, and any
 * third-party panel or wallpaper. Exclusive zones shrink the usable area that
 * levels are arranged in. Surfaces whose namespace starts with "strata-" get
 * STRATA's motion: panels slide out of the Spine, the lens dims the screen. */
#include <stdlib.h>
#include <string.h>

#include "server.h"

struct layer {
	struct wl_list link;          /* layers */
	struct server *server;
	struct wlr_layer_surface_v1 *ls;
	struct wlr_scene_layer_surface_v1 *scene;
	struct node_tag tag;
	bool mapped;
	struct anim slide;
	int slide_dx;                 /* current horizontal slide offset */
	struct wl_listener map, unmap, commit, destroy;
};

static struct wl_list layers = { &layers, &layers };

static struct output *layer_output(struct layer *l)
{
	return l->ls->output ? l->ls->output->data : NULL;
}

static bool is_lens(const struct layer *l)
{
	return l->ls->namespace && strcmp(l->ls->namespace, "strata-lens") == 0;
}

/* Panels that slide out of the left-edge Spine (DESIGN.md §6). */
static bool slides_from_spine(const struct layer *l)
{
	static const char *const ns[] = { "strata-context", "strata-system", "strata-toast" };
	if (!l->ls->namespace)
		return false;
	for (size_t i = 0; i < sizeof ns / sizeof ns[0]; i++)
		if (strcmp(l->ls->namespace, ns[i]) == 0)
			return true;
	return false;
}

static void arrange_pass(struct output *o, struct wlr_box *usable, bool exclusive)
{
	struct layer *l;
	wl_list_for_each(l, &layers, link) {
		if (layer_output(l) != o || !l->ls->initialized)
			continue;
		if ((l->ls->current.exclusive_zone > 0) != exclusive)
			continue;
		wlr_scene_layer_surface_v1_configure(l->scene, &o->full, usable);
		if (l->slide_dx)
			wlr_scene_node_set_position(&l->scene->tree->node,
				l->scene->tree->node.x + l->slide_dx, l->scene->tree->node.y);
	}
}

void output_arrange_layers(struct output *o)
{
	struct wlr_box usable = o->full;
	/* Surfaces with an exclusive zone first, so the others see the reduced area. */
	arrange_pass(o, &usable, true);
	arrange_pass(o, &usable, false);
	bool changed = memcmp(&usable, &o->usable, sizeof usable) != 0;
	o->usable = usable;

	bool lens = false;
	struct layer *l;
	wl_list_for_each(l, &layers, link)
		if (l->mapped && is_lens(l) && layer_output(l) == o)
			lens = true;
	wlr_scene_node_set_enabled(&o->dim->node, lens && o->server->tier != TIER_STILL);
	o->server->lens_open = lens;
	if (changed)
		arrange_level(o->server, o->level);
}

/* Give the keyboard to the top-most mapped surface that wants it exclusively. */
void layer_focus_exclusive(struct server *s)
{
	struct wlr_layer_surface_v1 *best = NULL;
	struct layer *l;
	wl_list_for_each(l, &layers, link) {
		if (!l->mapped)
			continue;
		/* The list is newest first: on the highest layer, the newest
		 * (topmost) surface wins: a password card over the first-run
		 * card gets the keys. */
		if (l->ls->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
		    l->ls->current.layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP &&
		    (!best || l->ls->current.layer > best->current.layer))
			best = l->ls;
	}
	s->exclusive_layer = best;
	if (s->lock.locked)
		return;
	if (best)
		seat_focus_surface(s, best->surface);
	else if (s->focused)
		seat_focus_surface(s, s->focused->impl->surface(s->focused));
	else
		seat_focus_surface(s, NULL);
}

static void slide_step(struct anim *a, double t)
{
	struct layer *l = a->data;
	int w = l->ls->current.actual_width ? (int)l->ls->current.actual_width : 300;
	int dx = (int)((1.0 - t) * -w);
	wlr_scene_node_set_position(&l->scene->tree->node,
		l->scene->tree->node.x - l->slide_dx + dx, l->scene->tree->node.y);
	l->slide_dx = dx;
}

static void slide_done(struct anim *a)
{
	slide_step(a, 1.0);
}

static void layer_map(struct wl_listener *li, void *data)
{
	(void)data;
	struct layer *l = wl_container_of(li, l, map);
	struct server *s = l->server;
	l->mapped = true;
	struct output *o = layer_output(l);
	if (o)
		output_arrange_layers(o);
	if (slides_from_spine(l)) {
		int ms = tier_duration(s, strcmp(l->ls->namespace, "strata-toast") == 0
					     ? s->theme.motion.toast_in : s->theme.motion.panel_in);
		if (ms > 0) {
			l->slide.data = l; /* slide_step reads it before anim_start sets it */
			slide_step(&l->slide, 0.0);
			anim_start(s, &l->slide, ms, EASE_DECEL, slide_step, slide_done, l);
		}
	}
	layer_focus_exclusive(s);
	if (l->ls->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND &&
	    !s->exclusive_layer)
		seat_focus_surface(s, l->ls->surface);
}

static void layer_unmap(struct wl_listener *li, void *data)
{
	(void)data;
	struct layer *l = wl_container_of(li, l, unmap);
	l->mapped = false;
	anim_cancel(l->server, &l->slide);
	l->slide_dx = 0;
	struct output *o = layer_output(l);
	if (o)
		output_arrange_layers(o);
	if (l->server->seat->keyboard_state.focused_surface == l->ls->surface ||
	    l->server->exclusive_layer == l->ls)
		layer_focus_exclusive(l->server);
}

static void layer_commit(struct wl_listener *li, void *data)
{
	(void)data;
	struct layer *l = wl_container_of(li, l, commit);
	struct output *o = layer_output(l);
	if (!o)
		return;
	/* Move between layers if the client changed its layer. */
	struct wlr_scene_tree *parent = o->layers[l->ls->current.layer];
	if (l->scene->tree->node.parent != parent)
		wlr_scene_node_reparent(&l->scene->tree->node, parent);
	if (l->ls->initial_commit || l->ls->current.committed)
		output_arrange_layers(o);
}

static void layer_destroy(struct wl_listener *li, void *data)
{
	(void)data;
	struct layer *l = wl_container_of(li, l, destroy);
	anim_cancel(l->server, &l->slide);
	wl_list_remove(&l->link);
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->commit.link);
	wl_list_remove(&l->destroy.link);
	free(l);
}

static void new_layer_surface(struct wl_listener *li, void *data)
{
	struct server *s = wl_container_of(li, s, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;
	if (!ls->output) {
		struct output *o = output_focused(s);
		if (!o) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		ls->output = o->wlr;
	}
	struct output *o = ls->output->data;
	struct layer *l = calloc(1, sizeof *l);
	l->server = s;
	l->ls = ls;
	l->scene = wlr_scene_layer_surface_v1_create(o->layers[ls->pending.layer], ls);
	l->tag.kind = NODE_LAYER;
	l->scene->tree->node.data = &l->tag;
	ls->data = l->scene->tree; /* parent tree for xdg popups of this surface */
	l->map.notify = layer_map;
	wl_signal_add(&ls->surface->events.map, &l->map);
	l->unmap.notify = layer_unmap;
	wl_signal_add(&ls->surface->events.unmap, &l->unmap);
	l->commit.notify = layer_commit;
	wl_signal_add(&ls->surface->events.commit, &l->commit);
	l->destroy.notify = layer_destroy;
	wl_signal_add(&ls->events.destroy, &l->destroy);
	wl_list_insert(&layers, &l->link);
}

void layer_init(struct server *s)
{
	s->layer_shell = wlr_layer_shell_v1_create(s->display, 4);
	s->new_layer_surface.notify = new_layer_surface;
	wl_signal_add(&s->layer_shell->events.new_surface, &s->new_layer_surface);
}
