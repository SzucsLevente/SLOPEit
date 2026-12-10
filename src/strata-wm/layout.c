// SPDX-License-Identifier: GPL-3.0-or-later
/* The window model (DESIGN.md §4): levels are floors; each level has a
 * most-recently-used stack of windows shown as FILL (one window) or PAIR
 * (two side by side); dialogs and fixed-size windows float. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>

#include "server.h"

#define PAIR_MIN 360

void levels_init(struct server *s)
{
	for (int i = 0; i < MAX_LEVELS; i++) {
		struct level *lv = &s->levels[i];
		wl_list_init(&lv->views);
		lv->tree = wlr_scene_tree_create(s->trees.levels);
		lv->tiled = wlr_scene_tree_create(lv->tree);
		lv->floating = wlr_scene_tree_create(lv->tree);
		lv->layout = LAYOUT_FILL;
		lv->pair_ratio = 0.5;
		wlr_scene_node_set_enabled(&lv->tree->node, false);
	}
	s->level_count = 1;
}

int level_current_index(struct server *s)
{
	struct output *o = output_focused(s);
	return o ? o->level : 0;
}

struct level *level_current(struct server *s)
{
	return &s->levels[level_current_index(s)];
}

static int level_size(struct level *lv)
{
	return wl_list_length(&lv->views);
}

struct view *level_top_view(struct server *s, int level)
{
	struct view *v;
	wl_list_for_each(v, &s->levels[level].views, level_link)
		return v;
	return NULL;
}

void level_add_view(struct server *s, struct view *v, int level)
{
	struct level *lv = &s->levels[level];
	/* The smallest free number in this level, so tags stay stable. */
	int slot = 1;
	for (bool taken = true; taken; ) {
		taken = false;
		struct view *o;
		wl_list_for_each(o, &lv->views, level_link)
			if (o->slot == slot) {
				taken = true;
				slot++;
				break;
			}
	}
	v->slot = slot;
	v->level = level;
	wl_list_insert(&lv->views, &v->level_link);
	if (level >= s->level_count)
		s->level_count = level + 1;
	wlr_scene_node_reparent(&v->tree->node, v->floating ? lv->floating : lv->tiled);
	wlr_scene_node_set_enabled(&v->tree->node, true);
	v->impl->set_tiled(v, !v->floating);
}

void level_remove_view(struct server *s, struct view *v)
{
	if (v->level < 0)
		return;
	struct level *lv = &s->levels[v->level];
	for (int i = 0; i < 2; i++)
		if (lv->pair[i] == v)
			lv->pair[i] = NULL;
	wl_list_remove(&v->level_link);
	wl_list_init(&v->level_link);
	if (v->fullscreen)
		wlr_scene_node_reparent(&v->tree->node, lv->tiled);
	wlr_scene_node_set_enabled(&v->tree->node, false);
	v->level = -1;
	(void)s;
}

static int ridge_px(struct server *s, struct output *o)
{
	return o->usable.height < 700 ? s->theme.ridge_compact : s->theme.ridge;
}

static void place_floating(struct server *s, struct view *v, struct wlr_box area)
{
	if (!v->float_placed) {
		int w, h;
		v->impl->preferred_size(v, &w, &h);
		int rh = ridge_px(s, output_showing_level(s, v->level));
		h += rh;
		/* A window floated out of the tiled layout still has the full
		 * size: give it a card size instead, so it reads as floating. */
		if (w > area.width * 9 / 10 || h > area.height * 9 / 10) {
			w = area.width * 6 / 10;
			h = area.height * 7 / 10;
		}
		if (w > area.width) w = area.width;
		if (h > area.height) h = area.height;
		struct wlr_box ref = area;
		struct view *parent = v->impl->parent ? v->impl->parent(v) : NULL;
		if (parent && parent->mapped && parent->level == v->level)
			ref = parent->box; /* dialogs: centred on their parent */
		v->float_box = (struct wlr_box){ ref.x + (ref.width - w) / 2, ref.y + (ref.height - h) / 2, w, h };
		if (v->float_box.y < area.y)
			v->float_box.y = area.y;
		v->float_placed = true;
	}
	view_set_box(v, v->float_box);
}

static void fix_pair(struct level *lv)
{
	/* Keep the two halves pointing at tiled windows of this level. */
	struct view *v;
	for (int i = 0; i < 2; i++)
		if (lv->pair[i] && (lv->pair[i]->floating || lv->pair[i]->fullscreen))
			lv->pair[i] = NULL;
	wl_list_for_each(v, &lv->views, level_link) {
		if (v->floating || v->fullscreen || v == lv->pair[0] || v == lv->pair[1])
			continue;
		if (!lv->pair[0])
			lv->pair[0] = v;
		else if (!lv->pair[1])
			lv->pair[1] = v;
	}
}

void arrange_level(struct server *s, int li)
{
	if (li < 0 || li >= MAX_LEVELS)
		return;
	struct level *lv = &s->levels[li];
	struct output *o = output_showing_level(s, li);
	bool visible = o != NULL || lv->anim_offset != 0;
	wlr_scene_node_set_enabled(&lv->tree->node, visible);
	if (!o)
		return;
	wlr_scene_node_set_position(&lv->tree->node, 0, lv->anim_offset);
	struct wlr_box area = o->usable;
	if (area.width <= 0 || area.height <= 0)
		area = o->full;

	struct view *v, *full = NULL;
	wl_list_for_each(v, &lv->views, level_link)
		if (v->fullscreen && !full)
			full = v;

	if (lv->layout == LAYOUT_PAIR)
		fix_pair(lv);
	int tiled_count = 0;
	wl_list_for_each(v, &lv->views, level_link)
		if (!v->floating && !v->fullscreen)
			tiled_count++;
	bool pair = lv->layout == LAYOUT_PAIR && tiled_count >= 2 && lv->pair[0] && lv->pair[1];

	struct view *top_tiled = NULL;
	wl_list_for_each(v, &lv->views, level_link)
		if (!v->floating && !v->fullscreen) {
			top_tiled = v;
			break;
		}

	/* Hidden windows are disabled, not just covered: the software renderer
	 * then never touches their pixels. */
	wlr_scene_node_set_enabled(&lv->tiled->node, !full);
	wl_list_for_each(v, &lv->views, level_link) {
		if (v == full) {
			wlr_scene_node_reparent(&v->tree->node, s->trees.fullscreen);
			wlr_scene_node_set_enabled(&v->tree->node, true);
			view_set_box(v, o->full);
			continue;
		}
		if (v->fullscreen) {
			wlr_scene_node_set_enabled(&v->tree->node, false);
			continue;
		}
		if (v->tree->node.parent == s->trees.fullscreen)
			wlr_scene_node_reparent(&v->tree->node, v->floating ? lv->floating : lv->tiled);
		if (v->floating) {
			wlr_scene_node_set_enabled(&v->tree->node, !full);
			place_floating(s, v, area);
			continue;
		}
		if (pair && (v == lv->pair[0] || v == lv->pair[1])) {
			int lw = (int)lround(area.width * lv->pair_ratio);
			if (lw < PAIR_MIN && area.width >= 2 * PAIR_MIN) lw = PAIR_MIN;
			if (area.width - lw < PAIR_MIN && area.width >= 2 * PAIR_MIN) lw = area.width - PAIR_MIN;
			/* 1 px of ground colour between the halves is the divider. */
			struct wlr_box b = v == lv->pair[0]
				? (struct wlr_box){ area.x, area.y, lw - 1, area.height }
				: (struct wlr_box){ area.x + lw, area.y, area.width - lw, area.height };
			wlr_scene_node_set_enabled(&v->tree->node, true);
			view_set_box(v, b);
		} else if (!pair && v == top_tiled) {
			wlr_scene_node_set_enabled(&v->tree->node, true);
			view_set_box(v, area);
		} else {
			wlr_scene_node_set_enabled(&v->tree->node, false);
		}
	}
	outputs_schedule_frame(s);
}

void arrange_all(struct server *s)
{
	for (int i = 0; i < MAX_LEVELS; i++)
		arrange_level(s, i);
}

void focus_level_top(struct server *s)
{
	struct output *o = output_focused(s);
	struct view *top = o ? level_top_view(s, o->level) : NULL;
	if (top)
		view_focus(top);
	else {
		if (s->focused && s->focused->mapped)
			s->focused->impl->set_activated(s->focused, false);
		s->focused = NULL;
		if (!s->exclusive_layer && !s->lock.locked)
			seat_focus_surface(s, NULL);
	}
}

/* Drop empty levels that are not on screen and not the last one, then trim
 * trailing empty levels (DESIGN.md §4: levels below the last one are created
 * on demand, empty ones disappear when you leave them). */
void level_prune(struct server *s)
{
	for (int i = 0; i < s->level_count - 1; ) {
		if (level_size(&s->levels[i]) > 0 || output_showing_level(s, i) || s->levels[i].anim_offset) {
			i++;
			continue;
		}
		/* Remove level i: shift the ones above down. */
		struct level gone = s->levels[i];
		for (int j = i; j < MAX_LEVELS - 1; j++) {
			s->levels[j] = s->levels[j + 1];
			/* wl_list heads moved: fix the list pointers. */
			if (wl_list_empty(&s->levels[j + 1].views))
				wl_list_init(&s->levels[j].views);
			else {
				s->levels[j].views.next->prev = &s->levels[j].views;
				s->levels[j].views.prev->next = &s->levels[j].views;
			}
			struct view *v;
			wl_list_for_each(v, &s->levels[j].views, level_link)
				v->level = j;
			struct output *o;
			wl_list_for_each(o, &s->outputs, link)
				if (o->level == j + 1)
					o->level = j;
		}
		s->levels[MAX_LEVELS - 1] = gone;
		wl_list_init(&s->levels[MAX_LEVELS - 1].views);
		s->levels[MAX_LEVELS - 1].name[0] = '\0';
		s->levels[MAX_LEVELS - 1].layout = LAYOUT_FILL;
		s->levels[MAX_LEVELS - 1].pair[0] = s->levels[MAX_LEVELS - 1].pair[1] = NULL;
		s->level_count--;
	}
	int last = 0;
	for (int i = 0; i < MAX_LEVELS; i++)
		if (level_size(&s->levels[i]) > 0 || output_showing_level(s, i))
			last = i;
	s->level_count = last + 1;
	struct view *v;
	for (int i = 0; i < s->level_count; i++)
		wl_list_for_each(v, &s->levels[i].views, level_link)
			ridge_update(v, false);
}

/* ------------------------------------------------------- level switching */

struct level_anim {
	struct anim anim;
	struct server *server;
	int from, to, distance;
};

static struct level_anim lanim;

static void level_anim_step(struct anim *a, double t)
{
	struct level_anim *la = a->data;
	struct server *s = la->server;
	/* Down = content moves up (DESIGN.md §6). */
	s->levels[la->to].anim_offset = (int)lround((1.0 - t) * la->distance);
	if (la->from >= 0 && la->from != la->to)
		s->levels[la->from].anim_offset = (int)lround(-t * la->distance);
	struct output *o = output_showing_level(s, la->to);
	if (o) {
		wlr_scene_node_set_position(&s->levels[la->to].tree->node, 0, s->levels[la->to].anim_offset);
		if (la->from >= 0 && la->from != la->to) {
			struct level *f = &s->levels[la->from];
			wlr_scene_node_set_enabled(&f->tree->node, true);
			wlr_scene_node_set_position(&f->tree->node, 0, f->anim_offset);
		}
	}
}

static void level_anim_done(struct anim *a)
{
	struct level_anim *la = a->data;
	struct server *s = la->server;
	s->levels[la->to].anim_offset = 0;
	if (la->from >= 0 && la->from < MAX_LEVELS)
		s->levels[la->from].anim_offset = 0;
	arrange_all(s);
	level_prune(s);
	ipc_state_changed(s);
}

void level_go(struct server *s, int target, bool animate)
{
	if (target < 0 || target >= MAX_LEVELS)
		return;
	struct output *o = output_focused(s);
	if (!o)
		return;
	int from = o->level;
	if (target == from)
		return;
	if (target >= s->level_count)
		s->level_count = target + 1;
	if (s->switcher.active)
		switcher_finish(s, false);
	anim_cancel(s, &lanim.anim);
	for (int i = 0; i < MAX_LEVELS; i++)
		s->levels[i].anim_offset = 0;

	struct output *other = output_showing_level(s, target);
	if (other)
		other->level = from; /* swap with the output showing it */
	o->level = target;
	s->levels[target].attention = false;

	int ms = animate ? tier_duration(s, s->theme.motion.level) : 0;
	int dir = target > from ? 1 : -1;
	if (ms > 0 && !other) {
		lanim = (struct level_anim){ .server = s, .from = from, .to = target };
		/* FULL: the whole height; LITE: an 8 px nudge that still says
		 * "down" or "up" without moving every pixel (DESIGN.md §7). */
		lanim.distance = dir * (s->tier == TIER_FULL ? o->usable.height : 8);
		if (s->tier != TIER_FULL)
			lanim.from = -1;
		s->levels[target].anim_offset = lanim.distance;
		arrange_all(s);
		anim_start(s, &lanim.anim, ms, EASE_STANDARD, level_anim_step, level_anim_done, &lanim);
	} else {
		arrange_all(s);
		level_prune(s);
	}
	focus_level_top(s);
	ipc_state_changed(s);
}

void level_send_view(struct server *s, struct view *v, int target, bool follow)
{
	if (!v || target < 0 || target >= MAX_LEVELS || target == v->level)
		return;
	if (target >= s->level_count)
		s->level_count = target + 1;
	int from = v->level;
	level_remove_view(s, v);
	level_add_view(s, v, target);
	v->float_placed = false;
	if (s->focused == v)
		s->focused = NULL;
	arrange_level(s, from);
	arrange_level(s, target);
	if (follow) {
		level_go(s, target, true);
		view_focus(v);
	} else {
		focus_level_top(s);
		level_prune(s);
	}
	ridge_update(v, true);
	ipc_state_changed(s);
}

/* ----------------------------------------------------------------- layouts */

void layout_fill(struct server *s)
{
	struct level *lv = level_current(s);
	lv->layout = LAYOUT_FILL;
	if (s->focused && s->focused->floating)
		view_toggle_float(s->focused);
	arrange_level(s, level_current_index(s));
	ipc_state_changed(s);
}

/* side 0: focused window left, previous window right; side 1: the reverse. */
void layout_pair(struct server *s, int side)
{
	int li = level_current_index(s);
	struct level *lv = &s->levels[li];
	struct view *f = s->focused;
	if (!f || f->level != li)
		return;
	if (f->floating)
		view_toggle_float(f);
	struct view *other = NULL, *v;
	wl_list_for_each(v, &lv->views, level_link)
		if (v != f && !v->floating && !v->fullscreen) {
			other = v;
			break;
		}
	lv->layout = LAYOUT_PAIR;
	lv->pair[side] = f;
	lv->pair[!side] = other;
	arrange_level(s, li);
	ipc_state_changed(s);
}

void layout_swap(struct server *s)
{
	struct level *lv = level_current(s);
	if (lv->layout != LAYOUT_PAIR)
		return;
	struct view *t = lv->pair[0];
	lv->pair[0] = lv->pair[1];
	lv->pair[1] = t;
	arrange_level(s, level_current_index(s));
}

void layout_resize_pair(struct server *s, double delta)
{
	struct level *lv = level_current(s);
	if (lv->layout != LAYOUT_PAIR)
		return;
	lv->pair_ratio = fmin(0.85, fmax(0.15, lv->pair_ratio + delta));
	arrange_level(s, level_current_index(s));
}

void view_toggle_float(struct view *v)
{
	struct server *s = v->server;
	struct level *lv = &s->levels[v->level];
	v->floating = !v->floating;
	if (!v->floating)
		wlr_scene_node_set_enabled(&v->shelf->node, false);
	wlr_scene_node_reparent(&v->tree->node, v->floating ? lv->floating : lv->tiled);
	v->impl->set_tiled(v, !v->floating);
	ridge_update(v, true);
	arrange_level(s, v->level);
	ipc_state_changed(s);
}

void view_set_fullscreen(struct view *v, bool on)
{
	if (v->fullscreen == on)
		return;
	v->fullscreen = on;
	v->impl->set_fullscreen(v, on);
	if (v->foreign)
		wlr_foreign_toplevel_handle_v1_set_fullscreen(v->foreign, on);
	if (!on) {
		struct level *lv = &v->server->levels[v->level];
		wlr_scene_node_reparent(&v->tree->node, v->floating ? lv->floating : lv->tiled);
	}
	ridge_update(v, true);
	arrange_level(v->server, v->level);
	ipc_state_changed(v->server);
}

void view_toggle_fullscreen(struct view *v)
{
	view_set_fullscreen(v, !v->fullscreen);
}
