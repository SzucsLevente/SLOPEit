// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "cursor-shape-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct sui_app {
	GMainLoop *loop;
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct ext_session_lock_manager_v1 *lock_manager;
	struct wp_cursor_shape_manager_v1 *cursor_shape;
	struct wl_list outputs;
	struct wl_list surfaces;
	GSource *source;

	struct wl_keyboard *keyboard;
	struct wl_pointer *pointer;
	struct wp_cursor_shape_device_v1 *cursor_device;
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xkb_state;
	struct sui_surface *kb_focus, *ptr_focus;
	double ptr_x, ptr_y;
	double scroll_acc;
	int repeat_rate, repeat_delay;
	guint repeat_source;
	uint32_t repeat_key;

	struct {
		struct ext_session_lock_v1 *lock;
		const struct sui_surface_impl *impl;
		void *data;
		void (*locked)(void *);
		void (*finished)(void *);
	} lk;

	struct {
		const char *name;
		uint32_t version;
		uint32_t global;
	} extra[64]; /* every other global; compositors offer ~40 */
	size_t nextra;
};

/* ------------------------------------------------------------ GLib source */

struct wl_source {
	GSource base;
	struct sui_app *app;
	gpointer tag;
};

static gboolean src_prepare(GSource *base, gint *timeout)
{
	struct wl_source *s = (struct wl_source *)base;
	struct wl_display *d = s->app->display;
	while (wl_display_prepare_read(d) != 0)
		wl_display_dispatch_pending(d);
	wl_display_flush(d);
	*timeout = -1;
	return FALSE;
}

static gboolean src_check(GSource *base)
{
	struct wl_source *s = (struct wl_source *)base;
	GIOCondition rev = g_source_query_unix_fd(base, s->tag);
	if (rev & (G_IO_ERR | G_IO_HUP)) {
		wl_display_cancel_read(s->app->display);
		g_printerr("strata: lost the connection to the compositor\n");
		g_main_loop_quit(s->app->loop);
		return FALSE;
	}
	if (rev & G_IO_IN) {
		if (wl_display_read_events(s->app->display) < 0) {
			g_main_loop_quit(s->app->loop);
			return FALSE;
		}
		return TRUE;
	}
	wl_display_cancel_read(s->app->display);
	return FALSE;
}

static gboolean src_dispatch(GSource *base, GSourceFunc cb, gpointer data)
{
	(void)cb; (void)data;
	struct wl_source *s = (struct wl_source *)base;
	if (wl_display_dispatch_pending(s->app->display) < 0)
		g_main_loop_quit(s->app->loop);
	return G_SOURCE_CONTINUE;
}

static GSourceFuncs src_funcs = { src_prepare, src_check, src_dispatch, NULL, NULL, NULL };

/* ---------------------------------------------------------------- buffers */

static void draw_now(struct sui_surface *s);

static void buffer_release(void *data, struct wl_buffer *wl)
{
	(void)wl;
	struct sui_buffer *b = data;
	b->busy = false;
	/* A redraw that found both buffers on screen waits for this. */
	struct sui_surface *s = b->owner;
	if (s && s->dirty && !s->frame_pending)
		draw_now(s);
}

static const struct wl_buffer_listener buffer_listener = { buffer_release };

static void buffer_free(struct sui_buffer *b)
{
	if (b->wl)
		wl_buffer_destroy(b->wl);
	if (b->data)
		munmap(b->data, b->size);
	memset(b, 0, sizeof *b);
}

static bool buffer_alloc(struct sui_app *app, struct sui_buffer *b, int w, int h)
{
	buffer_free(b);
	b->width = w;
	b->height = h;
	b->stride = w * 4;
	b->size = (size_t)b->stride * (size_t)h;
	int fd = memfd_create("strata-shm", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (fd < 0 || ftruncate(fd, (off_t)b->size) < 0) {
		if (fd >= 0)
			close(fd);
		return false;
	}
	b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->data == MAP_FAILED) {
		b->data = NULL;
		close(fd);
		return false;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)b->size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, b->stride, WL_SHM_FORMAT_ARGB8888);
	wl_buffer_add_listener(b->wl, &buffer_listener, b);
	wl_shm_pool_destroy(pool);
	close(fd);
	return true;
}

/* ---------------------------------------------------------------- drawing */

static const struct wl_callback_listener frame_listener;

static void request_frame(struct sui_surface *s)
{
	if (s->frame_pending)
		return;
	struct wl_callback *cb = wl_surface_frame(s->wl);
	wl_callback_add_listener(cb, &frame_listener, s);
	s->frame_pending = true;
}

static void draw_now(struct sui_surface *s)
{
	if (!s->configured || s->width <= 0 || s->height <= 0)
		return;
	int w = s->width * s->scale, h = s->height * s->scale;
	struct sui_buffer *b = NULL;
	for (int i = 0; i < 2; i++)
		if (!s->buffers[i].busy) {
			b = &s->buffers[i];
			break;
		}
	if (!b) {
		/* Both buffers still held by the compositor: buffer_release
		 * redraws. (A frame request alone would never fire: frame
		 * callbacks only take effect with a commit.) */
		s->dirty = true;
		return;
	}
	if ((b->width != w || b->height != h) && !buffer_alloc(s->app, b, w, h))
		return;
	struct sd_canvas c;
	sd_canvas_wrap(&c, b->data, w, h, b->stride, s->scale);
	if (s->impl->draw)
		s->impl->draw(s, &c);
	sd_canvas_finish(&c);
	wl_surface_set_buffer_scale(s->wl, s->scale);
	wl_surface_attach(s->wl, b->wl, 0, 0);
	wl_surface_damage_buffer(s->wl, 0, 0, w, h);
	b->busy = true;
	b->owner = s;
	s->dirty = false;
	if (s->animating)
		request_frame(s);
	wl_surface_commit(s->wl);
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
	struct sui_surface *s = data;
	wl_callback_destroy(cb);
	s->frame_pending = false;
	if (s->animating && s->impl->frame)
		s->impl->frame(s, time);
	if (s->dirty || s->animating)
		draw_now(s);
}

static const struct wl_callback_listener frame_listener = { frame_done };

void sui_surface_redraw(struct sui_surface *s)
{
	s->dirty = true;
	if (!s->frame_pending)
		draw_now(s);
}

void sui_app_redraw_all(struct sui_app *app)
{
	struct sui_surface *s;
	wl_list_for_each(s, &app->surfaces, link)
		sui_surface_redraw(s);
}

void sui_surface_animate(struct sui_surface *s, bool on)
{
	s->animating = on;
	if (on)
		sui_surface_redraw(s);
}

/* ---------------------------------------------------------------- surfaces */

static void surface_enter(void *data, struct wl_surface *wl, struct wl_output *o) { (void)data; (void)wl; (void)o; }
static void surface_leave(void *data, struct wl_surface *wl, struct wl_output *o) { (void)data; (void)wl; (void)o; }

static void preferred_scale(void *data, struct wl_surface *wl, int32_t factor)
{
	(void)wl;
	struct sui_surface *s = data;
	if (factor >= 1 && factor != s->scale) {
		s->scale = factor;
		sui_surface_redraw(s);
	}
}

static void preferred_transform(void *data, struct wl_surface *wl, uint32_t t) { (void)data; (void)wl; (void)t; }

static const struct wl_surface_listener surface_listener = {
	surface_enter, surface_leave, preferred_scale, preferred_transform,
};

static struct sui_surface *surface_new(struct sui_app *app, const struct sui_surface_impl *impl, void *data)
{
	struct sui_surface *s = calloc(1, sizeof *s);
	s->app = app;
	s->impl = impl;
	s->data = data;
	s->scale = 1;
	s->wl = wl_compositor_create_surface(app->compositor);
	wl_surface_add_listener(s->wl, &surface_listener, s);
	wl_surface_set_user_data(s->wl, s);
	wl_list_insert(&app->surfaces, &s->link);
	return s;
}

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h)
{
	struct sui_surface *s = data;
	zwlr_layer_surface_v1_ack_configure(l, serial);
	bool changed = !s->configured || (int)w != s->width || (int)h != s->height;
	s->width = (int)w;
	s->height = (int)h;
	s->configured = true;
	if (changed && s->impl->configured)
		s->impl->configured(s);
	sui_surface_redraw(s);
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l)
{
	(void)l;
	struct sui_surface *s = data;
	if (s->impl->closed)
		s->impl->closed(s);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = { layer_configure, layer_closed };

struct sui_surface *sui_layer_new(struct sui_app *app, struct sui_output *output, int layer,
				  const char *ns, const struct sui_surface_impl *impl, void *data)
{
	if (!app->layer_shell)
		return NULL;
	struct sui_surface *s = surface_new(app, impl, data);
	s->output = output;
	if (output && output->scale > 1)
		s->scale = output->scale;
	s->role = zwlr_layer_shell_v1_get_layer_surface(app->layer_shell, s->wl, output ? output->wl : NULL,
							(uint32_t)layer, ns);
	zwlr_layer_surface_v1_add_listener(s->role, &layer_listener, s);
	return s;
}

void sui_layer_set(struct sui_surface *s, uint32_t anchor, int width, int height, int exclusive,
		   int mt, int mr, int mb, int ml, int keyboard)
{
	struct zwlr_layer_surface_v1 *l = s->role;
	zwlr_layer_surface_v1_set_anchor(l, anchor);
	zwlr_layer_surface_v1_set_size(l, (uint32_t)width, (uint32_t)height);
	zwlr_layer_surface_v1_set_exclusive_zone(l, exclusive);
	zwlr_layer_surface_v1_set_margin(l, mt, mr, mb, ml);
	zwlr_layer_surface_v1_set_keyboard_interactivity(l, (uint32_t)keyboard);
}

void sui_surface_commit_initial(struct sui_surface *s)
{
	wl_surface_commit(s->wl);
}

void sui_surface_destroy(struct sui_surface *s)
{
	if (!s)
		return;
	struct sui_app *app = s->app;
	if (app->kb_focus == s)
		app->kb_focus = NULL;
	if (app->ptr_focus == s)
		app->ptr_focus = NULL;
	if (s->role) {
		if (s->is_lock)
			ext_session_lock_surface_v1_destroy(s->role);
		else
			zwlr_layer_surface_v1_destroy(s->role);
	}
	wl_surface_destroy(s->wl);
	buffer_free(&s->buffers[0]);
	buffer_free(&s->buffers[1]);
	wl_list_remove(&s->link);
	free(s);
}

/* -------------------------------------------------------------- lock */

static void lock_surface_configure(void *data, struct ext_session_lock_surface_v1 *l, uint32_t serial,
				   uint32_t w, uint32_t h)
{
	struct sui_surface *s = data;
	ext_session_lock_surface_v1_ack_configure(l, serial);
	s->width = (int)w;
	s->height = (int)h;
	s->configured = true;
	if (s->impl->configured)
		s->impl->configured(s);
	sui_surface_redraw(s);
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener = { lock_surface_configure };

static void lock_add_output(struct sui_app *app, struct sui_output *o)
{
	struct sui_surface *s = surface_new(app, app->lk.impl, app->lk.data);
	s->is_lock = true;
	s->output = o;
	s->scale = o->scale > 0 ? o->scale : 1;
	s->role = ext_session_lock_v1_get_lock_surface(app->lk.lock, s->wl, o->wl);
	ext_session_lock_surface_v1_add_listener(s->role, &lock_surface_listener, s);
}

static void lock_locked(void *data, struct ext_session_lock_v1 *l)
{
	(void)l;
	struct sui_app *app = data;
	if (app->lk.locked)
		app->lk.locked(app->lk.data);
}

static void lock_finished(void *data, struct ext_session_lock_v1 *l)
{
	(void)l;
	struct sui_app *app = data;
	if (app->lk.finished)
		app->lk.finished(app->lk.data);
}

static const struct ext_session_lock_v1_listener lock_listener = { lock_locked, lock_finished };

bool sui_lock(struct sui_app *app, const struct sui_surface_impl *impl, void *data,
	      void (*locked)(void *), void (*finished)(void *))
{
	if (!app->lock_manager)
		return false;
	app->lk.impl = impl;
	app->lk.data = data;
	app->lk.locked = locked;
	app->lk.finished = finished;
	app->lk.lock = ext_session_lock_manager_v1_lock(app->lock_manager);
	ext_session_lock_v1_add_listener(app->lk.lock, &lock_listener, app);
	struct sui_output *o;
	wl_list_for_each(o, &app->outputs, link)
		lock_add_output(app, o);
	return true;
}

void sui_unlock(struct sui_app *app)
{
	if (!app->lk.lock)
		return;
	struct sui_surface *s, *tmp;
	wl_list_for_each_safe(s, tmp, &app->surfaces, link)
		if (s->is_lock)
			sui_surface_destroy(s);
	ext_session_lock_v1_unlock_and_destroy(app->lk.lock);
	app->lk.lock = NULL;
	wl_display_roundtrip(app->display);
}

/* --------------------------------------------------------------- keyboard */

static uint32_t mods_now(struct sui_app *app)
{
	if (!app->xkb_state)
		return 0;
	uint32_t m = 0;
	if (xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= SUI_SHIFT;
	if (xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) m |= SUI_CTRL;
	if (xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= SUI_ALT;
	if (xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0) m |= SUI_SUPER;
	return m;
}

uint32_t sui_app_modifiers(struct sui_app *app) { return mods_now(app); }

bool sui_app_caps_lock(struct sui_app *app)
{
	return app->xkb_state &&
	       xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_EFFECTIVE) > 0;
}

const char *sui_app_layout_name(struct sui_app *app)
{
	if (!app->keymap || !app->xkb_state)
		return "";
	xkb_layout_index_t idx = xkb_state_serialize_layout(app->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
	const char *n = xkb_keymap_layout_get_name(app->keymap, idx);
	return n ? n : "";
}

static void send_key(struct sui_app *app, uint32_t key)
{
	if (getenv("SUI_DEBUG_KEYS"))
		fprintf(stderr, "sui: key %u focus=%p state=%p\n", key, (void *)app->kb_focus, (void *)app->xkb_state);
	if (!app->kb_focus || !app->kb_focus->impl->key || !app->xkb_state)
		return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(app->xkb_state, key + 8);
	char utf8[16] = "";
	xkb_state_key_get_utf8(app->xkb_state, key + 8, utf8, sizeof utf8);
	if ((unsigned char)utf8[0] < 0x20 || utf8[0] == 0x7f)
		utf8[0] = '\0';
	app->kb_focus->impl->key(app->kb_focus, sym, mods_now(app), utf8);
}

static gboolean repeat_tick(gpointer data)
{
	struct sui_app *app = data;
	send_key(app, app->repeat_key);
	return G_SOURCE_CONTINUE;
}

static gboolean repeat_start(gpointer data)
{
	struct sui_app *app = data;
	send_key(app, app->repeat_key);
	app->repeat_source = g_timeout_add(1000 / (app->repeat_rate > 0 ? app->repeat_rate : 25), repeat_tick, app);
	return G_SOURCE_REMOVE;
}

static void repeat_stop(struct sui_app *app)
{
	if (app->repeat_source)
		g_source_remove(app->repeat_source);
	app->repeat_source = 0;
}

static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd, uint32_t size)
{
	(void)kb;
	struct sui_app *app = data;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return;
	struct xkb_keymap *km = xkb_keymap_new_from_string(app->xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1,
							   XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	if (!km)
		return;
	if (app->xkb_state)
		xkb_state_unref(app->xkb_state);
	if (app->keymap)
		xkb_keymap_unref(app->keymap);
	app->keymap = km;
	app->xkb_state = xkb_state_new(km);
}

static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *surf, struct wl_array *keys)
{
	(void)kb; (void)serial; (void)keys;
	struct sui_app *app = data;
	app->kb_focus = surf ? wl_surface_get_user_data(surf) : NULL;
	if (app->kb_focus) {
		app->kb_focus->has_focus = true;
		if (app->kb_focus->impl->focus)
			app->kb_focus->impl->focus(app->kb_focus, true);
	}
}

static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *surf)
{
	(void)kb; (void)serial; (void)surf;
	struct sui_app *app = data;
	repeat_stop(app);
	if (app->kb_focus) {
		app->kb_focus->has_focus = false;
		if (app->kb_focus->impl->focus)
			app->kb_focus->impl->focus(app->kb_focus, false);
	}
	app->kb_focus = NULL;
}

static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
	(void)kb; (void)serial; (void)time;
	struct sui_app *app = data;
	repeat_stop(app);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
		return;
	send_key(app, key);
	if (app->keymap && xkb_keymap_key_repeats(app->keymap, key + 8) && app->repeat_rate > 0) {
		app->repeat_key = key;
		app->repeat_source = g_timeout_add((guint)app->repeat_delay, repeat_start, app);
	}
}

static void kb_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t dep, uint32_t lat,
			 uint32_t lock, uint32_t group)
{
	(void)kb; (void)serial;
	struct sui_app *app = data;
	if (app->xkb_state)
		xkb_state_update_mask(app->xkb_state, dep, lat, lock, 0, 0, group);
	if (app->kb_focus && app->kb_focus->is_lock)
		sui_surface_redraw(app->kb_focus); /* caps lock indicator */
}

static void kb_repeat(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay)
{
	(void)kb;
	struct sui_app *app = data;
	app->repeat_rate = rate;
	app->repeat_delay = delay;
}

static const struct wl_keyboard_listener kb_listener = {
	kb_keymap, kb_enter, kb_leave, kb_key, kb_modifiers, kb_repeat,
};

/* ---------------------------------------------------------------- pointer */

static void ptr_dispatch(struct sui_app *app, enum sui_pointer_event ev, uint32_t button, double scroll)
{
	struct sui_surface *s = app->ptr_focus;
	if (s && s->impl->pointer)
		s->impl->pointer(s, ev, app->ptr_x, app->ptr_y, button, scroll);
}

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf,
		      wl_fixed_t x, wl_fixed_t y)
{
	(void)p;
	struct sui_app *app = data;
	app->ptr_focus = surf ? wl_surface_get_user_data(surf) : NULL;
	app->ptr_x = wl_fixed_to_double(x);
	app->ptr_y = wl_fixed_to_double(y);
	if (app->cursor_device)
		wp_cursor_shape_device_v1_set_shape(app->cursor_device, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
	ptr_dispatch(app, SUI_PTR_ENTER, 0, 0);
}

static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf)
{
	(void)p; (void)serial; (void)surf;
	struct sui_app *app = data;
	ptr_dispatch(app, SUI_PTR_LEAVE, 0, 0);
	app->ptr_focus = NULL;
}

static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	(void)p; (void)time;
	struct sui_app *app = data;
	app->ptr_x = wl_fixed_to_double(x);
	app->ptr_y = wl_fixed_to_double(y);
	ptr_dispatch(app, SUI_PTR_MOTION, 0, 0);
}

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state)
{
	(void)p; (void)serial; (void)time;
	struct sui_app *app = data;
	ptr_dispatch(app, state == WL_POINTER_BUTTON_STATE_PRESSED ? SUI_PTR_PRESS : SUI_PTR_RELEASE, button, 0);
}

static void ptr_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value)
{
	(void)p; (void)time;
	struct sui_app *app = data;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
		return;
	/* One "step" per 15 units (a classic wheel click is 15). */
	app->scroll_acc += wl_fixed_to_double(value);
	while (app->scroll_acc >= 15) { app->scroll_acc -= 15; ptr_dispatch(app, SUI_PTR_SCROLL, 0, 1); }
	while (app->scroll_acc <= -15) { app->scroll_acc += 15; ptr_dispatch(app, SUI_PTR_SCROLL, 0, -1); }
}

static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_rel(void *d, struct wl_pointer *p, uint32_t a, uint32_t r) { (void)d; (void)p; (void)a; (void)r; }

static const struct wl_pointer_listener ptr_listener = {
	ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame,
	ptr_axis_source, ptr_axis_stop, ptr_axis_discrete, ptr_axis_value120, ptr_axis_rel,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps)
{
	struct sui_app *app = data;
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
		app->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(app->keyboard, &kb_listener, app);
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
		/* Last keyboard unplugged: stop a running repeat, drop the object. */
		repeat_stop(app);
		wl_keyboard_release(app->keyboard);
		app->keyboard = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(app->pointer, &ptr_listener, app);
		if (app->cursor_shape)
			app->cursor_device = wp_cursor_shape_manager_v1_get_pointer(app->cursor_shape, app->pointer);
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) { (void)data; (void)seat; (void)name; }

static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ----------------------------------------------------------------- outputs */

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
			 int32_t sub, const char *make, const char *model, int32_t t)
{
	(void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)t;
}

static void out_mode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r)
{
	(void)o; (void)r;
	struct sui_output *out = data;
	if (flags & WL_OUTPUT_MODE_CURRENT) {
		out->width = w;
		out->height = h;
	}
}

static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }

static void out_scale(void *data, struct wl_output *o, int32_t factor)
{
	(void)o;
	struct sui_output *out = data;
	out->scale = factor;
}

static void out_name(void *data, struct wl_output *o, const char *name)
{
	(void)o;
	struct sui_output *out = data;
	snprintf(out->name, sizeof out->name, "%s", name);
}

static void out_description(void *d, struct wl_output *o, const char *s) { (void)d; (void)o; (void)s; }

static const struct wl_output_listener output_listener = {
	out_geometry, out_mode, out_done, out_scale, out_name, out_description,
};

/* ---------------------------------------------------------------- registry */

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version)
{
	struct sui_app *app = data;
	if (!strcmp(iface, wl_compositor_interface.name))
		app->compositor = wl_registry_bind(r, name, &wl_compositor_interface, version < 6 ? version : 6);
	else if (!strcmp(iface, wl_shm_interface.name))
		app->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name) && !app->seat) {
		app->seat = wl_registry_bind(r, name, &wl_seat_interface, version < 7 ? version : 7);
		wl_seat_add_listener(app->seat, &seat_listener, app);
	} else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		app->layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
	else if (!strcmp(iface, ext_session_lock_manager_v1_interface.name))
		app->lock_manager = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
	else if (!strcmp(iface, wp_cursor_shape_manager_v1_interface.name))
		app->cursor_shape = wl_registry_bind(r, name, &wp_cursor_shape_manager_v1_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name)) {
		struct sui_output *o = calloc(1, sizeof *o);
		o->app = app;
		o->global_name = name;
		o->scale = 1;
		o->wl = wl_registry_bind(r, name, &wl_output_interface, version < 4 ? version : 4);
		wl_output_add_listener(o->wl, &output_listener, o);
		wl_list_insert(app->outputs.prev, &o->link);
		if (app->lk.lock)
			lock_add_output(app, o);
	} else if (app->nextra < sizeof app->extra / sizeof app->extra[0]) {
		app->extra[app->nextra].name = g_intern_string(iface);
		app->extra[app->nextra].version = version;
		app->extra[app->nextra].global = name;
		app->nextra++;
	}
}

static void reg_remove(void *data, struct wl_registry *r, uint32_t name)
{
	(void)r;
	struct sui_app *app = data;
	struct sui_output *o, *tmp;
	wl_list_for_each_safe(o, tmp, &app->outputs, link)
		if (o->global_name == name) {
			struct sui_surface *s, *stmp;
			wl_list_for_each_safe(s, stmp, &app->surfaces, link)
				if (s->output == o && s->is_lock)
					sui_surface_destroy(s);
				else if (s->output == o)
					s->output = NULL;
			wl_output_destroy(o->wl);
			wl_list_remove(&o->link);
			free(o);
		}
}

static const struct wl_registry_listener registry_listener = { reg_global, reg_remove };

struct wl_seat *sui_app_seat(struct sui_app *app)
{
	return app->seat;
}

void *sui_app_bind(struct sui_app *app, const struct wl_interface *iface, uint32_t version)
{
	for (size_t i = 0; i < app->nextra; i++)
		if (!strcmp(app->extra[i].name, iface->name))
			return wl_registry_bind(app->registry, app->extra[i].global, iface,
						version < app->extra[i].version ? version : app->extra[i].version);
	return NULL;
}

struct sui_app *sui_app_new(GMainLoop *loop)
{
	struct sui_app *app = calloc(1, sizeof *app);
	app->loop = loop;
	wl_list_init(&app->outputs);
	wl_list_init(&app->surfaces);
	app->repeat_rate = 25;
	app->repeat_delay = 400;
	app->display = wl_display_connect(NULL);
	if (!app->display) {
		free(app);
		return NULL;
	}
	app->xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	app->registry = wl_display_get_registry(app->display);
	wl_registry_add_listener(app->registry, &registry_listener, app);
	wl_display_roundtrip(app->display);
	wl_display_roundtrip(app->display); /* output and seat details */
	if (!app->compositor || !app->shm) {
		g_printerr("strata: the compositor lacks wl_compositor or wl_shm\n");
		wl_display_disconnect(app->display);
		free(app);
		return NULL;
	}
	struct wl_source *src = (struct wl_source *)g_source_new(&src_funcs, sizeof *src);
	src->app = app;
	src->tag = g_source_add_unix_fd(&src->base, wl_display_get_fd(app->display), G_IO_IN | G_IO_ERR | G_IO_HUP);
	g_source_attach(&src->base, NULL);
	app->source = &src->base;
	sd_init();
	return app;
}

void sui_app_destroy(struct sui_app *app)
{
	struct sui_surface *s, *stmp;
	wl_list_for_each_safe(s, stmp, &app->surfaces, link)
		sui_surface_destroy(s);
	repeat_stop(app);
	if (app->source) {
		g_source_destroy(app->source);
		g_source_unref(app->source);
	}
	wl_display_flush(app->display);
	wl_display_disconnect(app->display);
	if (app->xkb_state) xkb_state_unref(app->xkb_state);
	if (app->keymap) xkb_keymap_unref(app->keymap);
	xkb_context_unref(app->xkb);
	free(app);
}

struct wl_display *sui_app_display(struct sui_app *app) { return app->display; }
struct wl_list *sui_app_outputs(struct sui_app *app) { return &app->outputs; }
