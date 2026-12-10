// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * strata-prefetch — boot read-ahead for spinning hard disks.
 *
 * learn   Watch every file opened on the root filesystem (fanotify) until the
 *         boot-complete marker appears, then store the list sorted by the
 *         physical disk position of each file (FIEMAP).
 * replay  Read the stored list and issue readahead(2) in that order, so the
 *         disk does one long sweep instead of thousands of random seeks.
 * auto    learn if there is no list or a relearn stamp exists, else replay.
 * print   Show the stored list (debugging).
 *
 * The list format is one line per file: "<physical-key> <size> <path>".
 * Lines starting with '#' are comments. The physical key is the byte offset of
 * the file's first extent on the device, or (inode << 20) when the filesystem
 * cannot report extents, which still groups files by ext4 block group.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fanotify.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_LIST   "/var/lib/strata-prefetch/boot.list"
#define DEFAULT_STAMP  "/var/lib/strata-prefetch/relearn"
#define DEFAULT_READY  "/run/strata/boot-complete"
#define DEFAULT_TIMEOUT_S 120
#define MAX_FILES       20000
#define MAX_FILE_BYTES  (32ull << 20)   /* never prefetch more than 32 MiB of one file */
#define MAX_TOTAL_BYTES (768ull << 20)  /* hard cap; further capped by MemAvailable/2 */
#define LIST_MAGIC "# strata-prefetch list v1"

struct entry {
	uint64_t key;
	uint64_t size;
	dev_t dev;
	ino_t ino;
	char *path;
};

static struct {
	const char *list;
	const char *stamp;
	const char *ready;
	int timeout_s;
	bool force;
	bool verbose;
} opt = {
	.list = DEFAULT_LIST,
	.stamp = DEFAULT_STAMP,
	.ready = DEFAULT_READY,
	.timeout_s = DEFAULT_TIMEOUT_S,
};

static void msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void msg(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("strata-prefetch: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static void vmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vmsg(const char *fmt, ...)
{
	if (!opt.verbose)
		return;
	va_list ap;
	va_start(ap, fmt);
	fputs("strata-prefetch: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void *xrealloc(void *p, size_t n)
{
	void *r = realloc(p, n);
	if (!r) {
		msg("out of memory");
		exit(1);
	}
	return r;
}

/* ------------------------------------------------------------------------- */
/* Device helpers                                                            */
/* ------------------------------------------------------------------------- */

/* Returns 1 rotational, 0 non-rotational, -1 not a block device (overlay, tmpfs). */
static int root_rotational(dev_t *root_dev)
{
	struct stat st;
	if (stat("/", &st) < 0)
		return -1;
	*root_dev = st.st_dev;
	if (major(st.st_dev) == 0)
		return -1;

	/* A whole disk has queue/ itself; a partition's queue/ is in its parent. */
	char path[2][96];
	snprintf(path[0], sizeof path[0], "/sys/dev/block/%u:%u/queue/rotational",
		 major(st.st_dev), minor(st.st_dev));
	snprintf(path[1], sizeof path[1], "/sys/dev/block/%u:%u/../queue/rotational",
		 major(st.st_dev), minor(st.st_dev));
	for (size_t i = 0; i < 2; i++) {
		FILE *f = fopen(path[i], "re");
		if (!f)
			continue;
		int v = fgetc(f);
		fclose(f);
		if (v == '0')
			return 0;
		if (v == '1')
			return 1;
	}
	return 1; /* unknown (e.g. some device-mapper stacks): assume a disk; harmless on SSD */
}

static uint64_t mem_available_bytes(void)
{
	FILE *f = fopen("/proc/meminfo", "re");
	if (!f)
		return 0;
	char line[256];
	unsigned long long kb = 0;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1)
			break;
	fclose(f);
	return (uint64_t)kb * 1024u;
}

/* Physical position of the first extent, or an inode-based fallback key. */
static uint64_t physical_key(int fd, const struct stat *st)
{
	union {
		struct fiemap fm;
		char buf[sizeof(struct fiemap) + sizeof(struct fiemap_extent)];
	} u;
	memset(&u, 0, sizeof u);
	u.fm.fm_start = 0;
	u.fm.fm_length = FIEMAP_MAX_OFFSET;
	u.fm.fm_flags = FIEMAP_FLAG_SYNC;
	u.fm.fm_extent_count = 1;
	if (ioctl(fd, FS_IOC_FIEMAP, &u.fm) == 0 && u.fm.fm_mapped_extents > 0 &&
	    !(u.fm.fm_extents[0].fe_flags & FIEMAP_EXTENT_UNKNOWN))
		return u.fm.fm_extents[0].fe_physical;
	return (uint64_t)st->st_ino << 20;
}

static bool path_is_excluded(const char *p)
{
	static const char *const prefixes[] = {
		"/proc/", "/sys/", "/dev/", "/run/", "/tmp/", "/var/tmp/",
		"/var/log/", "/var/cache/apt/", "/var/lib/strata-prefetch/",
	};
	for (size_t i = 0; i < sizeof prefixes / sizeof prefixes[0]; i++)
		if (strncmp(p, prefixes[i], strlen(prefixes[i])) == 0)
			return true;
	size_t n = strlen(p);
	static const char deleted[] = " (deleted)";
	if (n >= sizeof deleted - 1 && strcmp(p + n - (sizeof deleted - 1), deleted) == 0)
		return true;
	return strchr(p, '\n') != NULL; /* cannot be stored in a line-based list */
}

/* ------------------------------------------------------------------------- */
/* (dev, ino) hash set for de-duplication during learn                       */
/* ------------------------------------------------------------------------- */

struct set {
	struct { dev_t dev; ino_t ino; bool used; } *slot;
	size_t cap, len;
};

static uint64_t mix(uint64_t x)
{
	x ^= x >> 33; x *= 0xff51afd7ed558ccdULL;
	x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL;
	return x ^ (x >> 33);
}

static bool set_add(struct set *s, dev_t dev, ino_t ino)
{
	if ((s->len + 1) * 2 > s->cap) {
		struct set n = { .cap = s->cap ? s->cap * 2 : 4096 };
		n.slot = calloc(n.cap, sizeof *n.slot);
		if (!n.slot) {
			msg("out of memory");
			exit(1);
		}
		for (size_t i = 0; i < s->cap; i++)
			if (s->slot[i].used)
				set_add(&n, s->slot[i].dev, s->slot[i].ino);
		free(s->slot);
		*s = n;
	}
	size_t i = mix((uint64_t)dev * 31u + (uint64_t)ino) & (s->cap - 1);
	while (s->slot[i].used) {
		if (s->slot[i].dev == dev && s->slot[i].ino == ino)
			return false;
		i = (i + 1) & (s->cap - 1);
	}
	s->slot[i].dev = dev;
	s->slot[i].ino = ino;
	s->slot[i].used = true;
	s->len++;
	return true;
}

/* ------------------------------------------------------------------------- */
/* List file I/O                                                             */
/* ------------------------------------------------------------------------- */

static int cmp_key(const void *a, const void *b)
{
	const struct entry *x = a, *y = b;
	if (x->key != y->key)
		return x->key < y->key ? -1 : 1;
	return strcmp(x->path, y->path);
}

static int mkdir_parent(const char *file)
{
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", file);
	char *slash = strrchr(dir, '/');
	if (!slash || slash == dir)
		return 0;
	*slash = '\0';
	if (mkdir(dir, 0700) < 0 && errno != EEXIST)
		return -1;
	return 0;
}

static int write_list(struct entry *e, size_t n)
{
	qsort(e, n, sizeof *e, cmp_key);
	if (mkdir_parent(opt.list) < 0) {
		msg("cannot create directory for %s: %s", opt.list, strerror(errno));
		return -1;
	}
	char tmp[PATH_MAX];
	snprintf(tmp, sizeof tmp, "%s.tmp", opt.list);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		msg("cannot write %s: %s", tmp, strerror(errno));
		return -1;
	}
	FILE *f = fdopen(fd, "w");
	struct utsname u;
	uname(&u);
	fprintf(f, "%s kernel=%s files=%zu\n", LIST_MAGIC, u.release, n);
	for (size_t i = 0; i < n; i++)
		fprintf(f, "%llu %llu %s\n", (unsigned long long)e[i].key,
			(unsigned long long)e[i].size, e[i].path);
	if (fflush(f) != 0 || fsync(fd) != 0) {
		msg("write error on %s: %s", tmp, strerror(errno));
		fclose(f);
		unlink(tmp);
		return -1;
	}
	fclose(f);
	if (rename(tmp, opt.list) < 0) {
		msg("cannot rename %s: %s", tmp, strerror(errno));
		unlink(tmp);
		return -1;
	}
	return 0;
}

static struct entry *read_list(size_t *count)
{
	FILE *f = fopen(opt.list, "re");
	if (!f)
		return NULL;
	struct entry *e = NULL;
	size_t n = 0, cap = 0;
	char *line = NULL;
	size_t linecap = 0;
	ssize_t len;
	bool header_ok = false;
	while ((len = getline(&line, &linecap, f)) > 0) {
		if (line[len - 1] == '\n')
			line[--len] = '\0';
		if (line[0] == '#') {
			if (strncmp(line, LIST_MAGIC, strlen(LIST_MAGIC)) == 0)
				header_ok = true;
			continue;
		}
		if (!header_ok || n >= MAX_FILES)
			break;
		unsigned long long key, size;
		int off = 0;
		if (sscanf(line, "%llu %llu %n", &key, &size, &off) != 2 || line[off] != '/')
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 1024;
			e = xrealloc(e, cap * sizeof *e);
		}
		e[n] = (struct entry){ .key = key, .size = size, .path = strdup(line + off) };
		if (!e[n].path) {
			msg("out of memory");
			exit(1);
		}
		n++;
	}
	free(line);
	fclose(f);
	if (!header_ok) {
		msg("%s: not a strata-prefetch list, ignoring", opt.list);
		free(e);
		return NULL;
	}
	*count = n;
	return e;
}

/* ------------------------------------------------------------------------- */
/* replay                                                                    */
/* ------------------------------------------------------------------------- */

static int do_replay(void)
{
	dev_t root_dev;
	int rot = root_rotational(&root_dev);
	if (rot < 0 && !opt.force) {
		vmsg("root is not a block device (live session or container), nothing to do");
		return 0;
	}
	if (rot == 0 && !opt.force) {
		vmsg("root disk is not rotational, prefetch is not needed");
		return 0;
	}

	size_t n = 0;
	struct entry *e = read_list(&n);
	if (!e) {
		msg("no usable list at %s", opt.list);
		return 0;
	}

	uint64_t cap = mem_available_bytes() / 2;
	if (cap == 0 || cap > MAX_TOTAL_BYTES)
		cap = MAX_TOTAL_BYTES;

	uint64_t t0 = now_ms(), total = 0;
	size_t done = 0, missing = 0;
	for (size_t i = 0; i < n && total < cap; i++) {
		int fd = open(e[i].path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK | O_NOATIME);
		if (fd < 0 && errno == EPERM)
			fd = open(e[i].path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
		if (fd < 0) {
			missing++;
			continue;
		}
		struct stat st;
		if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
			uint64_t len = (uint64_t)st.st_size;
			if (len > MAX_FILE_BYTES)
				len = MAX_FILE_BYTES;
			if (len > cap - total)
				len = cap - total;
			if (readahead(fd, 0, (size_t)len) == 0) {
				total += len;
				done++;
			}
		}
		close(fd);
	}
	msg("replayed %zu of %zu files, %.1f MiB in %llu ms%s", done, n,
	    (double)total / (1024.0 * 1024.0), (unsigned long long)(now_ms() - t0),
	    missing > n / 10 ? " (many files missing: relearn will run after the next package change)" : "");
	for (size_t i = 0; i < n; i++)
		free(e[i].path);
	free(e);
	return 0;
}

/* ------------------------------------------------------------------------- */
/* learn                                                                     */
/* ------------------------------------------------------------------------- */

static int do_learn(void)
{
	dev_t root_dev;
	int rot = root_rotational(&root_dev);
	if (rot < 0 && !opt.force) {
		vmsg("root is not a block device, not learning");
		return 0;
	}

	int fan = fanotify_init(FAN_CLASS_NOTIF | FAN_CLOEXEC | FAN_NONBLOCK,
				O_RDONLY | O_LARGEFILE | O_CLOEXEC);
	if (fan < 0) {
		msg("fanotify_init: %s (needs CAP_SYS_ADMIN)", strerror(errno));
		return 1;
	}
	if (fanotify_mark(fan, FAN_MARK_ADD | FAN_MARK_FILESYSTEM, FAN_OPEN, AT_FDCWD, "/") < 0 &&
	    fanotify_mark(fan, FAN_MARK_ADD | FAN_MARK_MOUNT, FAN_OPEN, AT_FDCWD, "/") < 0) {
		msg("fanotify_mark: %s", strerror(errno));
		close(fan);
		return 1;
	}

	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGINT);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

	struct entry *e = NULL;
	size_t n = 0, cap = 0;
	struct set seen = { 0 };
	pid_t self = getpid();
	uint64_t t0 = now_ms(), deadline = t0 + (uint64_t)opt.timeout_s * 1000u;
	bool overflow = false, stop = false;
	const char *why = "timeout";
	char buf[16384] __attribute__((aligned(__alignof__(struct fanotify_event_metadata))));

	vmsg("learning until %s exists (max %d s)", opt.ready, opt.timeout_s);
	while (!stop) {
		if (access(opt.ready, F_OK) == 0) {
			why = "boot complete";
			break;
		}
		uint64_t t = now_ms();
		if (t >= deadline)
			break;
		struct pollfd pfd[2] = { { .fd = fan, .events = POLLIN }, { .fd = sfd, .events = POLLIN } };
		/* Wake at least every 250 ms to check for the boot-complete marker. */
		int r = poll(pfd, sfd >= 0 ? 2 : 1, 250);
		if (r < 0 && errno != EINTR)
			break;
		if (sfd >= 0 && (pfd[1].revents & POLLIN)) {
			why = "signal";
			stop = true;
		}
		if (!(pfd[0].revents & POLLIN))
			continue;
		for (;;) {
			ssize_t len = read(fan, buf, sizeof buf);
			if (len <= 0)
				break;
			struct fanotify_event_metadata *md = (struct fanotify_event_metadata *)buf;
			for (; FAN_EVENT_OK(md, len); md = FAN_EVENT_NEXT(md, len)) {
				if (md->vers != FANOTIFY_METADATA_VERSION) {
					msg("fanotify ABI mismatch");
					stop = true;
					break;
				}
				if (md->mask & FAN_Q_OVERFLOW)
					overflow = true;
				if (md->fd < 0)
					continue;
				struct stat st;
				if (md->pid != self && n < MAX_FILES && fstat(md->fd, &st) == 0 &&
				    S_ISREG(st.st_mode) && st.st_size > 0 && st.st_dev == root_dev &&
				    set_add(&seen, st.st_dev, st.st_ino)) {
					char link[64], path[PATH_MAX];
					snprintf(link, sizeof link, "/proc/self/fd/%d", md->fd);
					ssize_t pl = readlink(link, path, sizeof path - 1);
					if (pl > 0) {
						path[pl] = '\0';
						if (path[0] == '/' && !path_is_excluded(path)) {
							if (n == cap) {
								cap = cap ? cap * 2 : 1024;
								e = xrealloc(e, cap * sizeof *e);
							}
							e[n] = (struct entry){
								.key = physical_key(md->fd, &st),
								.size = (uint64_t)st.st_size,
								.dev = st.st_dev,
								.ino = st.st_ino,
								.path = strdup(path),
							};
							if (e[n].path)
								n++;
						}
					}
				}
				close(md->fd);
			}
		}
	}
	close(fan);
	if (sfd >= 0)
		close(sfd);

	if (overflow)
		msg("event queue overflowed; the list is incomplete but still useful");
	int rc = 0;
	if (n == 0) {
		msg("no files recorded (%s), keeping the old list", why);
	} else if (write_list(e, n) == 0) {
		msg("learned %zu files in %llu ms (%s), list: %s", n,
		    (unsigned long long)(now_ms() - t0), why, opt.list);
		if (unlink(opt.stamp) < 0 && errno != ENOENT)
			msg("cannot remove %s: %s", opt.stamp, strerror(errno));
	} else {
		rc = 1;
	}
	for (size_t i = 0; i < n; i++)
		free(e[i].path);
	free(e);
	free(seen.slot);
	return rc;
}

static int do_print(void)
{
	size_t n = 0;
	struct entry *e = read_list(&n);
	if (!e)
		return 1;
	uint64_t total = 0;
	for (size_t i = 0; i < n; i++) {
		printf("%20llu %12llu %s\n", (unsigned long long)e[i].key,
		       (unsigned long long)e[i].size, e[i].path);
		total += e[i].size;
		free(e[i].path);
	}
	printf("# %zu files, %.1f MiB\n", n, (double)total / (1024.0 * 1024.0));
	free(e);
	return 0;
}

static void usage(FILE *f)
{
	fprintf(f,
		"Usage: strata-prefetch [options] auto|learn|replay|print\n"
		"\n"
		"  -l, --list FILE      list file (default %s)\n"
		"  -s, --stamp FILE     relearn stamp (default %s)\n"
		"  -r, --ready FILE     learning stops when this file exists (default %s)\n"
		"  -t, --timeout SEC    maximum learning time (default %d)\n"
		"  -f, --force          run even on SSDs and non-block root filesystems\n"
		"  -v, --verbose\n"
		"  -h, --help\n",
		DEFAULT_LIST, DEFAULT_STAMP, DEFAULT_READY, DEFAULT_TIMEOUT_S);
}

int main(int argc, char **argv)
{
	static const struct option longopts[] = {
		{ "list", required_argument, NULL, 'l' },
		{ "stamp", required_argument, NULL, 's' },
		{ "ready", required_argument, NULL, 'r' },
		{ "timeout", required_argument, NULL, 't' },
		{ "force", no_argument, NULL, 'f' },
		{ "verbose", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 },
	};
	int c;
	while ((c = getopt_long(argc, argv, "l:s:r:t:fvh", longopts, NULL)) != -1) {
		switch (c) {
		case 'l': opt.list = optarg; break;
		case 's': opt.stamp = optarg; break;
		case 'r': opt.ready = optarg; break;
		case 't': {
			char *end;
			long v = strtol(optarg, &end, 10);
			if (*end || v < 1 || v > 3600) {
				msg("invalid timeout: %s", optarg);
				return 2;
			}
			opt.timeout_s = (int)v;
			break;
		}
		case 'f': opt.force = true; break;
		case 'v': opt.verbose = true; break;
		case 'h': usage(stdout); return 0;
		default: usage(stderr); return 2;
		}
	}
	if (optind != argc - 1) {
		usage(stderr);
		return 2;
	}
	const char *mode = argv[optind];

	/* The kernel only needs the paths; never let this tool cause swapping. */
	struct rlimit rl = { .rlim_cur = 64u << 20, .rlim_max = 64u << 20 };
	setrlimit(RLIMIT_AS, &rl);

	if (strcmp(mode, "auto") == 0) {
		if (access(opt.stamp, F_OK) == 0 || access(opt.list, F_OK) != 0)
			return do_learn();
		return do_replay();
	}
	if (strcmp(mode, "learn") == 0)
		return do_learn();
	if (strcmp(mode, "replay") == 0)
		return do_replay();
	if (strcmp(mode, "print") == 0)
		return do_print();
	usage(stderr);
	return 2;
}
