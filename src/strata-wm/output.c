// SPDX-License-Identifier: GPL-3.0-or-later
/* Outputs: modes and scale, per-output layer trees, the frame loop (which
 * drives animations and feeds the frame-time guard), output management. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>

#include "server.h"

struct output *output_at(struct server *s, double lx, double ly)
{
	struct wlr_output *w = wlr_output_layout_output_at(s->layout, lx, ly);
	struct output *o;
	wl_list_for_each(o, &s->outputs, link)
		if (o->wlr == w)
			return o;
	return NULL;
}

/* The output the user is working on: the one under the cursor. */
struct output *output_focused(struct server *s)
{
	struct output *o = output_at(s, s->cursor->x, s->cursor->y);
	if (o)
		return o;
	if (wl_list_empty(&s->outputs))
		return NULL;
	return wl_container_of(s->outputs.next, o, link);
}

struct output *output_showing_level(struct server *s, int level)
{
	struct output *o;
	wl_list_for_each(o, &s->outputs, link)
		if (o->level == level)
			return o;
	return NULL;
}

void outputs_schedule_frame(struct server *s)
{
	struct output *o;
	wl_list_for_each(o, &s->outputs, link)
		wlr_output_schedule_frame(o->wlr);
}

/* DESIGN.md §8: scale from physical DPI. With the software renderer only
 * integer scales are chosen automatically (non-integer scaling of clients
 * that are not scale-aware costs a CPU resample of every frame). */
int output_auto_scale_x100(struct server *s, struct wlr_output *w)
{
	if (w->phys_width <= 0 || w->width <= 0)
		return 100;
	double dpi = w->width / (w->phys_width / 25.4);
	int scale = dpi < 130 ? 100 : dpi < 170 ? 125 : dpi < 200 ? 150 : 200;
	if (s->software && scale % 100)
		scale = scale >= 150 ? 200 : 100;
	/* Never scale below a usable logical size (1024x600 netbooks). */
	while (scale > 100 && (w->width * 100 / scale < 1024 || w->height * 100 / scale < 600))
		scale -= scale > 150 ? 50 : 25;
	return scale;
}

/* Frame pacing. A display without vblank events (simpledrm and efifb on
 * machines whose GPU has no working driver, virtual GPUs) completes a page
 * flip at once, so an animation would render as fast as the CPU allows:
 * 1800 frames per second measured in QEMU, every core busy. The next
 * animation frame is therefore never asked for sooner than one refresh
 * period after the last one; with real vblank the flip itself already
 * waits that long and the timer never fires. */
static int pace_timer_fired(void *data)
{
	struct output *o = data;
	wlr_output_schedule_frame(o->wlr);
	return 0;
}

static uint64_t output_period_us(struct output *o)
{
	return o->wlr->refresh > 0 ? 1000000000ull / (uint64_t)o->wlr->refresh : 16667;
}

static void schedule_paced(struct output *o, uint64_t now)
{
	uint64_t due = o->last_commit_us + output_period_us(o);
	if (due <= now + 1000) {
		wlr_output_schedule_frame(o->wlr);
		return;
	}
	if (!o->pace_timer)
		o->pace_timer = wl_event_loop_add_timer(o->server->loop, pace_timer_fired, o);
	wl_event_source_timer_update(o->pace_timer, (int)((due - now + 999) / 1000));
}

static void output_frame(struct wl_listener *l, void *data)
{
	(void)data;
	struct output *o = wl_container_of(l, o, frame);
	struct server *s = o->server;
	/* A page flip on a display with no vblank ends at once and sends the
	 * next frame event itself; during an animation that event would draw
	 * again straight away. Too early: wait for the rest of the period. */
	if (!wl_list_empty(&s->anims) && o->last_commit_us) {
		uint64_t now = now_us();
		if (now + 1000 < o->last_commit_us + output_period_us(o)) {
			schedule_paced(o, now);
			return;
		}
	}
	uint64_t t = now_ms();
	bool animating = anims_tick(s, t);
	if (animating && o->last_frame_ms)
		tier_frame_report(s, t - o->last_frame_ms);
	o->last_frame_ms = animating ? t : 0;

	uint64_t t0 = now_us();
	wlr_scene_output_commit(o->scene_output, NULL);
	uint64_t t1 = now_us();
	stats_frame(t1 - t0, animating);
	o->last_commit_us = t0;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(o->scene_output, &now);
	if (animating)
		schedule_paced(o, t1);
}

static void output_request_state(struct wl_listener *l, void *data)
{
	struct output *o = wl_container_of(l, o, request_state);
	const struct wlr_output_event_request_state *ev = data;
	wlr_output_commit_state(o->wlr, ev->state);
}

static void output_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct output *o = wl_container_of(l, o, destroy);
	struct server *s = o->server;
	if (o->pace_timer)
		wl_event_source_remove(o->pace_timer);
	wl_list_remove(&o->frame.link);
	wl_list_remove(&o->request_state.link);
	wl_list_remove(&o->destroy.link);
	wl_list_remove(&o->link);
	wlr_scene_node_destroy(&o->ground->node);
	for (int i = 0; i < 4; i++)
		wlr_scene_node_destroy(&o->layers[i]->node);
	wlr_scene_node_destroy(&o->dim->node);
	wlr_scene_node_destroy(&o->lock_cover->node);
	free(o);
	arrange_all(s);
	outputs_update_manager(s);
	ipc_state_changed(s);
}

static float *rgba(uint32_t argb, float out[4], double alpha)
{
	double a = strata_a(argb) * alpha;
	out[0] = (float)(strata_r(argb) * a);
	out[1] = (float)(strata_g(argb) * a);
	out[2] = (float)(strata_b(argb) * a);
	out[3] = (float)a;
	return out;
}

/* [output:NAME] in strata.conf (Settings › Display writes it):
 *   enabled = true | false      mode = 1366x768 or 1366x768@60
 *   scale = auto | 1 | 1.25 ... transform = normal | 90 | 180 | 270
 *   position = X,Y (layout coordinates; absent = to the right of the others)
 * Fills ST and reports whether the output should be on and where. */
static void output_state_from_config(struct server *s, struct wlr_output *w, struct wlr_output_state *st,
				     bool *enabled, bool *placed, int *x, int *y)
{
	char sec[96];
	snprintf(sec, sizeof sec, "output:%s", w->name);
	*enabled = strata_parse_bool(strata_config_get(&s->config, sec, "enabled", NULL), true);
	wlr_output_state_set_enabled(st, *enabled);
	*placed = false;
	if (!*enabled)
		return;

	struct wlr_output_mode *mode = wlr_output_preferred_mode(w);
	const char *ms = strata_config_get(&s->config, sec, "mode", NULL);
	int mw = 0, mh = 0;
	double hz = 0;
	if (ms && sscanf(ms, "%dx%d@%lf", &mw, &mh, &hz) >= 2) {
		struct wlr_output_mode *m, *best = NULL;
		wl_list_for_each(m, &w->modes, link) {
			if (m->width != mw || m->height != mh)
				continue;
			/* the refresh rate closest to the one asked for (or the highest) */
			if (!best || (hz > 0 ? labs(m->refresh - (long)(hz * 1000)) < labs(best->refresh - (long)(hz * 1000))
					     : m->refresh > best->refresh))
				best = m;
		}
		if (best)
			mode = best;
		else if (wl_list_empty(&w->modes)) /* virtual and headless outputs */
			wlr_output_state_set_custom_mode(st, mw, mh, (int32_t)(hz * 1000));
		else
			LOG(ERROR, "%s: no mode %s, using the preferred one", w->name, ms);
	}
	if (mode)
		wlr_output_state_set_mode(st, mode);

	const char *cfg = strata_config_get(&s->config, sec, "scale", NULL);
	if (!cfg)
		cfg = strata_config_get(&s->config, "display", "scale", "auto");
	double scale = strcmp(cfg, "auto") == 0 ? output_auto_scale_x100(s, w) / 100.0
						: strata_parse_double(cfg, 1.0, 0.5, 4.0);
	wlr_output_state_set_scale(st, (float)scale);

	const char *tr = strata_config_get(&s->config, sec, "transform", "normal");
	enum wl_output_transform t = !strcmp(tr, "90") ? WL_OUTPUT_TRANSFORM_90
				   : !strcmp(tr, "180") ? WL_OUTPUT_TRANSFORM_180
				   : !strcmp(tr, "270") ? WL_OUTPUT_TRANSFORM_270 : WL_OUTPUT_TRANSFORM_NORMAL;
	wlr_output_state_set_transform(st, t);

	const char *pos = strata_config_get(&s->config, sec, "position", NULL);
	*placed = pos && sscanf(pos, "%d,%d", x, y) == 2;
}

/* Put W into the layout (at X,Y or automatically). An output that was out
 * of the layout (new, or switched off and on again) gets a new layout entry
 * and must be linked to its scene output again, or it would stay blank. */
static void output_place(struct server *s, struct wlr_output *w, bool placed, int x, int y)
{
	bool had = wlr_output_layout_get(s->layout, w) != NULL;
	struct wlr_output_layout_output *lo = NULL;
	if (placed)
		lo = wlr_output_layout_add(s->layout, w, x, y);
	else if (!had)
		lo = wlr_output_layout_add_auto(s->layout, w);
	struct output *o = w->data;
	if (!had && lo && o && o->scene_output)
		wlr_scene_output_layout_add_output(s->scene_layout, lo, o->scene_output);
}

static int enabled_outputs(struct server *s, struct wlr_output *except)
{
	int n = 0;
	struct output *o;
	wl_list_for_each(o, &s->outputs, link)
		if (o->wlr != except && o->wlr->enabled)
			n++;
	return n;
}

/* Re-apply [output:*] after a reload (Settings › Display). */
void outputs_apply_config(struct server *s)
{
	struct output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_output *w = o->wlr;
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		bool enabled, placed;
		int x = 0, y = 0;
		output_state_from_config(s, w, &st, &enabled, &placed, &x, &y);
		if (!enabled && enabled_outputs(s, w) == 0) {
			/* Never switch off the last screen. */
			LOG(ERROR, "%s: not disabled, it is the only enabled output", w->name);
			wlr_output_state_finish(&st);
			continue;
		}
		if (!wlr_output_commit_state(w, &st))
			LOG(ERROR, "%s: the configured mode was refused", w->name);
		else if (enabled)
			output_place(s, w, placed, x, y);
		else
			wlr_output_layout_remove(s->layout, w);
		wlr_output_state_finish(&st);
	}
	outputs_update_manager(s);
}

static void new_output(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_output);
	struct wlr_output *w = data;
	wlr_output_init_render(w, s->allocator, s->renderer);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	bool enabled, placed;
	int px = 0, py = 0;
	output_state_from_config(s, w, &state, &enabled, &placed, &px, &py);
	if (!enabled && enabled_outputs(s, NULL) == 0) {
		enabled = true; /* the only screen: ignore "enabled = false" */
		wlr_output_state_set_enabled(&state, true);
		struct wlr_output_mode *pm = wlr_output_preferred_mode(w);
		if (pm)
			wlr_output_state_set_mode(&state, pm);
	}
	struct wlr_output_mode *mode = state.mode;
	if (!wlr_output_commit_state(w, &state) && enabled && !wl_list_empty(&w->modes)) {
		/* Some old panels advertise a preferred mode they cannot drive. */
		struct wlr_output_mode *m;
		wl_list_for_each(m, &w->modes, link) {
			if (m == mode)
				continue;
			wlr_output_state_set_mode(&state, m);
			if (wlr_output_commit_state(w, &state))
				break;
		}
	}
	wlr_output_state_finish(&state);

	struct output *o = calloc(1, sizeof *o);
	o->server = s;
	o->wlr = w;
	w->data = o;
	o->frame.notify = output_frame;
	wl_signal_add(&w->events.frame, &o->frame);
	o->request_state.notify = output_request_state;
	wl_signal_add(&w->events.request_state, &o->request_state);
	o->destroy.notify = output_destroy;
	wl_signal_add(&w->events.destroy, &o->destroy);

	struct wlr_scene_tree *parents[4] = { s->trees.background, s->trees.bottom, s->trees.top,
					      s->trees.overlay };
	for (int i = 0; i < 4; i++)
		o->layers[i] = wlr_scene_tree_create(parents[i]);
	float c[4];
	/* The ground colour of the screen ("void") lives at the very bottom. */
	o->ground = wlr_scene_rect_create(o->layers[0], 1, 1, rgba(s->theme.color[STRATA_COLOR_VOID], c, 1.0));
	wlr_scene_node_lower_to_bottom(&o->ground->node);
	o->dim = wlr_scene_rect_create(s->trees.dim, 1, 1, rgba(s->theme.color[STRATA_COLOR_VOID], c,
		s->theme.motion.dim_alpha));
	wlr_scene_node_set_enabled(&o->dim->node, false);
	o->lock_cover = wlr_scene_rect_create(s->trees.lock, 1, 1, rgba(s->theme.color[STRATA_COLOR_VOID], c, 1.0));
	wlr_scene_node_set_enabled(&o->lock_cover->node, s->lock.locked);

	/* Show the first level nobody shows yet (creating one if needed). */
	o->level = -1;
	for (int i = 0; i < MAX_LEVELS && o->level < 0; i++)
		if (!output_showing_level(s, i)) {
			o->level = i;
			if (i >= s->level_count)
				s->level_count = i + 1;
		}
	if (o->level < 0)
		o->level = 0;

	wl_list_insert(s->outputs.prev, &o->link);
	o->scene_output = wlr_scene_output_create(s->scene, w);
	if (enabled)
		output_place(s, w, placed, px, py);
	LOG(INFO, "output %s: %dx%d, scale %.2f, showing level %d", w->name, w->width, w->height,
	    w->scale, o->level + 1);
}

/* Re-colour everything the compositor draws after a theme or accent change. */
void theme_apply(struct server *s)
{
	float c[4];
	struct output *o;
	wl_list_for_each(o, &s->outputs, link) {
		wlr_scene_rect_set_color(o->ground, rgba(s->theme.color[STRATA_COLOR_VOID], c, 1.0));
		wlr_scene_rect_set_color(o->dim, rgba(s->theme.color[STRATA_COLOR_VOID], c, s->theme.motion.dim_alpha));
		wlr_scene_rect_set_color(o->lock_cover, rgba(s->theme.color[STRATA_COLOR_VOID], c, 1.0));
	}
	for (int i = 0; i < s->level_count; i++) {
		struct view *v;
		wl_list_for_each(v, &s->levels[i].views, level_link) {
			wlr_scene_rect_set_color(v->shelf, rgba(s->theme.color[STRATA_COLOR_VOID], c, 1.0));
			ridge_update(v, true);
		}
	}
	outputs_schedule_frame(s);
}

/* Recompute boxes after any layout change, then re-arrange everything. */
static void layout_change(struct wl_listener *l, void *data)
{
	(void)data;
	struct server *s = wl_container_of(l, s, output_layout_change);
	struct output *o;
	wl_list_for_each(o, &s->outputs, link) {
		wlr_output_layout_get_box(s->layout, o->wlr, &o->full);
		wlr_scene_rect_set_size(o->ground, o->full.width, o->full.height);
		wlr_scene_node_set_position(&o->ground->node, o->full.x, o->full.y);
		wlr_scene_rect_set_size(o->dim, o->full.width, o->full.height);
		wlr_scene_node_set_position(&o->dim->node, o->full.x, o->full.y);
		wlr_scene_rect_set_size(o->lock_cover, o->full.width, o->full.height);
		wlr_scene_node_set_position(&o->lock_cover->node, o->full.x, o->full.y);
		output_arrange_layers(o);
	}
	arrange_all(s);
	outputs_update_manager(s);
	if (s->tier_reason[0] == '\0')
		tier_init(s);
}

/* ------------------------------------------------- wlr-output-management */

void outputs_update_manager(struct server *s)
{
	struct wlr_output_configuration_v1 *cfg = wlr_output_configuration_v1_create();
	struct output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_output_configuration_head_v1 *head =
			wlr_output_configuration_head_v1_create(cfg, o->wlr);
		head->state.x = o->full.x;
		head->state.y = o->full.y;
	}
	wlr_output_manager_v1_set_configuration(s->output_manager, cfg);
}

static void apply_output_config(struct server *s, struct wlr_output_configuration_v1 *cfg, bool test)
{
	bool ok = true;
	struct wlr_output_configuration_head_v1 *head;
	wl_list_for_each(head, &cfg->heads, link) {
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_head_v1_state_apply(&head->state, &st);
		if (test) {
			ok = ok && wlr_output_test_state(head->state.output, &st);
		} else {
			ok = ok && wlr_output_commit_state(head->state.output, &st);
			if (head->state.enabled)
				output_place(s, head->state.output, true, head->state.x, head->state.y);
			else
				wlr_output_layout_remove(s->layout, head->state.output);
		}
		wlr_output_state_finish(&st);
	}
	if (ok)
		wlr_output_configuration_v1_send_succeeded(cfg);
	else
		wlr_output_configuration_v1_send_failed(cfg);
	wlr_output_configuration_v1_destroy(cfg);
	if (!test)
		outputs_update_manager(s);
}

static void manager_apply(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, output_manager_apply);
	apply_output_config(s, data, false);
}

static void manager_test(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, output_manager_test);
	apply_output_config(s, data, true);
}

/* Night light and colour tools (wlr-gamma-control). */
static void gamma_set(struct wl_listener *l, void *data)
{
	(void)l;
	const struct wlr_gamma_control_manager_v1_set_gamma_event *ev = data;
	struct wlr_output_state st;
	wlr_output_state_init(&st);
	if (wlr_gamma_control_v1_apply(ev->control, &st))
		wlr_output_commit_state(ev->output, &st);
	wlr_output_state_finish(&st);
}

void output_init(struct server *s)
{
	s->layout = wlr_output_layout_create(s->display);
	s->scene_layout = wlr_scene_attach_output_layout(s->scene, s->layout);
	wlr_xdg_output_manager_v1_create(s->display, s->layout);
	s->output_layout_change.notify = layout_change;
	wl_signal_add(&s->layout->events.change, &s->output_layout_change);
	s->new_output.notify = new_output;
	wl_signal_add(&s->backend->events.new_output, &s->new_output);

	s->output_manager = wlr_output_manager_v1_create(s->display);
	s->output_manager_apply.notify = manager_apply;
	wl_signal_add(&s->output_manager->events.apply, &s->output_manager_apply);
	s->output_manager_test.notify = manager_test;
	wl_signal_add(&s->output_manager->events.test, &s->output_manager_test);

	struct wlr_gamma_control_manager_v1 *gamma = wlr_gamma_control_manager_v1_create(s->display);
	s->gamma_set.notify = gamma_set;
	wl_signal_add(&gamma->events.set_gamma, &s->gamma_set);
}
