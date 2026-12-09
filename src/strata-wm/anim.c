// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Motion and visual tiers (DESIGN.md §6-7).
 *
 * Animations only translate or clip existing buffers; they never scale or
 * fade window contents, which would make the software renderer resample
 * every pixel each frame.
 *
 * Tier FULL / LITE / STILL is chosen from a start-up probe and can drop at
 * run time: if two animations in a row miss more than 25 % of their frames,
 * the session steps down one tier and says so once.
 */
#include <math.h>
#include <pixman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "server.h"

#define FRAME_BUDGET_MS 17   /* 60 Hz */
#define LATE_FACTOR 1.5      /* a frame counts as missed above 1.5x budget */

static double ease(enum ease e, double t)
{
	/* Cubic béziers from DESIGN.md §6, solved numerically for x -> y. */
	double x1, y1, x2, y2;
	switch (e) {
	case EASE_DECEL: x1 = 0.2; y1 = 0.8; x2 = 0.2; y2 = 1.0; break;
	case EASE_ACCEL: x1 = 0.4; y1 = 0.0; x2 = 1.0; y2 = 1.0; break;
	default:         x1 = 0.3; y1 = 0.0; x2 = 0.2; y2 = 1.0; break;
	}
	double u = t;
	for (int i = 0; i < 8; i++) {
		double bx = 3 * (1 - u) * (1 - u) * u * x1 + 3 * (1 - u) * u * u * x2 + u * u * u - t;
		double dx = 3 * (1 - u) * (1 - u) * x1 + 6 * (1 - u) * u * (x2 - x1) + 3 * u * u * (1 - x2);
		if (fabs(dx) < 1e-6)
			break;
		u -= bx / dx;
		u = fmin(1, fmax(0, u));
	}
	return 3 * (1 - u) * (1 - u) * u * y1 + 3 * (1 - u) * u * u * y2 + u * u * u;
}

void anim_start(struct server *s, struct anim *a, int duration_ms, enum ease e,
		void (*step)(struct anim *, double), void (*done)(struct anim *), void *data)
{
	anim_cancel(s, a);
	a->start_ms = now_ms();
	a->duration_ms = duration_ms > 0 ? duration_ms : 1;
	a->ease = e;
	a->step = step;
	a->done = done;
	a->data = data;
	a->running = true;
	wl_list_insert(&s->anims, &a->link);
	step(a, 0.0);
	outputs_schedule_frame(s);
}

void anim_cancel(struct server *s, struct anim *a)
{
	(void)s;
	if (!a->running)
		return;
	a->running = false;
	wl_list_remove(&a->link);
}

bool anims_tick(struct server *s, uint64_t now)
{
	struct anim *a, *tmp;
	bool any = false, finished = false;
	wl_list_for_each_safe(a, tmp, &s->anims, link) {
		double t = (double)(now - a->start_ms) / a->duration_ms;
		if (t >= 1.0) {
			a->running = false;
			wl_list_remove(&a->link);
			a->step(a, 1.0);
			if (a->done)
				a->done(a);
			finished = true;
			continue;
		}
		a->step(a, ease(a->ease, t));
		any = true;
	}
	if (finished && !any)
		tier_anim_finished(s);
	return any;
}

int tier_duration(struct server *s, int ms)
{
	if (s->config.reduce_motion)
		return 0;
	switch (s->tier) {
	case TIER_FULL: return ms;
	case TIER_LITE: { int d = (int)(ms * 0.6); return d > 90 ? 90 : d; }
	default: return 0;
	}
}

/* --------------------------------------------------------------- probe */

static unsigned long mem_total_mb(void)
{
	FILE *f = fopen("/proc/meminfo", "re");
	unsigned long kb = 0;
	if (f) {
		char line[128];
		while (fgets(line, sizeof line, f))
			if (sscanf(line, "MemTotal: %lu kB", &kb) == 1)
				break;
		fclose(f);
	}
	return kb / 1024;
}

/* Time one full-output ARGB OVER composite with pixman: exactly the
 * worst-case per-frame cost of STRATA's animations on the software path. */
void probe_run(struct probe_result *r, int width, int height, bool software)
{
	memset(r, 0, sizeof *r);
	r->mem_mb = mem_total_mb();
	r->software = software;
	pixman_image_t *src = pixman_image_create_bits(PIXMAN_a8r8g8b8, width, height, NULL, 0);
	pixman_image_t *dst = pixman_image_create_bits(PIXMAN_x8r8g8b8, width, height, NULL, 0);
	if (!src || !dst) {
		r->frame_ms = 99;
	} else {
		pixman_color_t c = { 0x2000, 0x8000, 0x7000, 0xc000 };
		pixman_box32_t box = { 0, 0, width, height };
		pixman_image_fill_boxes(PIXMAN_OP_SRC, src, &c, 1, &box);
		uint64_t start = now_ms(), end;
		int n = 0;
		do {
			pixman_image_composite32(PIXMAN_OP_OVER, src, NULL, dst, 0, 0, 0, 0, 0, 0, width, height);
			n++;
			end = now_ms();
		} while (end - start < 100 && n < 200);
		r->frame_ms = (double)(end - start) / n;
	}
	if (src) pixman_image_unref(src);
	if (dst) pixman_image_unref(dst);

	/* DESIGN.md §7 detection rules. */
	if (r->mem_mb < 1229 || r->frame_ms > 12.0)
		r->tier = TIER_STILL;
	else if (software && (r->mem_mb < 2560 || r->frame_ms > 6.0))
		r->tier = TIER_LITE;
	else if (r->frame_ms > 6.0)
		r->tier = TIER_LITE;
	else
		r->tier = TIER_FULL;
	snprintf(r->reason, sizeof r->reason, "%s, %lu MB RAM, %.1f ms/frame at %dx%d",
		 software ? "software rendering (pixman)" : "GPU rendering (GLES2)",
		 r->mem_mb, r->frame_ms, width, height);
}

const char *tier_name(enum tier t)
{
	return t == TIER_FULL ? "full" : t == TIER_LITE ? "lite" : "still";
}

static void write_tier_env(struct server *s)
{
	/* For programs started later (GTK/Qt settings in Phase 6, the shell). */
	setenv("STRATA_VISUAL_TIER", tier_name(s->tier), 1);
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (!rt)
		return;
	char dir[512], path[600];
	snprintf(dir, sizeof dir, "%s/strata", rt);
	mkdir(dir, 0700);
	snprintf(path, sizeof path, "%s/visual.env", dir);
	FILE *f = fopen(path, "we");
	if (!f)
		return;
	fprintf(f, "STRATA_VISUAL_TIER=%s\nSTRATA_RENDERER=%s\nSTRATA_PROBE_FRAME_MS=%.2f\n",
		tier_name(s->tier), s->renderer_name, s->probe.frame_ms);
	fclose(f);
}

void tier_set(struct server *s, enum tier t, const char *reason)
{
	if (t != s->tier)
		stats_tier_change();
	s->tier = t;
	snprintf(s->tier_reason, sizeof s->tier_reason, "%s", reason);
	s->missed_streak = 0;
	s->anim_stats.frames = s->anim_stats.missed = 0;
	LOG(INFO, "visual tier: %s (%s)", tier_name(t), reason);
	write_tier_env(s);
	struct output *o;
	wl_list_for_each(o, &s->outputs, link)
		output_arrange_layers(o);
	arrange_all(s);
	ipc_state_changed(s);
}

void tier_init(struct server *s)
{
	struct output *o = wl_list_empty(&s->outputs) ? NULL : wl_container_of(s->outputs.next, o, link);
	int w = 1366, h = 768;
	if (o && o->wlr->width > 0) {
		w = o->wlr->width;
		h = o->wlr->height;
	}
	probe_run(&s->probe, w, h, s->software);
	enum strata_visual_mode m = s->config.visual_mode;
	if (m == STRATA_VISUAL_AUTO) {
		enum tier t = s->probe.tier;
		char reason[220];
		snprintf(reason, sizeof reason, "auto: %s", s->probe.reason);
		/* DESIGN.md §7: on battery at 20 % or less, at most LITE. */
		if (s->battery_low && t == TIER_FULL) {
			t = TIER_LITE;
			snprintf(reason, sizeof reason, "auto: battery low (%s)", s->probe.reason);
		}
		tier_set(s, t, reason);
	} else {
		enum tier t = m == STRATA_VISUAL_FULL ? TIER_FULL : m == STRATA_VISUAL_LITE ? TIER_LITE : TIER_STILL;
		tier_set(s, t, "chosen in Settings");
	}
}

void tier_frame_report(struct server *s, uint64_t interval_ms)
{
	bool late = interval_ms > FRAME_BUDGET_MS * LATE_FACTOR;
	s->anim_stats.frames++;
	s->anim_stats.missed += late;
	stats_interval(interval_ms, late);
}

void tier_anim_finished(struct server *s)
{
	int frames = s->anim_stats.frames, missed = s->anim_stats.missed;
	s->anim_stats.frames = s->anim_stats.missed = 0;
	if (frames < 3 || s->config.visual_mode != STRATA_VISUAL_AUTO || s->tier == TIER_STILL)
		return;
	if (missed * 4 > frames)
		s->missed_streak++;
	else
		s->missed_streak = 0;
	if (s->missed_streak >= 2) {
		char reason[220];
		snprintf(reason, sizeof reason,
			 "runtime guard: %d of %d animation frames were late, reduced to keep STRATA responsive",
			 missed, frames);
		stats_guard_trip();
		tier_set(s, s->tier + 1, reason);
		ipc_send_stratum(s, "notify-tier", reason);
	}
}
