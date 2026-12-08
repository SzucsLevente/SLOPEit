// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-lock: the session lock (ext-session-lock-v1). The compositor keeps
 * the screen locked and black if this process dies and starts it again, so
 * a crash here never unlocks anything (DESIGN.md §3.11).
 *
 * PAM runs on a worker thread: pam_unix sleeps about two seconds after a
 * wrong password, and the clock and the caps-lock hint must not freeze.
 */
#define _GNU_SOURCE
#include <pwd.h>
#include <security/pam_appl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "auth.h"

static struct auth auth;
static bool locked, unlocked;

struct job {
	char user[64];
	char password[256];
	int result;           /* PAM_SUCCESS or an error */
	char message[256];    /* a PAM error/info text, if any */
};

static int conversation(int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
	struct job *job = data;
	struct pam_response *r = calloc((size_t)n, sizeof *r);
	if (!r)
		return PAM_BUF_ERR;
	for (int i = 0; i < n; i++) {
		switch (msg[i]->msg_style) {
		case PAM_PROMPT_ECHO_OFF:
		case PAM_PROMPT_ECHO_ON:
			r[i].resp = strdup(job->password);
			if (!r[i].resp)
				goto fail;
			break;
		case PAM_ERROR_MSG:
		case PAM_TEXT_INFO:
			if (msg[i]->msg)
				g_strlcpy(job->message, msg[i]->msg, sizeof job->message);
			break;
		}
	}
	*resp = r;
	return PAM_SUCCESS;
fail:
	for (int i = 0; i < n; i++)
		if (r[i].resp) {
			explicit_bzero(r[i].resp, strlen(r[i].resp));
			free(r[i].resp);
		}
	free(r);
	return PAM_CONV_ERR;
}

static gboolean job_done(gpointer data)
{
	struct job *job = data;
	auth.busy = false;
	if (job->result == PAM_SUCCESS) {
		unlocked = true;
		sui_unlock(auth.app);
		g_main_loop_quit(auth.loop);
	} else {
		auth.failures++;
		char m[256];
		if (job->result == PAM_MAXTRIES || job->result == PAM_PERM_DENIED)
			snprintf(m, sizeof m, "%s", job->message[0] ? job->message : "Too many attempts: wait a moment");
		else if (auth.failures > 1)
			snprintf(m, sizeof m, "Wrong password (%d attempts)", auth.failures);
		else
			snprintf(m, sizeof m, "Wrong password");
		auth_message(&auth, m, true);
	}
	explicit_bzero(job, sizeof *job);
	munlock(job, sizeof *job);
	free(job);
	return G_SOURCE_REMOVE;
}

static gpointer job_run(gpointer data)
{
	struct job *job = data;
	/* For tests only: another PAM service (the default checks the real
	 * password with pam_unix via common-auth). */
	const char *service = getenv("STRATA_LOCK_PAM_SERVICE");
	struct pam_conv conv = { conversation, job };
	pam_handle_t *h = NULL;
	int r = pam_start(service && *service ? service : "strata-lock", job->user, &conv, &h);
	if (r == PAM_SUCCESS)
		r = pam_authenticate(h, 0);
	if (r == PAM_SUCCESS)
		r = pam_acct_mgmt(h, 0);
	if (r == PAM_SUCCESS)
		pam_setcred(h, PAM_REFRESH_CRED); /* renew Kerberos tickets and the like */
	if (h)
		pam_end(h, r);
	job->result = r;
	g_idle_add(job_done, job);
	return NULL;
}

static void submit(struct auth *a)
{
	if (a->len == 0)
		return;
	struct job *job = calloc(1, sizeof *job);
	if (!job)
		return;
	mlock(job, sizeof *job);
	g_strlcpy(job->user, a->user, sizeof job->user);
	memcpy(job->password, a->text, a->len < sizeof job->password - 1 ? a->len : sizeof job->password - 1);
	auth_clear(a);
	a->busy = true;
	a->message[0] = '\0';
	a->failed = false;
	auth_redraw(a);
	GThread *t = g_thread_try_new("pam", job_run, job, NULL);
	if (t)
		g_thread_unref(t);
	else {
		job->result = PAM_SYSTEM_ERR;
		job_done(job);
	}
}

static void on_locked(void *data)
{
	(void)data;
	locked = true;
}

static void on_finished(void *data)
{
	(void)data;
	/* The compositor refused (another lock client) or ended the lock. */
	if (!locked)
		fprintf(stderr, "strata-lock: the compositor did not grant the lock\n");
	g_main_loop_quit(auth.loop);
}

int main(int argc, char **argv)
{
	if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		printf("Usage: strata-lock\nLocks the session until the user's password is entered.\n");
		return 0;
	}
	GMainLoop *loop = g_main_loop_new(NULL, FALSE);
	struct passwd *pw = getpwuid(getuid());
	if (!pw) {
		fprintf(stderr, "strata-lock: unknown user\n");
		return 1;
	}
	g_strlcpy(auth.user, pw->pw_name, sizeof auth.user);
	if (pw->pw_gecos && *pw->pw_gecos) {
		g_strlcpy(auth.real, pw->pw_gecos, sizeof auth.real);
		auth.real[strcspn(auth.real, ",")] = '\0';
	}
	if (!auth_init(&auth, loop))
		return 1;
	auth.submit = submit;
	if (!sui_lock(auth.app, &auth_surface_impl, &auth, on_locked, on_finished)) {
		fprintf(stderr, "strata-lock: the compositor has no ext-session-lock-v1\n");
		auth_finish(&auth);
		return 1;
	}
	g_main_loop_run(loop);
	auth_finish(&auth);
	g_main_loop_unref(loop);
	return unlocked ? 0 : 1;
}
