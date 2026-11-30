/*
 * Android's external volumes in a running container (README, "External storage"). The daemon clones each
 * volume's mount, id-maps the clone to the person's account when the file system allows it, and a child that
 * entered the container's mount namespace attaches it at /media/<name> (every path through inroot.h, below the
 * container's root). A volume that is gone is detached lazily, so nothing of the container holds it.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/mount.h>
#include <sched.h>
#include <stdio.h>
#include <sys/fsuid.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ids.h"
#include "inroot.h"
#include "media.h"
#include "sys_compat.h"
#include "sysops.h"

static int set_mount_attr(int tree, struct mount_attr *attr)
{
	return (int)syscall(SYS_mount_setattr, tree, "", AT_EMPTY_PATH, attr, sizeof *attr);
}

/* A detached copy of the volume, private so nothing mounted on it in the container reaches vold's mount. The
 * volume's owner and group (root's or media_rw's) are id-mapped: the person's account owns what they own. When the
 * file system refuses an id-mapped mount the copy is a plain bind and media_rw's group, a supplementary
 * group of the account (CONTAINER_MEDIA_RW_GID), gives the access. -1 when the volume cannot be cloned. */
static int clone_volume(const struct sys_env *env, const struct media_spec *spec, const char *name)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", env->external_root, name);
	int tree = (int)syscall(SYS_open_tree, AT_FDCWD, path, OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | AT_SYMLINK_NOFOLLOW);
	if (tree < 0)
		return -1;
	/* FAT and exFAT are root's with group external_storage, ext4 is media_rw's: whoever owns the volume. */
	struct stat st;
	if (fstat(tree, &st))
		st.st_uid = 0, st.st_gid = AID_MEDIA_RW;
	int userns = make_idmap_userns(st.st_uid, st.st_gid, spec->id_base + CONTAINER_USER_ID);
	struct mount_attr mapped = { .attr_set = MOUNT_ATTR_IDMAP, .propagation = MS_PRIVATE, .userns_fd = (unsigned)userns };
	struct mount_attr plain = { .propagation = MS_PRIVATE };
	int failed = userns < 0 || set_mount_attr(tree, &mapped);
	failed = failed && set_mount_attr(tree, &plain);
	if (userns >= 0)
		close(userns);
	if (failed)
		close(tree);
	return failed ? -1 : tree;
}

static void build_target(const char *name, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%s", MEDIA_DIR, name);
}

/* /media is a tmpfs of the container's user namespace, where this process's root has no id: the kernel only
 * makes a folder there (EOVERFLOW otherwise) for an id the container has, its root's. */
static void set_fs_ids(unsigned id)
{
	setfsgid(id);
	setfsuid(id);
}

/* The folder the volume is attached to, made if missing. -1 when there is none. */
static int open_target(int root, unsigned id_base, const char *name)
{
	char rel[PATH_MAX], base[NAME_MAX + 1];
	int target = -1;
	build_target(name, rel, sizeof rel);
	set_fs_ids(id_base);
	int dir = open_parent_in_root(root, rel, base, sizeof base, NULL, NULL);
	if (dir >= 0 && (!mkdirat(dir, base, 0755) || errno == EEXIST))
		target = openat(dir, base, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	set_fs_ids(0);
	if (dir >= 0)
		close(dir);
	return target;
}

static int attach_volume(int root, int tree, unsigned id_base, const char *name)
{
	int target = open_target(root, id_base, name);
	if (target < 0)
		return -1;
	int failed = (int)syscall(SYS_move_mount, tree, "", target, "", MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH);
	close(target);
	return failed;
}

/* Lazy: files the container still has open keep working until closed, and vold's mount is not held. By the
 * current folder: the container's /proc is of its pid namespace, where this process has no /proc/self. */
static void detach_volume(int root, const char *name)
{
	char rel[PATH_MAX], base[NAME_MAX + 1];
	build_target(name, rel, sizeof rel);
	int dir = open_parent_in_root(root, rel, base, sizeof base, NULL, NULL);
	if (dir < 0)
		return;
	int target = openat(dir, base, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (target >= 0) {
		if (!fchdir(target))
			umount2(".", MNT_DETACH);
		close(target);
	}
	if (!fchdir(root))
		unlinkat(dir, base, AT_REMOVEDIR);
	close(dir);
}

/* In the container's mount namespace, whose root setns makes this process's root. */
static void run_media_child(const struct media_spec *spec, const char *const *attach, const int *trees, int attach_count,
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
		detach_volume(root, detach[i]);
	for (int i = 0; i < attach_count; i++)
		failed |= trees[i] >= 0 && attach_volume(root, trees[i], spec->id_base, attach[i]);
	_exit(failed ? 1 : 0);
}

int linux_sync_media(const struct sys_env *env, const struct media_spec *spec, const char *const *attach, int attach_count,
		     const char *const *detach, int detach_count)
{
	int trees[MEDIA_MAX], status = 0;
	if (env->is_rootless || !env->external_root)
		return 0;
	for (int i = 0; i < attach_count; i++)
		trees[i] = clone_volume(env, spec, attach[i]);
	pid_t child = fork();
	if (child == 0)
		run_media_child(spec, attach, trees, attach_count, detach, detach_count);
	for (int i = 0; i < attach_count; i++)
		if (trees[i] >= 0)
			close(trees[i]);
	return child < 0 || waitpid(child, &status, 0) < 0 || status ? -1 : 0;
}
