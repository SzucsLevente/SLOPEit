// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * libstrata-ui: the Wayland client side of STRATA's own programs (shell, lock
 * screen, greeter). Layer-shell and session-lock surfaces drawn on the CPU into
 * double-buffered shared memory, keyboard (xkbcommon, key repeat) and pointer
 * input routed to the surface that has focus, all driven from a GLib main loop
 * so D-Bus, timers and Wayland share one event loop.
 */
#ifndef STRATA_UI_H
#define STRATA_UI_H

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "draw.h"

struct sui_app;
struct sui_surface;

enum sui_mod { SUI_SHIFT = 1, SUI_CTRL = 2, SUI_ALT = 4, SUI_SUPER = 8 };

enum sui_pointer_event { SUI_PTR_ENTER, SUI_PTR_LEAVE, SUI_PTR_MOTION, SUI_PTR_PRESS, SUI_PTR_RELEASE, SUI_PTR_SCROLL };

struct sui_surface_impl {
	/* Draw the whole surface. C is in buffer pixels (logical * c->scale). */
	void (*draw)(struct sui_surface *s, struct sd_canvas *c);
	/* Key press (also repeats). UTF8 is the text the key produces, or "". */
	void (*key)(struct sui_surface *s, xkb_keysym_t sym, uint32_t mods, const char *utf8);
	/* Pointer in logical coordinates; BUTTON is a Linux BTN_* code; SCROLL in steps. */
	void (*pointer)(struct sui_surface *s, enum sui_pointer_event ev, double x, double y,
			uint32_t button, double scroll);
	/* Size known (first configure or a change). */
	void (*configured)(struct sui_surface *s);
	/* The compositor closed the surface (output gone); the callback must destroy it. */
	void (*closed)(struct sui_surface *s);
	/* Animation tick while sui_surface_animate(s, true); TIME_MS from the compositor. */
	void (*frame)(struct sui_surface *s, uint32_t time_ms);
	/* Keyboard focus gained or lost. */
	void (*focus)(struct sui_surface *s, bool focused);
};

struct sui_output {
	struct wl_list link;
	struct sui_app *app;
	struct wl_output *wl;
	uint32_t global_name;
	char name[64];
	int scale;
	int width, height;   /* current mode, pixels */
};

struct sui_surface {
	struct wl_list link;
	struct sui_app *app;
	const struct sui_surface_impl *impl;
	void *data;
	struct wl_surface *wl;
	void *role;            /* zwlr_layer_surface_v1 or ext_session_lock_surface_v1 */
	bool is_lock;
	struct sui_output *output;
	int width, height;     /* logical, from the compositor */
	int scale;
	bool configured, dirty, frame_pending, animating, has_focus;
	struct sui_buffer {
		struct wl_buffer *wl;
		void *data;
		size_t size;
		int width, height, stride;
		bool busy;
		struct sui_surface *owner;
	} buffers[2];
};

struct sui_app *sui_app_new(GMainLoop *loop);
void sui_app_destroy(struct sui_app *app);
struct wl_display *sui_app_display(struct sui_app *app);
struct wl_list *sui_app_outputs(struct sui_app *app); /* struct sui_output.link */
uint32_t sui_app_modifiers(struct sui_app *app);
bool sui_app_caps_lock(struct sui_app *app);
const char *sui_app_layout_name(struct sui_app *app);
struct wl_seat *sui_app_seat(struct sui_app *app);
/* Bind an extra global by interface name (strata-shell-v1, idle notifier). */
void *sui_app_bind(struct sui_app *app, const struct wl_interface *iface, uint32_t version);

/* Layer surfaces. LAYER: 0 background, 1 bottom, 2 top, 3 overlay.
 * ANCHOR: zwlr_layer_surface_v1 anchor bits (1 top, 2 bottom, 4 left, 8 right).
 * KEYBOARD: 0 none, 1 exclusive, 2 on demand. OUTPUT NULL = compositor's choice. */
struct sui_surface *sui_layer_new(struct sui_app *app, struct sui_output *output, int layer,
				  const char *namespace, const struct sui_surface_impl *impl, void *data);
void sui_layer_set(struct sui_surface *s, uint32_t anchor, int width, int height, int exclusive,
		   int margin_top, int margin_right, int margin_bottom, int margin_left, int keyboard);
void sui_surface_commit_initial(struct sui_surface *s);

/* Session lock: callbacks for the lock surfaces created on every output. */
bool sui_lock(struct sui_app *app, const struct sui_surface_impl *impl, void *data,
	      void (*locked)(void *data), void (*finished)(void *data));
void sui_unlock(struct sui_app *app);

void sui_surface_redraw(struct sui_surface *s);
/* Redraw every surface of the app (lock surfaces are created per output by the library). */
void sui_app_redraw_all(struct sui_app *app);
void sui_surface_animate(struct sui_surface *s, bool on);
void sui_surface_destroy(struct sui_surface *s);

#endif
