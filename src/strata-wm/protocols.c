// SPDX-License-Identifier: GPL-3.0-or-later
/* Standard protocols that need little or no policy (ARCHITECTURE.md §6.3). */
#include <stdlib.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_export_dmabuf_v1.h>

#include "server.h"

struct inhibitor {
	struct server *server;
	struct wl_listener destroy;
};

static void inhibitor_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct inhibitor *in = wl_container_of(l, in, destroy);
	struct server *s = in->server;
	s->idle_inhibitors--;
	wlr_idle_notifier_v1_set_inhibited(s->idle_notifier, s->idle_inhibitors > 0);
	wl_list_remove(&in->destroy.link);
	free(in);
}

/* Video players and presentations keep the screen awake. */
static void new_idle_inhibitor(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_idle_inhibitor);
	struct wlr_idle_inhibitor_v1 *inh = data;
	struct inhibitor *in = calloc(1, sizeof *in);
	in->server = s;
	in->destroy.notify = inhibitor_destroy;
	wl_signal_add(&inh->events.destroy, &in->destroy);
	s->idle_inhibitors++;
	wlr_idle_notifier_v1_set_inhibited(s->idle_notifier, true);
}

/* xdg-activation: a program asks to bring a window forward (e.g. opening a
 * link in a running browser). Allowed on the level on screen only. */
static void activation_request(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, activation_request);
	const struct wlr_xdg_activation_v1_request_activate_event *ev = data;
	struct view *v = view_from_surface(s, ev->surface);
	if (v)
		view_request_activate(v);
}

void protocols_init(struct server *s)
{
	wlr_presentation_create(s->display, s->backend);
	wlr_viewporter_create(s->display);
	wlr_fractional_scale_manager_v1_create(s->display, 1);
	wlr_single_pixel_buffer_manager_v1_create(s->display);
	wlr_screencopy_manager_v1_create(s->display);
	wlr_export_dmabuf_manager_v1_create(s->display);
	wlr_data_control_manager_v1_create(s->display);
	wlr_primary_selection_v1_device_manager_create(s->display);
	wlr_relative_pointer_manager_v1_create(s->display);
	wlr_pointer_gestures_v1_create(s->display);

	s->idle_notifier = wlr_idle_notifier_v1_create(s->display);
	struct wlr_idle_inhibit_manager_v1 *inhibit = wlr_idle_inhibit_v1_create(s->display);
	s->new_idle_inhibitor.notify = new_idle_inhibitor;
	wl_signal_add(&inhibit->events.new_inhibitor, &s->new_idle_inhibitor);

	struct wlr_xdg_activation_v1 *act = wlr_xdg_activation_v1_create(s->display);
	s->activation_request.notify = activation_request;
	wl_signal_add(&act->events.request_activate, &s->activation_request);
}
