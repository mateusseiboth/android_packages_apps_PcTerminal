/*
 * Device nodes of the host in a running container (README, "USB devices and drives"). A container cannot
 * mknod, and the host's nodes belong to root and a group the container does not have. The daemon clones the
 * node's mount (open_tree on the file), id-maps the clone so that the node's owner is the container's user,
 * and a child that entered the container's mount namespace attaches it at the path inside (below the
 * container's root, through inroot.h). Only that node is given, and the node on the host is never touched:
 * there is no owner or mode to put back, detaching the clone ends the access.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/mount.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ids.h"
#include "inroot.h"
#include "sys_compat.h"
#include "sysops.h"

#ifndef UMOUNT_NOFOLLOW
#define UMOUNT_NOFOLLOW 8
#endif
#define NODES_BATCH_MAX 32

/* A detached copy of the node's mount, private, whose owner and group show as the container's user. -1 when
 * the path is not a device node or the file system refuses the id map. */
static int clone_node(const struct media_spec *spec, const char *source)
{
	struct stat st;
	int tree = (int)syscall(SYS_open_tree, AT_FDCWD, source, OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | AT_SYMLINK_NOFOLLOW);
	if (tree < 0)
		return -1;
	if (fstat(tree, &st) || !(S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode))) {
		close(tree);
		return -1;
	}
	int userns = make_idmap_userns(st.st_uid, st.st_gid, spec->id_base + CONTAINER_USER_ID);
	struct mount_attr mapped = { .attr_set = MOUNT_ATTR_IDMAP, .propagation = MS_PRIVATE, .userns_fd = (unsigned)userns };
	int failed = userns < 0 || set_mount_attr(tree, &mapped);
	if (userns >= 0)
		close(userns);
	if (failed)
		close(tree);
	return failed ? -1 : tree;
}

/* The container's tmpfs only takes files of an id it has: made as the root of its range. */
static int make_target(int root, unsigned id_base, const char *rel)
{
	char base[NAME_MAX + 1];
	int target = -1;
	set_fs_ids(id_base);
	int dir = open_parent_in_root(root, rel, base, sizeof base, NULL, NULL);
	int file = dir >= 0 ? openat(dir, base, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600) : -1;
	if (file >= 0) {
		close(file);
		target = openat(dir, base, O_PATH | O_NOFOLLOW | O_CLOEXEC);
	}
	set_fs_ids(0);
	if (dir >= 0)
		close(dir);
	return target;
}

static int attach_node(int root, int tree, unsigned id_base, const char *rel)
{
	int target = make_target(root, id_base, rel);
	if (target < 0)
		return -1;
	int failed = (int)syscall(SYS_move_mount, tree, "", target, "", MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH);
	close(target);
	return failed;
}

/* The folder holding rel, opened without making anything, and rel's last component. */
static int open_parent(int root, const char *rel, char *base, size_t cap)
{
	char path[PATH_MAX];
	if (normalize_rel(rel, path, sizeof path) || !*path)
		return -1;
	char *slash = strrchr(path, '/');
	if (strlen(slash ? slash + 1 : path) + 1 > cap)
		return -1;
	snprintf(base, cap, "%s", slash ? slash + 1 : path);
	if (slash)
		*slash = 0;
	else
		path[0] = 0;
	return open_in_root(root, path, O_PATH | O_DIRECTORY, 0);
}

/* Lazy: a program that still has the node open keeps it until it closes. By the folder's fd and a relative
 * name: the container's /proc has no /proc/self for this process. */
static void detach_node(int root, const char *rel)
{
	char base[NAME_MAX + 1];
	int dir = open_parent(root, rel, base, sizeof base);
	if (dir < 0)
		return;
	if (!fchdir(dir) && !umount2(base, MNT_DETACH | UMOUNT_NOFOLLOW))
		unlinkat(dir, base, 0);
	close(dir);
}

static void run_nodes_child(const struct media_spec *spec, const struct node_spec *attach, const int *trees, int attach_count,
			    const char *const *detach, int detach_count)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/ns/mnt", spec->init_pid);
	int ns = open(path, O_RDONLY | O_CLOEXEC);
	if (ns < 0 || setns(ns, CLONE_NEWNS))
		_exit(1);
	int root = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (root < 0)
		_exit(1);
	int failed = 0;
	for (int i = 0; i < detach_count; i++)
		detach_node(root, detach[i]);
	for (int i = 0; i < attach_count; i++)
		failed |= trees[i] < 0 || attach_node(root, trees[i], spec->id_base, attach[i].target);
	_exit(failed ? 1 : 0);
}

int linux_sync_nodes(const struct sys_env *env, const struct media_spec *spec, const struct node_spec *attach, int attach_count,
		     const char *const *detach, int detach_count)
{
	int trees[NODES_BATCH_MAX], status = 0, failed = 0;
	if (env->is_rootless)
		return -1;
	if (attach_count > NODES_BATCH_MAX)
		return -1;
	for (int i = 0; i < attach_count; i++) {
		trees[i] = clone_node(spec, attach[i].source);
		failed |= trees[i] < 0;
	}
	pid_t child = failed && !detach_count ? -1 : fork();
	if (child == 0)
		run_nodes_child(spec, attach, trees, attach_count, detach, detach_count);
	for (int i = 0; i < attach_count; i++)
		if (trees[i] >= 0)
			close(trees[i]);
	return child < 0 || waitpid(child, &status, 0) < 0 || status ? -1 : 0;
}
