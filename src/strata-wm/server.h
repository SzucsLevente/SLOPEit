// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef STRATA_WM_SERVER_H
#define STRATA_WM_SERVER_H

#define _GNU_SOURCE
#include <stdbool.h>
#include <sys/types.h>
#include <stdint.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "strata.h"

#define MAX_LEVELS 9

#define LOG(verb, fmt, ...) wlr_log(WLR_##verb, "[strata] " fmt, ##__VA_ARGS__)

struct server;
struct view;
struct output;

/* ------------------------------------------------------------- visual tier */

enum tier { TIER_FULL = 0, TIER_LITE = 1, TIER_STILL = 2 };

struct probe_result {
	double frame_ms;      /* full-output pixman composite, ms */
	unsigned long mem_mb;
	bool software;        /* pixman renderer */
	char reason[160];
	enum tier tier;
};

/* ---------------------------------------------------------------- animation */

enum ease { EASE_DECEL, EASE_ACCEL, EASE_STANDARD };

struct anim {
	struct wl_list link;           /* server.anims */
	uint64_t start_ms;
	int duration_ms;
	enum ease ease;
	void (*step)(struct anim *a, double t); /* t in [0,1], eased */
	void (*done)(struct anim *a);
	void *data;
	bool running;
};

/* ------------------------------------------------------------------ outputs */

struct output {
	struct wl_list link;             /* server.outputs */
	struct server *server;
	struct wlr_output *wlr;
	struct wlr_scene_output *scene_output;
	struct wlr_box full;              /* layout coordinates */
	struct wlr_box usable;            /* minus layer-shell exclusive zones */
	struct wlr_scene_tree *layers[4]; /* background, bottom, top, overlay */
	struct wlr_scene_rect *ground;    /* the screen's ground colour ("void") */
	struct wlr_scene_rect *lock_cover;/* shown while locked, under lock surfaces */
	struct wlr_scene_rect *dim;       /* under the lens */
	int level;                        /* index into server.levels shown here */
	uint64_t last_frame_ms;
	uint64_t last_commit_us;          /* pacing: when the previous frame was committed */
	struct wl_event_source *pace_timer;

	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
};

/* ------------------------------------------------------------------- levels */

enum layout { LAYOUT_FILL, LAYOUT_PAIR };

struct level {
	struct wl_list views;           /* view.level_link, most recently used first */
	struct wlr_scene_tree *tree;    /* tiled and floating windows of this level */
	struct wlr_scene_tree *tiled;
	struct wlr_scene_tree *floating;
	enum layout layout;
	double pair_ratio;              /* width share of the left half */
	struct view *pair[2];           /* left, right */
	char name[48];
	bool attention;
	int anim_offset;                /* vertical offset during level animations */
};

/* Small record attached to scene nodes so input can find views and ridge parts. */
struct node_tag {
	enum { NODE_VIEW, NODE_RIDGE, NODE_LAYER, NODE_UNMANAGED, NODE_LOCK } kind;
	struct view *view;
};

/* -------------------------------------------------------------------- views */

enum view_type { VIEW_XDG, VIEW_XWAYLAND };

enum ridge_part { PART_NONE, PART_RIDGE, PART_TAG, PART_BTN_PAIR, PART_BTN_FLOAT, PART_BTN_CLOSE };

struct view_impl {
	void (*configure)(struct view *v, int x, int y, int w, int h); /* content box */
	void (*set_activated)(struct view *v, bool on);
	void (*set_fullscreen)(struct view *v, bool on);
	void (*set_tiled)(struct view *v, bool tiled);
	void (*close)(struct view *v);
	const char *(*title)(struct view *v);
	const char *(*app_id)(struct view *v);
	struct wlr_surface *(*surface)(struct view *v);
	void (*preferred_size)(struct view *v, int *w, int *h);
	bool (*wants_float)(struct view *v);
	struct view *(*parent)(struct view *v);
};

struct view {
	struct wl_list level_link;
	struct server *server;
	enum view_type type;
	const struct view_impl *impl;
	uint32_t id;
	int level;                       /* index, -1 when unmapped */
	int slot;                        /* stable number within its level: the "1" in tag 2·1 */
	bool mapped, floating, fullscreen, ssd, attention;
	bool float_placed;               /* float_box chosen */

	struct wlr_box box;              /* outer box incl. ridge, layout coords */
	struct wlr_box float_box;        /* remembered floating geometry (outer) */
	int content_w, content_h;

	struct wlr_scene_tree *tree;     /* positioned at box.x/y */
	struct wlr_scene_tree *content;  /* surface tree, positioned below ridge */
	struct wlr_scene_rect *shelf;    /* flat "shadow" of floating windows */
	struct wlr_scene_buffer *ridge;
	struct node_tag ridge_tag;
	struct {
		int w, scale;
		bool focused, floating, ssd;
		char tag[16];
		char title[256];
	} ridge_cache;
	enum ridge_part pressed;

	struct wlr_foreign_toplevel_handle_v1 *foreign;
	double open_progress;            /* clip-reveal animation, 1 = done */
	struct anim open_anim;

	union {
		struct wlr_xdg_toplevel *xdg;
		struct wlr_xwayland_surface *xsurface;
	};
	struct wlr_xdg_toplevel_decoration_v1 *xdg_deco;

	struct wl_listener map, unmap, commit, destroy;
	struct wl_listener request_fullscreen, request_maximize, request_move, request_resize;
	struct wl_listener set_title, set_app_id;
	struct wl_listener foreign_activate, foreign_close, foreign_fullscreen;
	struct wl_listener deco_request_mode, deco_destroy;
	/* Xwayland only */
	struct wl_listener associate, dissociate, request_configure, request_activate, set_class;
};

/* ------------------------------------------------------------- key bindings */

struct binding {
	uint32_t mods;          /* WLR_MODIFIER_* */
	xkb_keysym_t sym;       /* XKB_KEY_NoSymbol = modifier-only "tap" binding */
	char *action;
	char *arg;
};

/* ------------------------------------------------------------------- server */

enum cursor_mode { CURSOR_PASSTHROUGH, CURSOR_MOVE, CURSOR_RESIZE, CURSOR_RIDGE };

struct server {
	struct wl_display *display;
	struct wl_event_loop *loop;
	struct wlr_backend *backend;
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_compositor *compositor;
	bool software;                 /* pixman renderer */
	const char *renderer_name;

	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_output_layout *layout;
	struct {
		struct wlr_scene_tree *background, *bottom, *levels, *top, *fullscreen,
			*unmanaged, *dim, *overlay, *drag, *lock;
	} trees;

	struct wl_list outputs;
	struct level levels[MAX_LEVELS];
	int level_count;               /* levels in use, >= 1 */
	struct view *focused;
	uint32_t next_view_id;

	struct wlr_xdg_shell *xdg_shell;
	struct wlr_layer_shell_v1 *layer_shell;
	struct wlr_xwayland *xwayland;
	struct wlr_foreign_toplevel_manager_v1 *foreign;
	struct wlr_output_manager_v1 *output_manager;
	struct wlr_idle_notifier_v1 *idle_notifier;
	struct wlr_session_lock_manager_v1 *lock_manager;
	struct wlr_layer_surface_v1 *exclusive_layer; /* keyboard-exclusive layer surface */

	/* input */
	struct wlr_seat *seat;
	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *xcursor;
	struct wl_list keyboards;
	enum cursor_mode cursor_mode;
	struct view *grab_view;
	double grab_x, grab_y;
	struct wlr_box grab_box;
	uint32_t resize_edges;
	uint32_t last_ridge_click_ms;
	struct view *last_ridge_click_view;

	/* bindings */
	struct binding *bindings;
	size_t binding_count;
	bool super_tap_armed;          /* Super pressed with no other key yet */
	uint64_t super_down_ms;

	/* Alt+Tab switching */
	struct {
		bool active;
		struct view **list;
		size_t len, index;
	} switcher;

	/* session lock */
	struct {
		bool locked;
		struct wlr_session_lock_v1 *lock;
		struct wl_listener new_surface, unlock, destroy;
	} lock;

	/* visual tier */
	struct strata_config config;
	struct strata_theme theme;
	struct probe_result probe;
	enum tier tier;
	char tier_reason[200];
	int missed_streak;             /* consecutive janky animations */
	struct {
		int frames, missed;
	} anim_stats;
	struct wl_list anims;

	/* IPC */
	struct wl_global *shell_global;
	struct wl_list shell_clients;  /* wl_resource links */
	struct wl_event_source *state_idle;

	int idle_inhibitors;
	char socket[64];
	int cursor_size;
	bool shell_managed;            /* started the shell from strata.conf: restart it if it exits */
	bool shutting_down;
	int shell_restarts;
	bool shell_restart_pending;     /* a restarted shell has 10 s to connect */
	uint64_t shell_restart_window;
	struct wl_event_source *shell_restart_timer;
	bool battery_low;              /* the shell reports: discharging at 20 % or less */
	/* Accessibility (input.c): [accessibility] sticky-keys, slow-keys. */
	struct {
		bool sticky, slow;
		int slow_delay_ms;
		uint32_t latched, locked;    /* xkb masks set by sticky keys */
		uint32_t held;               /* sticky modifier currently down */
		bool other;                  /* another key went down while it was held */
		int shift_taps;              /* five Shift taps toggle sticky keys */
		uint64_t shift_tap_ms;
		struct wl_event_source *slow_timer;
		struct wlr_keyboard *slow_kb;
		uint32_t slow_keycode;       /* evdev code of the key waiting, 0 = none */
		bool slow_accepted[256];     /* pressed long enough: forward its release */
	} a11y;
	struct wl_list pointers;        /* struct pointer_dev */
	bool greeter;                  /* --greeter: login screen only, no bindings or shell */
	pid_t greeter_pid;
	bool lens_open;

	struct wl_listener new_output, new_input, new_xdg_toplevel, new_xdg_popup,
		new_layer_surface, new_xdg_decoration, request_cursor, request_set_selection,
		request_set_primary_selection, request_start_drag, start_drag,
		cursor_motion, cursor_motion_absolute, cursor_button, cursor_axis, cursor_frame,
		output_layout_change, output_manager_apply, output_manager_test, new_lock,
		xwayland_ready, xwayland_new_surface, activation_request, new_idle_inhibitor,
		cursor_shape_request, gamma_set, new_virtual_keyboard;
};

/* main.c */
void server_spawn(struct server *s, const char *command);
void server_reload(struct server *s);
uint64_t now_ms(void);
uint64_t now_us(void);
const char *tier_name(enum tier t);

/* output.c */
void output_init(struct server *s);
void outputs_apply_config(struct server *s);
void cursor_apply_config(struct server *s);
void input_apply_pointer_config(struct server *s);
struct output *output_at(struct server *s, double lx, double ly);
struct output *output_focused(struct server *s);
struct output *output_showing_level(struct server *s, int level);
void output_arrange_layers(struct output *o);
void outputs_schedule_frame(struct server *s);
void theme_apply(struct server *s);
void outputs_update_manager(struct server *s);
int output_auto_scale_x100(struct server *s, struct wlr_output *wlr);

/* layer.c */
void layer_init(struct server *s);
void layer_focus_exclusive(struct server *s);
void output_arrange_layers(struct output *o);

/* view.c */
void xdg_init(struct server *s);
void view_init_common(struct view *v, struct server *s, enum view_type type, const struct view_impl *impl);
void view_map(struct view *v);
void view_unmap(struct view *v);
void view_destroy_common(struct view *v);
void view_focus(struct view *v);
void view_update_title(struct view *v);
struct view *view_from_surface(struct server *s, struct wlr_surface *surface);
struct view *view_at(struct server *s, double lx, double ly, struct wlr_surface **surface,
		     double *sx, double *sy, enum ridge_part *part);
void view_set_box(struct view *v, struct wlr_box box);
void view_update_clip(struct view *v);
void view_request_activate(struct view *v);

/* xwayland.c */
void xwayland_init(struct server *s);

/* layout.c */
void levels_init(struct server *s);
struct level *level_current(struct server *s);
int level_current_index(struct server *s);
void level_add_view(struct server *s, struct view *v, int level);
void level_remove_view(struct server *s, struct view *v);
void arrange_level(struct server *s, int level);
void arrange_all(struct server *s);
void level_go(struct server *s, int level, bool animate);
void level_send_view(struct server *s, struct view *v, int level, bool follow);
void layout_fill(struct server *s);
void layout_pair(struct server *s, int side);
void layout_swap(struct server *s);
void layout_resize_pair(struct server *s, double delta);
void view_toggle_float(struct view *v);
void view_toggle_fullscreen(struct view *v);
void view_set_fullscreen(struct view *v, bool on);
struct view *level_top_view(struct server *s, int level);
void focus_level_top(struct server *s);
void level_prune(struct server *s);
void view_set_attention(struct view *v);

/* ridge.c (drawing with pixman + fcft) */
void draw_init(void);
void draw_finish(void);
void ridge_update(struct view *v, bool force);
int ridge_height(struct view *v);
enum ridge_part ridge_hit(struct view *v, double x, double y);

/* input.c */
void input_init(struct server *s);
void input_apply_keyboard_config(struct server *s);
void a11y_set_sticky(struct server *s, bool on, bool announce);
void input_apply_a11y_config(struct server *s);

/* stats.c */
void stats_reset(void);
void stats_frame(uint64_t render_us, bool animating);
void stats_interval(uint64_t interval_ms, bool late);
void stats_guard_trip(void);
void stats_tier_change(void);
void stats_write(struct server *s);
void seat_focus_surface(struct server *s, struct wlr_surface *surface);
void cursor_begin_grab(struct server *s, struct view *v, enum cursor_mode mode, uint32_t edges);
void cursor_refocus(struct server *s);

/* keys.c */
void bindings_load(struct server *s);
void bindings_free(struct server *s);
bool bindings_handle(struct server *s, uint32_t mods, xkb_keysym_t sym);
void action_run(struct server *s, const char *action, const char *arg);
void switcher_step(struct server *s, int dir);
void switcher_finish(struct server *s, bool commit);

/* anim.c */
void anim_start(struct server *s, struct anim *a, int duration_ms, enum ease ease,
		void (*step)(struct anim *, double), void (*done)(struct anim *), void *data);
void anim_cancel(struct server *s, struct anim *a);
bool anims_tick(struct server *s, uint64_t now);
int tier_duration(struct server *s, int ms);
void tier_init(struct server *s);
void tier_set(struct server *s, enum tier t, const char *reason);
void tier_frame_report(struct server *s, uint64_t interval_ms);
void tier_anim_finished(struct server *s);
void probe_run(struct probe_result *r, int width, int height, bool software);

/* lock.c */
void lock_init(struct server *s);

/* protocols.c */
void protocols_init(struct server *s);

/* ipc.c */
void ipc_init(struct server *s);
void ipc_state_changed(struct server *s);
void ipc_send_stratum(struct server *s, const char *name, const char *arg);
void ipc_send_switcher(struct server *s, uint32_t state, uint32_t view_id);
bool ipc_has_shell(struct server *s);

#endif
