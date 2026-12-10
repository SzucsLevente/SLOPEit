// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-settings: one window, fifteen numbered pages (DESIGN.md §3.9-3.10).
 * Every page has the same shape: section label in mono caps, a 1 px line,
 * rows of "label ............ control" with controls right-aligned.
 *
 * Per-user settings go to ~/.config/strata/strata.conf (the compositor and
 * the shell follow it); system settings go through strata-admin (pkexec) or
 * the system's own D-Bus services (ConnMan, BlueZ, logind, timedated,
 * hostnamed), each of which asks polkit.
 */
#ifndef STRATA_SETTINGS_H
#define STRATA_SETTINGS_H

#include <gtk/gtk.h>

#include "strata.h"

struct page {
	const char *id;
	const char *title;     /* "NETWORK" */
	const char *keywords;
	GtkWidget *(*build)(void);
	void (*shown)(void);   /* each time the page is shown: refresh live data */
	void (*hidden)(void);  /* leaving the page (stop scans) */
	GtkWidget *widget;
	GtkWidget *side_row;
};

struct settings {
	GtkApplication *gapp;
	GtkWindow *win;
	GtkStack *stack;
	GtkListBox *side;
	GtkWidget *search;
	GtkWidget *results;    /* GtkListBox of search hits */
	GtkWidget *toast;      /* GtkRevealer at the bottom */
	GtkWidget *toast_label;
	guint toast_timer;
	struct strata_config cfg;
	struct strata_theme theme;
	GDBusConnection *system_bus, *session_bus;
	char *connect_path;    /* --connect: a ConnMan service to join */
	int current;
	char digits[3];        /* "0" "6" typed outside a field: jump to page 6 */
	gint64 digit_time;
};

extern struct settings S;
extern struct page pages[];
extern const int npages;

/* --- layout (common.c) --- */
GtkWidget *page_new(const char *title, const char *subtitle);   /* returns the column rows go into */
GtkWidget *section_new(GtkWidget *page, const char *title);      /* returns the section's row box */
GtkWidget *row_new(GtkWidget *section, const char *label, const char *sub, GtkWidget *control);
void row_set_sub(GtkWidget *row, const char *sub);
GtkWidget *row_switch(GtkWidget *section, const char *label, const char *sub, gboolean on,
		      gboolean (*changed)(GtkSwitch *, gboolean, gpointer), gpointer data);
GtkWidget *row_combo(GtkWidget *section, const char *label, const char *sub, const char *const *ids,
		     const char *const *labels, const char *active, void (*changed)(GtkComboBox *, gpointer),
		     gpointer data);
GtkWidget *row_scale(GtkWidget *section, const char *label, const char *sub, double min, double max, double step,
		     double value, void (*changed)(GtkRange *, gpointer), gpointer data);
GtkWidget *row_button(GtkWidget *section, const char *label, const char *sub, const char *button,
		      void (*clicked)(GtkButton *, gpointer), gpointer data);
GtkWidget *row_value(GtkWidget *section, const char *label, const char *value);
GtkWidget *note_new(GtkWidget *section, const char *text);
GtkWidget *segmented_new(const char *const *ids, const char *const *labels, const char *active,
			 void (*changed)(const char *id, gpointer), gpointer data);
void segmented_set(GtkWidget *seg, const char *id);
void box_clear(GtkWidget *box);
/* Register a row so the search field finds it (rows built by the helpers are registered). */
void search_add(const char *label, const char *keywords, GtkWidget *row);
const char *current_page_id(void);

/* --- feedback --- */
void toast(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
gboolean confirm(const char *title, const char *text, const char *yes);
/* A simple form dialog: returns TRUE on OK; entries[i] filled with g_strdup'ed text. */
gboolean form_dialog(const char *title, const char *text, const char *ok, int n, const char *const *labels,
		     const gboolean *secret, const char *const *initial, char **values);

/* --- configuration --- */
enum { CONF_RELOAD = 1, CONF_THEME = 2 };
const char *conf_get(const char *section, const char *key, const char *fallback);
void conf_set(const char *section, const char *key, const char *value, unsigned flags);

/* --- programs --- */
/* Run ARGV (in PATH) and return its stdout, or NULL (sync; short commands only). */
char *run_capture(const char *const *argv, int *status);
/* Run strata-admin VERB ARGS... as root through pkexec. STDIN_TEXT (a password)
 * is written to its standard input. LOG, if given, receives the output as it
 * comes. DONE gets the exit status (126/127: refused or cancelled). */
typedef void (*admin_done)(int status, const char *output, gpointer data);
void admin_run(const char *const *args, const char *stdin_text, GtkTextBuffer *log, admin_done done, gpointer data);
gboolean program_exists(const char *name);
char *last_line(const char *out);
/* A GtkSwitch "state-set" handler body: run strata-admin ARGS; the switch
 * moves only when that succeeds (it snaps back when refused). */
void admin_switch(GtkSwitch *sw, gboolean state, const char *const *args, const char *done_msg);
/* Re-read the theme (after a theme change) and re-colour this window. */
void settings_reload_theme(void);
/* True while a switch is being set from code (handlers skip). */
gboolean switch_setting(GtkSwitch *sw);
void switch_set_quiet(GtkWidget *sw, gboolean on);
void spawn_detached(const char *const *argv);

/* --- pages --- */
GtkWidget *page_network(void);      void network_shown(void);      void network_hidden(void);
GtkWidget *page_bluetooth(void);    void bluetooth_shown(void);    void bluetooth_hidden(void);
GtkWidget *page_display(void);      void display_shown(void);
GtkWidget *page_sound(void);        void sound_shown(void);
GtkWidget *page_appearance(void);   void appearance_shown(void);
GtkWidget *page_performance(void);  void performance_shown(void);
GtkWidget *page_input(void);        void input_shown(void);
GtkWidget *page_access(void);       void access_shown(void);
GtkWidget *page_power(void);        void power_shown(void);
GtkWidget *page_printers(void);     void printers_shown(void);
GtkWidget *page_users(void);        void users_shown(void);
GtkWidget *page_updates(void);      void updates_shown(void);
GtkWidget *page_software(void);     void software_shown(void);
GtkWidget *page_datetime(void);     void datetime_shown(void);
GtkWidget *page_about(void);        void about_shown(void);

/* Install packages from software.list with progress in a dialog (software.c). */
void install_packages(const char *title, const char *const *packages, void (*done)(gboolean ok, gpointer), gpointer data);
/* ConnMan agent (network.c): registered while Settings runs. */
void network_agent_register(void);
void network_agent_unregister(void);

#endif
