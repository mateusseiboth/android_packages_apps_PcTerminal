#define _GNU_SOURCE
#include "media.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <unistd.h>

#include "cgroup.h"
#include "switches.h"
#include "hostdev.h"
#include "nodes.h"
#include "store.h"
#include "util.h"

#define MOUNTINFO_MAX (1 << 20)
#define CONTAINERS_MAX 64
#define SETTLE_MS 300
#define SETTLE_ROUNDS 20
#define FOLLOWUP_MS 1500

static int is_media_name(const char *name, size_t len)
{
	if (!len || len >= MEDIA_NAME_MAX || name[0] == '.')
		return 0;
	for (size_t i = 0; i < len; i++)
		if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:,-", name[i]))
			return 0;
	return 1;
}

static int has_name(const struct media_set *set, const char *name)
{
	for (int i = 0; i < set->count; i++)
		if (!strcmp(set->names[i], name))
			return 1;
	return 0;
}

/* The fifth field of a mountinfo line is the mount point; its end, or NULL on a short line. */
const char *find_mount_point(const char *line, const char **end)
{
	const char *p = line;
	for (int field = 1; field < 5; field++) {
		p += strcspn(p, " \n");
		if (*p != ' ')
			return NULL;
		p++;
	}
	*end = p + strcspn(p, " \n");
	return p;
}

void read_media_set(const char *mountinfo, const char *dir, struct media_set *out)
{
	size_t dir_len = strlen(dir);
	out->count = 0;
	for (const char *line = mountinfo; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
		const char *end = NULL;
		const char *point = find_mount_point(line, &end);
		if (!point || (size_t)(end - point) <= dir_len + 1 || strncmp(point, dir, dir_len) || point[dir_len] != '/')
			continue;
		const char *name = point + dir_len + 1;
		size_t len = (size_t)(end - name);
		if (!is_media_name(name, len) || out->count >= MEDIA_MAX)
			continue;
		char text[MEDIA_NAME_MAX];
		snprintf(text, sizeof text, "%.*s", (int)len, name);
		if (!has_name(out, text))
			snprintf(out->names[out->count++], MEDIA_NAME_MAX, "%s", text);
	}
}

/* The names of a that are not in b. */
static int subtract(const struct media_set *a, const struct media_set *b, const char **out)
{
	int n = 0;
	for (int i = 0; i < a->count; i++)
		if (!has_name(b, a->names[i]))
			out[n++] = a->names[i];
	return n;
}

static int read_mountinfo(const char *proc, const char *who, char *text, size_t cap)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s/mountinfo", proc, who);
	return read_text_file(path, text, cap);
}

void sync_media(const struct sys_env *env, const struct sys_ops *ops, int init_pid, unsigned id_base)
{
	static char host[MOUNTINFO_MAX], guest[MOUNTINFO_MAX];
	struct media_set want, have;
	const char *attach[MEDIA_MAX], *detach[MEDIA_MAX];
	char who[16];
	if (!env->external_root)
		return;
	/* One sync at a time (a start and the watcher can meet): the second finds the first one's work done. */
	int lock = open(env->external_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (lock < 0)
		return;
	snprintf(who, sizeof who, "%d", init_pid);
	if (!flock(lock, LOCK_EX) && !read_mountinfo(env->proc, "self", host, sizeof host) &&
	    !read_mountinfo(env->proc, who, guest, sizeof guest)) {
		read_media_set(host, env->external_root, &want);
		read_media_set(guest, MEDIA_DIR, &have);
		int attach_count = subtract(&want, &have, attach), detach_count = subtract(&have, &want, detach);
		struct media_spec spec = { init_pid, id_base };
		if (attach_count || detach_count)
			ops->sync_media(env, &spec, attach, attach_count, detach, detach_count);
	}
	close(lock);
}

static void sync_user(const struct server *s, unsigned user)
{
	struct store st = { s->env->data_root };
	struct container list[CONTAINERS_MAX];
	char dir[PATH_MAX];
	struct pc_features features;
	int n = list_containers(&st, user, list, CONTAINERS_MAX);
	read_user_features(s->env, user, &features);
	for (int i = 0; i < n; i++) {
		build_cgroup_dir(s->env->cgroup_root, user, list[i].name, dir, sizeof dir);
		int init = find_init_pid(dir, s->env->proc);
		if (init > 0) {
			sync_media(s->env, s->ops, init, list[i].id_base);
			refresh_nodes(s->env, s->ops, init, list[i].id_base);
			sync_host_devices(s->env, s->ops, init, list[i].id_base, &features);
		}
	}
}

static void sync_all(const struct server *s)
{
	DIR *d = opendir(s->env->data_root);
	for (struct dirent *e; d && (e = readdir(d));) {
		char *end = NULL;
		unsigned long user = strtoul(e->d_name, &end, 10);
		if (end != e->d_name && !*end)
			sync_user(s, (unsigned)user);
	}
	if (d)
		closedir(d);
}

/* Kernel events about USB and block devices come in bursts (a stick adds its disk, then each partition, and
 * the nodes are made a moment later by ueventd): wait until it is quiet before looking. */
static void settle_device_events(int fd)
{
	struct pollfd p = { fd, POLLIN, 0 };
	for (int rounds = 0; rounds < SETTLE_ROUNDS && poll(&p, 1, SETTLE_MS) > 0; rounds++)
		read_device_events(fd);
}

void watch_media(const struct server *s)
{
	char path[PATH_MAX];
	signal(SIGCHLD, SIG_DFL);
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	snprintf(path, sizeof path, "%s/self/mountinfo", s->env->proc);
	/* A mount table that changed is readable as POLLPRI|POLLERR on its mountinfo, level-triggered per read. The
	 * other two inputs are for the devices the containers hold (nodes.h); poll skips a negative fd. */
	struct pollfd p[] = {
		{ open(path, O_RDONLY | O_CLOEXEC), POLLPRI, 0 },
		{ open_uevent_socket(), POLLIN, 0 },
		{ open_rescan_watch(s->env), POLLIN, 0 },
	};
	int ready = 1, is_dirty = 1, is_followup = 0;
	while (p[0].fd >= 0 && ready >= 0) {
		if (is_dirty)
			sync_all(s);
		/* ueventd may still be removing a node when the event is read: look once more a moment later. */
		while ((ready = poll(p, sizeof p / sizeof *p, is_followup ? FOLLOWUP_MS : -1)) < 0 && errno == EINTR)
			;
		is_dirty = p[0].revents != 0 || p[2].revents != 0 || (ready == 0 && is_followup);
		is_followup = 0;
		if (p[1].revents && read_device_events(p[1].fd)) {
			settle_device_events(p[1].fd);
			is_dirty = is_followup = 1;
		}
		if (p[2].revents)
			handle_rescans(s->env, p[2].fd);
	}
	_exit(1);
}
