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
#include "store.h"
#include "util.h"

#define MOUNTINFO_MAX (1 << 20)
#define CONTAINERS_MAX 64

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
static const char *find_mount_point(const char *line, const char **end)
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
	int n = list_containers(&st, user, list, CONTAINERS_MAX);
	for (int i = 0; i < n; i++) {
		build_cgroup_dir(s->env->cgroup_root, user, list[i].name, dir, sizeof dir);
		int init = find_init_pid(dir, s->env->proc);
		if (init > 0)
			sync_media(s->env, s->ops, init, list[i].id_base);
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

void watch_media(const struct server *s)
{
	char path[PATH_MAX];
	signal(SIGCHLD, SIG_DFL);
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	snprintf(path, sizeof path, "%s/self/mountinfo", s->env->proc);
	/* A mount table that changed is readable as POLLPRI|POLLERR on its mountinfo, level-triggered per read. */
	struct pollfd p = { open(path, O_RDONLY | O_CLOEXEC), POLLPRI, 0 };
	for (int ready = 1; p.fd >= 0 && ready >= 0;) {
		sync_all(s);
		while ((ready = poll(&p, 1, -1)) < 0 && errno == EINTR)
			;
	}
	_exit(1);
}
