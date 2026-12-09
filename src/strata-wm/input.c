// SPDX-License-Identifier: GPL-3.0-or-later
/* Seat, keyboards, pointer, cursor: focus, key bindings, ridge controls and
 * move/resize of floating windows. */
#include <libinput.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>

#include "server.h"

#define SUPER_TAP_MS 400
#define DOUBLE_CLICK_MS 400

struct keyboard {
	struct wl_list link;
	struct server *server;
	struct wlr_keyboard *wlr;
	struct wl_listener modifiers, key, destroy;
};

/* ---------------------------------------------------------------- focus */

void seat_focus_surface(struct server *s, struct wlr_surface *surface)
{
	if (!surface) {
		wlr_seat_keyboard_notify_clear_focus(s->seat);
		return;
	}
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
	if (kb)
		wlr_seat_keyboard_notify_enter(s->seat, surface, kb->keycodes, kb->num_keycodes, &kb->modifiers);
	else
		wlr_seat_keyboard_notify_enter(s->seat, surface, NULL, 0, NULL);
}

/* ------------------------------------------------------------- keyboards */

static struct xkb_keymap *make_keymap(struct server *s)
{
	struct xkb_rule_names names = {
		.layout = strata_config_get(&s->config, "keyboard", "layout", NULL),
		.variant = strata_config_get(&s->config, "keyboard", "variant", NULL),
		.options = strata_config_get(&s->config, "keyboard", "options", NULL),
		.model = strata_config_get(&s->config, "keyboard", "model", NULL),
	};
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!km) {
		LOG(ERROR, "invalid keyboard layout in strata.conf, using the default");
		km = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	xkb_context_unref(ctx);
	return km;
}

static void keyboard_configure(struct server *s, struct wlr_keyboard *kb)
{
	struct xkb_keymap *km = make_keymap(s);
	if (km) {
		wlr_keyboard_set_keymap(kb, km);
		xkb_keymap_unref(km);
	}
	wlr_keyboard_set_repeat_info(kb,
		strata_parse_int(strata_config_get(&s->config, "keyboard", "repeat-rate", NULL), 30, 1, 100),
		strata_parse_int(strata_config_get(&s->config, "keyboard", "repeat-delay", NULL), 400, 100, 2000));
}

void input_apply_keyboard_config(struct server *s)
{
	struct keyboard *k;
	wl_list_for_each(k, &s->keyboards, link)
		keyboard_configure(s, k->wlr);
}

static void keyboard_modifiers(struct wl_listener *l, void *data)
{
	(void)data;
	struct keyboard *k = wl_container_of(l, k, modifiers);
	struct server *s = k->server;
	uint32_t mods = wlr_keyboard_get_modifiers(k->wlr);
	/* Releasing Alt ends Alt+Tab switching on the highlighted window. */
	if (s->switcher.active && !(mods & WLR_MODIFIER_ALT))
		switcher_finish(s, true);
	wlr_seat_set_keyboard(s->seat, k->wlr);
	wlr_seat_keyboard_notify_modifiers(s->seat, &k->wlr->modifiers);
}

static bool is_super(xkb_keysym_t sym)
{
	return sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R;
}

static bool handle_compositor_keys(struct server *s, struct keyboard *k, uint32_t keycode, bool pressed)
{
	const xkb_keysym_t *syms;
	uint32_t mods = wlr_keyboard_get_modifiers(k->wlr);
	struct xkb_state *st = k->wlr->xkb_state;

	/* Raw (level 0) symbols with all modifiers: "Super+Shift+1" matches
	 * even though Shift+1 produces "!" on a US layout. */
	xkb_layout_index_t layout = xkb_state_key_get_layout(st, keycode);
	int nraw = xkb_keymap_key_get_syms_by_level(k->wlr->keymap, keycode, layout, 0, &syms);

	if (!pressed) {
		for (int i = 0; i < nraw; i++)
			if (is_super(syms[i]) && s->super_tap_armed) {
				s->super_tap_armed = false;
				if (now_ms() - s->super_down_ms <= SUPER_TAP_MS)
					return bindings_handle(s, WLR_MODIFIER_LOGO, XKB_KEY_NoSymbol);
			}
		return false;
	}

	for (int i = 0; i < nraw; i++) {
		/* Ctrl+Alt+Fn: virtual terminals, always (also when locked). */
		if (syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12) {
			if (s->session)
				wlr_session_change_vt(s->session, syms[i] - XKB_KEY_XF86Switch_VT_1 + 1);
			return true;
		}
	}
	if (s->lock.locked)
		return false;

	bool super_only = false;
	for (int i = 0; i < nraw; i++)
		if (is_super(syms[i]))
			super_only = true;
	if (super_only) {
		s->super_tap_armed = (mods & ~WLR_MODIFIER_LOGO) == 0;
		s->super_down_ms = now_ms();
		return false;
	}
	s->super_tap_armed = false;

	if (s->switcher.active) {
		for (int i = 0; i < nraw; i++)
			if (syms[i] == XKB_KEY_Escape) {
				switcher_finish(s, false);
				return true;
			}
	}
	/* A keyboard-exclusive layer surface (the lens) gets every other key. */
	if (s->exclusive_layer)
		return false;

	for (int i = 0; i < nraw; i++)
		if (bindings_handle(s, mods, xkb_keysym_to_lower(syms[i])))
			return true;
	/* Translated symbols with consumed modifiers removed (e.g. Print, F11). */
	xkb_mod_mask_t consumed = xkb_state_key_get_consumed_mods2(st, keycode, XKB_CONSUMED_MODE_XKB);
	int n = xkb_state_key_get_syms(st, keycode, &syms);
	for (int i = 0; i < n; i++)
		if (bindings_handle(s, mods & ~consumed, xkb_keysym_to_lower(syms[i])))
			return true;
	return false;
}

static void keyboard_key(struct wl_listener *l, void *data)
{
	struct keyboard *k = wl_container_of(l, k, key);
	struct server *s = k->server;
	struct wlr_keyboard_key_event *ev = data;
	wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
	uint32_t keycode = ev->keycode + 8;
	bool handled = handle_compositor_keys(s, k, keycode, ev->state == WL_KEYBOARD_KEY_STATE_PRESSED);
	if (!handled) {
		wlr_seat_set_keyboard(s->seat, k->wlr);
		wlr_seat_keyboard_notify_key(s->seat, ev->time_msec, ev->keycode, ev->state);
	}
}

/* The seat always reports a keyboard. Keyboards come and go (USB, on-screen
 * and virtual keyboards); if the capability followed them, every client
 * would drop and re-create its wl_keyboard each time, and keys typed in that
 * gap would be lost. */
static void update_capabilities(struct server *s)
{
	wlr_seat_set_capabilities(s->seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
}

static void keyboard_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct keyboard *k = wl_container_of(l, k, destroy);
	struct server *s = k->server;
	wl_list_remove(&k->modifiers.link);
	wl_list_remove(&k->key.link);
	wl_list_remove(&k->destroy.link);
	wl_list_remove(&k->link);
	free(k);
	update_capabilities(s);
}

static void add_keyboard(struct server *s, struct wlr_keyboard *wkb)
{
	struct keyboard *k = calloc(1, sizeof *k);
	k->server = s;
	k->wlr = wkb;
	keyboard_configure(s, wkb);
	k->modifiers.notify = keyboard_modifiers;
	wl_signal_add(&wkb->events.modifiers, &k->modifiers);
	k->key.notify = keyboard_key;
	wl_signal_add(&wkb->events.key, &k->key);
	k->destroy.notify = keyboard_destroy;
	wl_signal_add(&wkb->base.events.destroy, &k->destroy);
	wlr_seat_set_keyboard(s->seat, wkb);
	wl_list_insert(&s->keyboards, &k->link);
	update_capabilities(s);
}

/* ---------------------------------------------------------------- pointer */

/* [appearance] cursor-size (24-96, Settings > Accessibility). Programs started
 * afterwards inherit XCURSOR_SIZE; the pointer over the desktop and over
 * clients using cursor-shape changes at once. */
void cursor_apply_config(struct server *s)
{
	int size = strata_parse_int(strata_config_get(&s->config, "appearance", "cursor-size", "24"), 24, 16, 96);
	char v[16];
	snprintf(v, sizeof v, "%d", size);
	setenv("XCURSOR_SIZE", v, 1);
	if (s->xcursor && s->cursor_size == size)
		return;
	struct wlr_xcursor_manager *old = s->xcursor;
	s->xcursor = wlr_xcursor_manager_create(getenv("XCURSOR_THEME"), size);
	s->cursor_size = size;
	if (old) {
		wlr_cursor_set_xcursor(s->cursor, s->xcursor, "default");
		wlr_xcursor_manager_destroy(old);
	}
}

static void configure_pointer(struct server *s, struct wlr_input_device *dev)
{
	if (!wlr_input_device_is_libinput(dev))
		return;
	struct libinput_device *li = wlr_libinput_get_device_handle(dev);
	if (libinput_device_config_tap_get_finger_count(li) > 0) {
		libinput_device_config_tap_set_enabled(li,
			strata_parse_bool(strata_config_get(&s->config, "pointer", "tap-to-click", NULL), true)
				? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
		libinput_device_config_dwt_set_enabled(li, LIBINPUT_CONFIG_DWT_ENABLED);
	}
	if (libinput_device_config_scroll_has_natural_scroll(li))
		libinput_device_config_scroll_set_natural_scroll_enabled(li,
			strata_parse_bool(strata_config_get(&s->config, "pointer", "natural-scroll", NULL), false));
	if (libinput_device_config_accel_is_available(li))
		libinput_device_config_accel_set_speed(li,
			strata_parse_double(strata_config_get(&s->config, "pointer", "accel", NULL), 0.0, -1.0, 1.0));
}

/* Pointer devices, so a reload can apply new speed/tap/scroll settings. */
struct pointer_dev {
	struct wl_list link;
	struct wlr_input_device *dev;
	struct wl_listener destroy;
};

static void pointer_dev_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct pointer_dev *p = wl_container_of(l, p, destroy);
	wl_list_remove(&p->destroy.link);
	wl_list_remove(&p->link);
	free(p);
}

void input_apply_pointer_config(struct server *s)
{
	struct pointer_dev *p;
	wl_list_for_each(p, &s->pointers, link)
		configure_pointer(s, p->dev);
}

static void new_input(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_input);
	struct wlr_input_device *dev = data;
	switch (dev->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		add_keyboard(s, wlr_keyboard_from_input_device(dev));
		break;
	case WLR_INPUT_DEVICE_POINTER:
	case WLR_INPUT_DEVICE_TOUCH: {
		configure_pointer(s, dev);
		wlr_cursor_attach_input_device(s->cursor, dev);
		struct pointer_dev *p = calloc(1, sizeof *p);
		p->dev = dev;
		p->destroy.notify = pointer_dev_destroy;
		wl_signal_add(&dev->events.destroy, &p->destroy);
		wl_list_insert(&s->pointers, &p->link);
		break;
	}
	default:
		break;
	}
	update_capabilities(s);
}

static void new_virtual_keyboard(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *vk = data;
	add_keyboard(s, &vk->keyboard);
}

void cursor_begin_grab(struct server *s, struct view *v, enum cursor_mode mode, uint32_t edges)
{
	if (!v || !v->floating || v->fullscreen)
		return;
	s->cursor_mode = mode;
	s->grab_view = v;
	s->grab_x = s->cursor->x;
	s->grab_y = s->cursor->y;
	s->grab_box = v->box;
	s->resize_edges = edges;
}

static void process_grab(struct server *s)
{
	struct view *v = s->grab_view;
	double dx = s->cursor->x - s->grab_x, dy = s->cursor->y - s->grab_y;
	struct wlr_box b = s->grab_box;
	if (s->cursor_mode == CURSOR_MOVE) {
		b.x += (int)dx;
		b.y += (int)dy;
	} else {
		int minw = 160, minh = 80;
		if (s->resize_edges & WLR_EDGE_LEFT) { b.x += (int)dx; b.width -= (int)dx; }
		if (s->resize_edges & WLR_EDGE_RIGHT) b.width += (int)dx;
		if (s->resize_edges & WLR_EDGE_TOP) { b.y += (int)dy; b.height -= (int)dy; }
		if (s->resize_edges & WLR_EDGE_BOTTOM) b.height += (int)dy;
		if (b.width < minw) b.width = minw;
		if (b.height < minh) b.height = minh;
	}
	v->float_box = b;
	view_set_box(v, b);
}

static void set_default_cursor(struct server *s)
{
	wlr_cursor_set_xcursor(s->cursor, s->xcursor, "default");
}

/* Deliver pointer focus to whatever is under the cursor. */
static void process_motion(struct server *s, uint32_t time)
{
	if (s->cursor_mode == CURSOR_MOVE || s->cursor_mode == CURSOR_RESIZE) {
		process_grab(s);
		return;
	}
	double sx, sy;
	struct wlr_surface *surface = NULL;
	enum ridge_part part;
	view_at(s, s->cursor->x, s->cursor->y, &surface, &sx, &sy, &part);
	if (!surface)
		set_default_cursor(s);
	if (surface) {
		wlr_seat_pointer_notify_enter(s->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(s->seat, time, sx, sy);
	} else {
		wlr_seat_pointer_clear_focus(s->seat);
	}
}

void cursor_refocus(struct server *s)
{
	process_motion(s, (uint32_t)now_ms());
}

static void cursor_motion(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_motion);
	struct wlr_pointer_motion_event *ev = data;
	wlr_cursor_move(s->cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
	wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
	process_motion(s, ev->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *ev = data;
	wlr_cursor_warp_absolute(s->cursor, &ev->pointer->base, ev->x, ev->y);
	wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
	process_motion(s, ev->time_msec);
}

static void ridge_click(struct server *s, struct view *v, enum ridge_part part, uint32_t button)
{
	if (button == 0x112 /* BTN_MIDDLE */) {
		v->impl->close(v);
		return;
	}
	switch (part) {
	case PART_BTN_CLOSE: v->impl->close(v); break;
	case PART_BTN_FLOAT: view_toggle_float(v); break;
	case PART_BTN_PAIR:
		if (s->levels[v->level].layout == LAYOUT_PAIR)
			layout_fill(s);
		else
			layout_pair(s, 0);
		break;
	case PART_TAG: action_run(s, "context", NULL); break;
	default: break;
	}
}

static void cursor_button(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_button);
	struct wlr_pointer_button_event *ev = data;
	wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
	s->super_tap_armed = false;

	if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (s->cursor_mode == CURSOR_RIDGE && s->grab_view) {
			double sx, sy;
			struct wlr_surface *surf;
			enum ridge_part part;
			struct view *v = view_at(s, s->cursor->x, s->cursor->y, &surf, &sx, &sy, &part);
			if (v == s->grab_view && part == s->grab_view->pressed)
				ridge_click(s, v, part, ev->button);
		}
		bool grabbing = s->cursor_mode != CURSOR_PASSTHROUGH;
		s->cursor_mode = CURSOR_PASSTHROUGH;
		s->grab_view = NULL;
		if (grabbing)
			return;
		wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button, ev->state);
		return;
	}

	double sx, sy;
	struct wlr_surface *surface;
	enum ridge_part part;
	struct view *v = view_at(s, s->cursor->x, s->cursor->y, &surface, &sx, &sy, &part);
	if (v && !s->lock.locked) {
		if (s->focused != v)
			view_focus(v);
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		uint32_t mods = kb ? wlr_keyboard_get_modifiers(kb) : 0;
		if ((mods & WLR_MODIFIER_LOGO) && v->floating) {
			/* Super+drag moves, Super+right-drag resizes (DESIGN.md §10.3). */
			cursor_begin_grab(s, v, ev->button == 0x111 /* BTN_RIGHT */ ? CURSOR_RESIZE : CURSOR_MOVE,
					  WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM);
			return;
		}
		if (part != PART_NONE) {
			uint32_t t = ev->time_msec;
			if (part == PART_RIDGE && ev->button == 0x110 /* BTN_LEFT */) {
				if (s->last_ridge_click_view == v && t - s->last_ridge_click_ms < DOUBLE_CLICK_MS) {
					view_toggle_float(v); /* double-click: FILL <-> float */
					s->last_ridge_click_view = NULL;
					return;
				}
				s->last_ridge_click_view = v;
				s->last_ridge_click_ms = t;
				if (v->floating) {
					cursor_begin_grab(s, v, CURSOR_MOVE, 0);
					return;
				}
			}
			s->cursor_mode = CURSOR_RIDGE;
			s->grab_view = v;
			v->pressed = part;
			return;
		}
	}
	wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button, ev->state);
}

static void cursor_axis(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_axis);
	struct wlr_pointer_axis_event *ev = data;
	wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
	wlr_seat_pointer_notify_axis(s->seat, ev->time_msec, ev->orientation, ev->delta,
				     ev->delta_discrete, ev->source, ev->relative_direction);
}

static void cursor_frame(struct wl_listener *l, void *data)
{
	(void)data;
	struct server *s = wl_container_of(l, s, cursor_frame);
	wlr_seat_pointer_notify_frame(s->seat);
}

static void request_cursor(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *ev = data;
	if (s->seat->pointer_state.focused_client == ev->seat_client)
		wlr_cursor_set_surface(s->cursor, ev->surface, ev->hotspot_x, ev->hotspot_y);
}

static void cursor_shape_request(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_shape_request);
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *ev = data;
	if (s->seat->pointer_state.focused_client == ev->seat_client)
		wlr_cursor_set_xcursor(s->cursor, s->xcursor, wlr_cursor_shape_v1_name(ev->shape));
}

static void request_set_selection(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, request_set_selection);
	struct wlr_seat_request_set_selection_event *ev = data;
	wlr_seat_set_selection(s->seat, ev->source, ev->serial);
}

static void request_set_primary_selection(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *ev = data;
	wlr_seat_set_primary_selection(s->seat, ev->source, ev->serial);
}

static void request_start_drag(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, request_start_drag);
	struct wlr_seat_request_start_drag_event *ev = data;
	if (wlr_seat_validate_pointer_grab_serial(s->seat, ev->origin, ev->serial))
		wlr_seat_start_pointer_drag(s->seat, ev->drag, ev->serial);
	else
		wlr_data_source_destroy(ev->drag->source);
}

struct drag_icon {
	struct wlr_scene_tree *tree;
	struct server *server;
	struct wl_listener destroy;
};

static void drag_icon_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct drag_icon *d = wl_container_of(l, d, destroy);
	wl_list_remove(&d->destroy.link);
	wlr_scene_node_destroy(&d->tree->node);
	free(d);
}

static void start_drag(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, start_drag);
	struct wlr_drag *drag = data;
	if (!drag->icon)
		return;
	struct drag_icon *d = calloc(1, sizeof *d);
	d->server = s;
	d->tree = wlr_scene_subsurface_tree_create(s->trees.drag, drag->icon->surface);
	d->destroy.notify = drag_icon_destroy;
	wl_signal_add(&drag->icon->events.destroy, &d->destroy);
}

void input_init(struct server *s)
{
	s->seat = wlr_seat_create(s->display, "seat0");
	s->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(s->cursor, s->layout);
	cursor_apply_config(s);

	s->new_input.notify = new_input;
	wl_signal_add(&s->backend->events.new_input, &s->new_input);
	s->cursor_motion.notify = cursor_motion;
	wl_signal_add(&s->cursor->events.motion, &s->cursor_motion);
	s->cursor_motion_absolute.notify = cursor_motion_absolute;
	wl_signal_add(&s->cursor->events.motion_absolute, &s->cursor_motion_absolute);
	s->cursor_button.notify = cursor_button;
	wl_signal_add(&s->cursor->events.button, &s->cursor_button);
	s->cursor_axis.notify = cursor_axis;
	wl_signal_add(&s->cursor->events.axis, &s->cursor_axis);
	s->cursor_frame.notify = cursor_frame;
	wl_signal_add(&s->cursor->events.frame, &s->cursor_frame);

	s->request_cursor.notify = request_cursor;
	wl_signal_add(&s->seat->events.request_set_cursor, &s->request_cursor);
	s->request_set_selection.notify = request_set_selection;
	wl_signal_add(&s->seat->events.request_set_selection, &s->request_set_selection);
	s->request_set_primary_selection.notify = request_set_primary_selection;
	wl_signal_add(&s->seat->events.request_set_primary_selection, &s->request_set_primary_selection);
	s->request_start_drag.notify = request_start_drag;
	wl_signal_add(&s->seat->events.request_start_drag, &s->request_start_drag);
	s->start_drag.notify = start_drag;
	wl_signal_add(&s->seat->events.start_drag, &s->start_drag);

	struct wlr_cursor_shape_manager_v1 *shapes = wlr_cursor_shape_manager_v1_create(s->display, 1);
	s->cursor_shape_request.notify = cursor_shape_request;
	wl_signal_add(&shapes->events.request_set_shape, &s->cursor_shape_request);

	struct wlr_virtual_keyboard_manager_v1 *vkm = wlr_virtual_keyboard_manager_v1_create(s->display);
	s->new_virtual_keyboard.notify = new_virtual_keyboard;
	wl_signal_add(&vkm->events.new_virtual_keyboard, &s->new_virtual_keyboard);
}
