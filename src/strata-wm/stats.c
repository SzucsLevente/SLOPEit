// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Frame statistics for tests and strata-bench: how long composing a frame
 * takes (the CPU cost on pixman), how evenly animation frames arrive, how
 * often the compositor woke up while nothing moved, and what the runtime
 * guard did. Kept in fixed-size histograms, so recording costs a few adds per
 * frame and no allocation.
 *
 * "strata-ctl stats" asks for a dump: the compositor writes
 * $XDG_RUNTIME_DIR/strata-wm-stats (key=value lines) and strata-ctl prints
 * it. "strata-ctl stats reset" starts a new measurement window.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "server.h"

#define BUCKET_US 250          /* render-time histogram: 0.25 ms buckets */
#define RENDER_BUCKETS 400     /* up to 100 ms; slower frames go in the last */
#define INTERVAL_BUCKETS 200   /* animation frame interval, 1 ms buckets */

static struct {
	uint64_t since_ms;
	uint64_t frames;            /* every committed frame */
	uint64_t anim_frames;       /* frames committed while something animated */
	uint64_t anim_late;         /* animation intervals above 1.5x 16.7 ms */
	uint64_t render_us_sum, render_us_max;
	uint32_t render_hist[RENDER_BUCKETS];
	uint32_t interval_hist[INTERVAL_BUCKETS];
	uint64_t interval_sum, intervals;
	uint64_t guard_trips;
	uint64_t tier_changes;
} st;

void stats_reset(void)
{
	memset(&st, 0, sizeof st);
	st.since_ms = now_ms();
}

void stats_frame(uint64_t render_us, bool animating)
{
	if (!st.since_ms)
		st.since_ms = now_ms();
	st.frames++;
	st.anim_frames += animating;
	st.render_us_sum += render_us;
	if (render_us > st.render_us_max)
		st.render_us_max = render_us;
	uint64_t b = render_us / BUCKET_US;
	st.render_hist[b < RENDER_BUCKETS ? b : RENDER_BUCKETS - 1]++;
}

void stats_interval(uint64_t interval_ms, bool late)
{
	st.intervals++;
	st.interval_sum += interval_ms;
	st.anim_late += late;
	st.interval_hist[interval_ms < INTERVAL_BUCKETS ? interval_ms : INTERVAL_BUCKETS - 1]++;
}

void stats_guard_trip(void)
{
	st.guard_trips++;
}

void stats_tier_change(void)
{
	st.tier_changes++;
}

/* The value below which FRACTION of the samples lie, in bucket units. */
static double percentile(const uint32_t *h, int n, uint64_t total, double fraction, double unit)
{
	if (!total)
		return 0;
	uint64_t want = (uint64_t)(total * fraction + 0.999), seen = 0;
	for (int i = 0; i < n; i++) {
		seen += h[i];
		if (seen >= want)
			return (i + 1) * unit;
	}
	return n * unit;
}

void stats_write(struct server *s)
{
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char path[512], tmp[520];
	snprintf(path, sizeof path, "%s/strata-wm-stats", rt ? rt : "/tmp");
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f) {
		LOG(ERROR, "stats: %s: %s", tmp, strerror(errno));
		return;
	}
	uint64_t elapsed = st.since_ms ? now_ms() - st.since_ms : 0;
	double ms = BUCKET_US / 1000.0;
	fprintf(f, "window_s=%.1f\n", elapsed / 1000.0);
	fprintf(f, "renderer=%s\n", s->renderer_name);
	fprintf(f, "tier=%s\n", tier_name(s->tier));
	fprintf(f, "tier_reason=%s\n", s->tier_reason);
	fprintf(f, "probe_frame_ms=%.2f\n", s->probe.frame_ms);
	fprintf(f, "frames=%llu\n", (unsigned long long)st.frames);
	fprintf(f, "idle_frames=%llu\n", (unsigned long long)(st.frames - st.anim_frames));
	fprintf(f, "anim_frames=%llu\n", (unsigned long long)st.anim_frames);
	fprintf(f, "render_ms_avg=%.2f\n", st.frames ? st.render_us_sum / 1000.0 / st.frames : 0);
	fprintf(f, "render_ms_p50=%.2f\n", percentile(st.render_hist, RENDER_BUCKETS, st.frames, 0.50, ms));
	fprintf(f, "render_ms_p95=%.2f\n", percentile(st.render_hist, RENDER_BUCKETS, st.frames, 0.95, ms));
	fprintf(f, "render_ms_max=%.2f\n", st.render_us_max / 1000.0);
	fprintf(f, "anim_intervals=%llu\n", (unsigned long long)st.intervals);
	fprintf(f, "anim_interval_ms_avg=%.2f\n", st.intervals ? (double)st.interval_sum / st.intervals : 0);
	fprintf(f, "anim_interval_ms_p95=%.0f\n", percentile(st.interval_hist, INTERVAL_BUCKETS, st.intervals, 0.95, 1.0));
	fprintf(f, "anim_fps_avg=%.1f\n", st.interval_sum ? 1000.0 * st.intervals / st.interval_sum : 0);
	fprintf(f, "anim_late=%llu\n", (unsigned long long)st.anim_late);
	fprintf(f, "guard_trips=%llu\n", (unsigned long long)st.guard_trips);
	fprintf(f, "tier_changes=%llu\n", (unsigned long long)st.tier_changes);
	if (fclose(f) != 0 || rename(tmp, path) != 0)
		LOG(ERROR, "stats: cannot write %s", path);
}
