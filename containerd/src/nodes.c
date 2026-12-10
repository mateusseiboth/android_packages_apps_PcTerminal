#define _GNU_SOURCE
#include "nodes.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/netlink.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cgroup.h"
#include "store.h"
#include "util.h"

#define CONTAINERS_MAX 64
#define NODE_SOURCE_MAX 256
#define MARKER "nodes-changed"
#define UEVENT_BUFFER 8192

static char mountinfo_text[MOUNTINFO_MAX];

/* ---- who holds what --------------------------------------------------------------------- */

static void add_holders(const struct container *c, unsigned user, const struct node_set *nodes, struct node_holder *out, int max, int *n)
{
	for (int i = 0; i < nodes->count && *n < max; i++) {
		struct node_holder *h = &out[(*n)++];
		h->user = user;
		snprintf(h->container, sizeof h->container, "%.31s", c->name);
		snprintf(h->path, sizeof h->path, "%s", nodes->paths[i]);
	}
}

static void collect_user(const struct server *s, unsigned user, struct node_holder *out, int max, int *n)
{
	struct store st = { s->env->data_root };
	struct container list[CONTAINERS_MAX];
	struct node_set nodes;
	char dir[PATH_MAX];
	int count = list_containers(&st, user, list, CONTAINERS_MAX);
	for (int i = 0; i < count; i++) {
		build_cgroup_dir(s->env->cgroup_root, user, list[i].name, dir, sizeof dir);
		int init = find_init_pid(dir, s->env->proc);
		if (init > 0 && !read_guest_mountinfo(s->env, init, mountinfo_text, sizeof mountinfo_text)) {
			read_node_mounts(mountinfo_text, &nodes);
			add_holders(&list[i], user, &nodes, out, max, n);
		}
	}
}

int find_node_holders(const struct server *s, struct node_holder *out, int max)
{
	int n = 0;
	DIR *d = opendir(s->env->data_root);
	for (struct dirent *e; d && (e = readdir(d));) {
		char *end = NULL;
		unsigned long user = strtoul(e->d_name, &end, 10);
		if (end != e->d_name && !*end)
			collect_user(s, (unsigned)user, out, max, &n);
	}
	if (d)
		closedir(d);
	return n;
}

int lock_nodes(const struct sys_env *env)
{
	int fd = open(env->data_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0 && flock(fd, LOCK_EX)) {
		close(fd);
		return -1;
	}
	return fd;
}

void notify_nodes_changed(const struct sys_env *env)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/" MARKER, env->data_root);
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return;
	if (write(fd, "x", 1) < 0)
		errno = 0;
	close(fd);
}

/* ---- clean-up and partitions ------------------------------------------------------------ */

/* The container's own file of the node: its link count is 0 once the host removed the node (the mount keeps the
 * node's inode alive, unlinked). Read through the init's root, which crosses into the container's mounts. */
int is_node_gone(const struct sys_env *env, int init_pid, const char *path)
{
	char full[PATH_MAX];
	struct stat st;
	snprintf(full, sizeof full, "%s/%d/root%s", env->proc, init_pid, path);
	return !stat(full, &st) && st.st_nlink == 0;
}

static int has_path(const char *const *list, int count, const char *path)
{
	for (int i = 0; i < count; i++)
		if (!strcmp(list[i], path))
			return 1;
	return 0;
}

struct node_plan {
	struct node_spec attach[NODES_MAX];
	char sources[NODES_MAX][NODE_SOURCE_MAX];
	char targets[NODES_MAX][NODE_PATH_MAX];
	const char *detach[NODES_MAX];
	int attach_count, detach_count;
};

static void plan_attach(const struct sys_env *env, struct node_plan *p, const char *name)
{
	int i = p->attach_count;
	if (i >= NODES_MAX)
		return;
	snprintf(p->sources[i], NODE_SOURCE_MAX, "%s/block/%s", env->dev, name);
	snprintf(p->targets[i], NODE_PATH_MAX, "/dev/%s", name);
	if (access(p->sources[i], F_OK))
		return;
	p->attach[i] = (struct node_spec){ p->sources[i], p->targets[i] };
	p->attach_count++;
}

static void watch_disk(const struct sys_env *env, const char *name);

/* The partitions the disk has now and the container does not show yet. */
static void plan_partitions(const struct sys_env *env, struct node_plan *p, const struct node_set *have, const char *disk)
{
	struct usb_disk d;
	char path[NODE_PATH_MAX];
	if (find_usb_disk(env, disk, &d))
		return;
	for (int i = 0; i < d.part_count; i++) {
		snprintf(path, sizeof path, "/dev/%s", d.parts[i].name);
		int shown = 0;
		for (int k = 0; k < have->count; k++)
			shown |= !strcmp(have->paths[k], path);
		if (!shown)
			plan_attach(env, p, d.parts[i].name);
	}
}

void refresh_nodes(const struct sys_env *env, const struct sys_ops *ops, int init_pid, unsigned id_base)
{
	static struct node_plan plan;
	struct node_set have;
	if (!env->sys || env->is_rootless)
		return;
	int lock = lock_nodes(env);
	if (lock < 0)
		return;
	plan.attach_count = plan.detach_count = 0;
	if (!read_guest_mountinfo(env, init_pid, mountinfo_text, sizeof mountinfo_text)) {
		read_node_mounts(mountinfo_text, &have);
		for (int i = 0; i < have.count; i++)
			if (is_node_gone(env, init_pid, have.paths[i]))
				plan.detach[plan.detach_count++] = have.paths[i];
		for (int i = 0; i < have.count; i++) {
			if (!is_disk_node(have.paths[i]) || has_path(plan.detach, plan.detach_count, have.paths[i]))
				continue;
			plan_partitions(env, &plan, &have, have.paths[i] + 5);
			watch_disk(env, have.paths[i] + 5);
		}
	}
	struct media_spec spec = { init_pid, id_base };
	if (plan.attach_count || plan.detach_count)
		ops->sync_nodes(env, &spec, plan.attach, plan.attach_count, plan.detach, plan.detach_count);
	close(lock);
}

/* ---- the watcher's inputs --------------------------------------------------------------- */

int open_uevent_socket(void)
{
	struct sockaddr_nl addr = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	int size = 1 << 20;
	int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
	if (bind(fd, (struct sockaddr *)&addr, sizeof addr)) {
		close(fd);
		return -1;
	}
	return fd;
}

/* A uevent is "action@path", then KEY=value pairs, all separated by NUL. */
static int is_device_event(const char *buf, size_t len)
{
	static const char *const SUBSYSTEMS[] = { "SUBSYSTEM=usb", "SUBSYSTEM=block", "SUBSYSTEM=input" };
	for (size_t i = 0; i < sizeof SUBSYSTEMS / sizeof *SUBSYSTEMS; i++)
		if (memmem(buf, len, SUBSYSTEMS[i], strlen(SUBSYSTEMS[i])))
			return 1;
	return 0;
}

int read_device_events(int fd)
{
	char buf[UEVENT_BUFFER];
	int seen = 0;
	for (ssize_t n; (n = recv(fd, buf, sizeof buf, 0)) > 0;)
		seen |= is_device_event(buf, (size_t)n);
	return seen;
}

static struct {
	int fd;
	int marker_wd;
	struct {
		char disk[16];
		int wd;
	} disks[DISKS_MAX];
} rescan = { -1, -1, { { "", -1 } } };

int open_rescan_watch(const struct sys_env *env)
{
	char path[PATH_MAX];
	rescan.fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (rescan.fd < 0)
		return -1;
	notify_nodes_changed(env);
	snprintf(path, sizeof path, "%s/" MARKER, env->data_root);
	rescan.marker_wd = inotify_add_watch(rescan.fd, path, IN_MODIFY | IN_ATTRIB);
	for (int i = 0; i < DISKS_MAX; i++)
		rescan.disks[i].wd = -1;
	return rescan.fd;
}

static void watch_disk(const struct sys_env *env, const char *name)
{
	char path[PATH_MAX];
	int free_slot = -1;
	if (rescan.fd < 0)
		return;
	for (int i = 0; i < DISKS_MAX; i++) {
		if (rescan.disks[i].wd >= 0 && !strcmp(rescan.disks[i].disk, name))
			return;
		free_slot = rescan.disks[i].wd < 0 && free_slot < 0 ? i : free_slot;
	}
	snprintf(path, sizeof path, "%s/block/%s", env->dev, name);
	int wd = free_slot < 0 ? -1 : inotify_add_watch(rescan.fd, path, IN_CLOSE_WRITE);
	if (wd < 0)
		return;
	snprintf(rescan.disks[free_slot].disk, sizeof rescan.disks[free_slot].disk, "%s", name);
	rescan.disks[free_slot].wd = wd;
}

static void read_partition_table(const struct sys_env *env, const char *disk)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/block/%s", env->dev, disk);
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return;
	if (ioctl(fd, BLKRRPART))
		errno = 0; /* a partition in use: the table is read when it is let go */
	close(fd);
}

static void on_watch_event(const struct sys_env *env, const struct inotify_event *ev)
{
	for (int i = 0; i < DISKS_MAX; i++) {
		if (rescan.disks[i].wd != ev->wd)
			continue;
		if (ev->mask & IN_CLOSE_WRITE)
			read_partition_table(env, rescan.disks[i].disk);
		if (ev->mask & IN_IGNORED)
			rescan.disks[i].wd = -1;
	}
}

void handle_rescans(const struct sys_env *env, int fd)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;)
		for (char *p = buf; p < buf + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len)
			on_watch_event(env, (struct inotify_event *)p);
}
