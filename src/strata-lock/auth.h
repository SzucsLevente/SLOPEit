// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The authentication screen shared by strata-lock (session lock) and
 * strata-greet (greetd login): clock, date, one input field that looks like
 * the lens, a status line, an optional user list and power buttons
 * (DESIGN.md §3.11, §12).
 */
#ifndef STRATA_AUTH_H
#define STRATA_AUTH_H

#include <gio/gio.h>
#include <stdbool.h>

#include "strata.h"
#include "ui.h"

#define AUTH_MAX_USERS 32

struct auth_user {
	char name[64], real[128];
};

struct auth {
	struct sui_app *app;
	GMainLoop *loop;
	struct strata_config cfg;
	struct strata_theme theme;
	GDBusConnection *system_bus;

	/* who */
	char user[64], real[128];
	struct auth_user users[AUTH_MAX_USERS];
	int nusers, sel;           /* greeter: user list, selected index */
	bool show_users;

	/* the field */
	char text[256];            /* mlock'ed with the struct */
	size_t len;
	bool secret;               /* show dots */
	char prompt[128];          /* placeholder, e.g. "password" */
	bool busy;                 /* checking: input ignored */
	bool failed;               /* last attempt was wrong: red outline */
	char message[256];
	int failures;
	int focus;                 /* 0 field, 1 sleep, 2 restart, 3 shut down */

	/* status line */
	char net[96];
	int battery;               /* -1 none */

	/* callbacks set by the program */
	void (*submit)(struct auth *a);       /* Enter in the field */
	void (*user_changed)(struct auth *a); /* greeter: another user selected */
};

extern const struct sui_surface_impl auth_surface_impl;

/* Theme, config, system bus, status readouts and the minute clock. */
bool auth_init(struct auth *a, GMainLoop *loop);
void auth_finish(struct auth *a);
void auth_redraw(struct auth *a);
/* Wipe the typed text (memory too). */
void auth_clear(struct auth *a);
/* Show MESSAGE; FAILED marks the field red. */
void auth_message(struct auth *a, const char *message, bool failed);

#endif
