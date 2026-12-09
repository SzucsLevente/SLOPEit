// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef STRATA_SHELL_H
#define STRATA_SHELL_H

#include <fcft/fcft.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/sysmacros.h>
#include <sys/types.h>

#include "draw.h"
#include "strata.h"
#include "strata-shell-v1-client-protocol.h"
#include "ui.h"

#define MAX_LEVELS 9
#define MAX_WINDOWS 96
#define LENS_MAX_ROWS 64

/* ------------------------------------------------------------ data model */

struct sh_level {
	int index; /* 1-based */
	char name[48];
	int windows;
	uint32_t flags;
};

struct sh_window {
	uint32_t id;
	int level, position;
	char app_id[64];
	char title[160];
	uint32_t flags;
};

struct note {
	uint32_t id;
	char app[64];
	char summary[160];
	char body[512];
	char icon[112];         /* icon-cache name, or empty */
	char actions[8][2][64]; /* key, label */
	/* Shell-internal notifications handle their own actions instead of
	 * emitting ActionInvoked on D-Bus. */
	void (*local_cb)(const char *action, const char *arg);
	char local_arg[64];
	int nactions;
	int urgency;            /* 0 low, 1 normal, 2 critical */
	int64_t time;           /* monotonic us when received */
	int64_t wall;           /* real time, seconds */
	struct sui_surface *toast;
	guint timer;
	bool transient;
};

enum row_kind {
	ROW_APP, ROW_WINDOW, ROW_FILE, ROW_DIR, ROW_SETTING, ROW_COMMAND, ROW_CALC, ROW_WEB,
	ROW_CLIP, ROW_PROC, ROW_SESSION, ROW_SHOT, ROW_DISPLAY, ROW_ACTION, ROW_CATEGORY, ROW_NOTICE,
};

struct lens_row {
	enum row_kind kind;
	char tag[8];
	char text[160];
	char sub[160];
	char hint[24];
	char arg[1024];
	double score;
};

enum lens_scope {
	SCOPE_ALL, SCOPE_APPS, SCOPE_WINDOWS, SCOPE_FILES, SCOPE_SETTINGS, SCOPE_COMMAND, SCOPE_CALC,
	SCOPE_CLIP, SCOPE_PROC, SCOPE_SESSION, SCOPE_SHOT, SCOPE_DISPLAY, SCOPE_COUNT,
};

struct app_entry {
	char id[128];
	char name[96];
	char generic[96];
	char comment[160];
	char keywords[256];
	char categories[160];
	char exec[512];
	char icon[112];
	bool terminal;
};

#define MAX_DRIVES 8
struct drive {
	char name[32];          /* kernel name: sdb1 */
	char label[96];
	char size[24];
	char mount[256];        /* empty when not mounted */
	dev_t disk;             /* whole disk, to eject all its partitions */
	bool busy;              /* mount or eject in progress */
};

struct shell {
	GMainLoop *loop;
	struct sui_app *app;
	struct strata_config cfg;
	struct strata_theme theme;
	struct strata_shell_manager_v1 *mgr;
	GDBusConnection *session_bus, *system_bus;

	/* compositor state (last complete batch) and the batch being received */
	struct sh_level levels[MAX_LEVELS], pend_levels[MAX_LEVELS];
	int nlevels, pend_nlevels;
	struct sh_window windows[MAX_WINDOWS], pend_windows[MAX_WINDOWS];
	int nwindows, pend_nwindows;
	int tier;
	char tier_reason[200];
	int current_level;      /* 1-based */
	uint32_t focused_id;

	/* surfaces */
	struct sui_output *primary;
	struct sui_surface *spine, *context, *system, *lens_s, *help, *firstrun;
	bool compact;
	int out_w, out_h;      /* primary output, logical */

	/* context stratum */
	struct {
		bool switching;
		uint32_t selected_id;
		int sel;          /* selectable row index */
		bool renaming;
		char rename[48];
	} ctx;

	/* system stratum */
	int sys_sel;

	/* lens */
	struct {
		char query[256];
		size_t cursor;
		enum lens_scope scope;
		struct lens_row rows[LENS_MAX_ROWS];
		int nrows, sel, first;
		double open_t;     /* 0..1 opening animation */
		uint32_t anim_start;
		struct lens_row files[32];  /* async file-search results */
		int nfiles;
		GPid locate_pid;
		guint locate_timer;
		GIOChannel *locate_io;
		char locate_buf[16384];
		size_t locate_len;
	} lens;

	/* providers */
	struct app_entry *apps;
	int napps;
	char clip[20][1024];
	int nclip;
	struct {
		bool present;
		int percent;
		bool charging, full;
		int minutes;
		char path[256];
	} battery;
	struct {
		int state;          /* 0 unknown (hidden), 1 offline, 2 limited, 3 online */
		bool wifi, wired, wifi_powered, have_wifi;
		int strength;       /* 0..100 */
		char name[96];
		struct {
			char path[160];
			char name[96];
			int strength;
			bool secured, connected, favorite;
		} aps[12];
		int naps;
	} net;
	struct {
		bool present;
		int volume;         /* percent */
		bool muted;
	} sound;
	struct {
		bool present;
		int value, max;
		char name[64];
	} backlight;
	struct drive drives[MAX_DRIVES];
	int ndrives;
	struct {
		bool present;       /* BlueZ running with an adapter */
		bool powered;
		int connected;
		char adapter[96];
		char device[96];    /* name of the first connected device */
	} bt;
	char sticky[64];         /* "latched;locked" from strata-wm, empty = sticky keys off */
	bool dnd;
	struct {
		int what;           /* 0 none, 1 volume, 2 brightness */
		guint timer;
	} osd;

	/* notifications */
	GList *notes;           /* struct note *, newest first */
	uint32_t next_note_id;
	int unread;
	guint notify_owner;

	/* misc */
	guint clock_timer;
	int frecency_dirty;
	GHashTable *frecency;   /* key "kind:arg" -> struct frec * */
	struct ext_idle_notifier_v1 *idle_notifier;
	struct ext_idle_notification_v1 *idle;
	int lock_after_min;
	int teach;             /* first-run: Spine area to highlight (1 lens, 2 strata, 3 levels) */
};

extern struct shell *shell;

/* main.c */
void shell_action(const char *action, const char *arg);
void shell_exec(const char *command);
void shell_close_strata(void);
struct sh_window *shell_window(uint32_t id);
int scaled(const struct sd_canvas *c, double logical);
struct fcft_font *font_ui(const struct sd_canvas *c);
struct fcft_font *font_label(const struct sd_canvas *c);
struct fcft_font *font_lens(const struct sd_canvas *c);
struct fcft_font *font_big(const struct sd_canvas *c, int px);
uint32_t col(enum strata_color_role r);
uint32_t col_alpha(enum strata_color_role r, double a);
void draw_section(struct sd_canvas *c, int x, int y, int w, const char *label, const char *right);
void draw_row_select(struct sd_canvas *c, int x, int y, int w, int h);
int wrap_text(struct fcft_font *f, const char *text, int maxw, char lines[][256], int maxlines);
void state_dir(char *out, size_t n);

/* spine.c */
void spine_create(void);
void spine_update(void);
void spine_osd(int what);
bool spine_anchor(const char *what, int *y0, int *y1);

/* panels.c */
void context_toggle(bool switching);
void context_close(void);
void context_update(void);
void system_toggle(int section);
void system_close(void);
void system_update(void);

/* lens.c */
void lens_open(enum lens_scope scope, const char *query);
void lens_close(void);
bool lens_is_open(void);
void lens_refresh(void);
void lens_files_ready(void);

/* providers.c */
void apps_load(void);
void lens_collect(const char *q, enum lens_scope scope, struct lens_row *rows, int *n, int max);
void frecency_load(void);
void frecency_bump(enum row_kind kind, const char *arg);
double frecency_score(enum row_kind kind, const char *arg);
void clipboard_start(void);
void locate_start(const char *q);
void recent_files(struct lens_row *rows, int *n, int max);
const char *scope_name(enum lens_scope s);

/* math.c */
bool calc_eval(const char *expr, char *out, size_t outlen, char *alt, size_t altlen);

/* icons.c: application icons from strata-iconcache's file */
#define ICON_PX 18 /* logical size of an icon in a lens row or a toast */
void icons_refresh(int px);
bool icons_has(const char *name);
bool icons_draw(struct sd_canvas *c, const char *name, int x, int y, int size);
const char *icons_for_app(const char *id);
void icons_finish(void);

/* drives.c */
void drives_init(void);
void drives_scan(bool notify_new);
void drives_open(const char *name);
void drives_eject(const char *name);

/* notify.c */
void notify_init(void);
void notify_dismiss(uint32_t id, int reason);
void notify_clear_all(void);
void notify_invoke(uint32_t id, const char *action);
void notify_local(const char *app, const char *summary, const char *body, int urgency);
void notify_local_full(const char *app, const char *icon, const char *summary, const char *body,
		       const char *const *actions, void (*cb)(const char *action, const char *arg), const char *arg);
void notify_set_dnd(bool on);

/* system.c */
void system_providers_init(void);
void battery_refresh(void);
void sound_refresh(void);
void sound_change(int delta, bool toggle_mute);
void brightness_change(int delta_percent);
void network_wifi_power(bool on);
void network_connect(const char *path);
void power_action(const char *what);
void bluetooth_power(bool on);
void nightlight_apply(void);
void nightlight_stop(void);
void clock_start(void);
void clock_text(char *hh, char *mm, char *date, size_t n);

/* overlay.c */
void help_toggle(void);
void firstrun_maybe_show(void);
void idle_init(void);
void idle_rearm(void);

#endif
