/*
 * The Linux side of a container (README, "Design"): its init in new user, mount, pid, UTS, IPC and cgroup
 * namespaces (the network is the host's), the mount plan carried out below the rootfs, pivot_root, and
 * commands entered with setns. Host trials as a normal user (--rootless) map one id and skip what needs
 * root; the host tests cover the rest through a fake (tests/fakesys.h).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <linux/mount.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "accounts.h"
#include "cgroup.h"
#include "container_files.h"
#include "ids.h"
#include "inroot.h"
#include "sys_compat.h"

#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#include "sysops.h"
#include "util.h"

#ifndef TIOCGPTPEER
#define TIOCGPTPEER _IO('T', 0x41)
#endif

#define TTY_GID 5u
#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC 4
#endif
#define STOP_GRACE_SECONDS 5
#define ERROR_MAX 200

/* ---- small helpers ---------------------------------------------------------------------- */

static int write_all(int fd, const void *buf, size_t len)
{
	for (size_t done = 0; done < len;) {
		ssize_t n = write(fd, (const char *)buf + done, len - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static int read_all(int fd, void *buf, size_t len)
{
	for (size_t done = 0; done < len;) {
		ssize_t n = read(fd, (char *)buf + done, len - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static int write_proc_file(int pid, const char *leaf, const char *text)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/%s", pid, leaf);
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	int failed = fd < 0 || write_all(fd, text, strlen(text));
	if (fd >= 0)
		close(fd);
	return failed ? -1 : 0;
}

/* Maps container ids 0..65535 to the user's host range; a host trial maps only id 0, to itself. */
static int write_id_maps(const struct sys_env *env, int pid, unsigned base)
{
	char uid_map[64], gid_map[96];
	snprintf(uid_map, sizeof uid_map, "0 %u %u\n", env->is_rootless ? getuid() : base, env->is_rootless ? 1 : CONTAINER_ID_COUNT);
	snprintf(gid_map, sizeof gid_map, "0 %u %u\n", env->is_rootless ? getgid() : base, env->is_rootless ? 1 : CONTAINER_ID_COUNT);
	/* Host gid media_rw too, for external volumes that cannot be id-mapped (a plain bind). */
	if (!env->is_rootless)
		snprintf(gid_map + strlen(gid_map), sizeof gid_map - strlen(gid_map), "%u %u 1\n", CONTAINER_MEDIA_RW_GID, AID_MEDIA_RW);
	if (env->is_rootless && write_proc_file(pid, "setgroups", "deny"))
		return -1;
	return write_proc_file(pid, "uid_map", uid_map) || write_proc_file(pid, "gid_map", gid_map) ? -1 : 0;
}

static void report_error(int fd, const char *what)
{
	char text[ERROR_MAX];
	snprintf(text, sizeof text, "%s: %s", what, strerror(errno));
	write_all(fd, text, strlen(text));
}

static void __attribute__((noreturn)) fail_exit(int status, const char *what, int code)
{
	report_error(status, what);
	_exit(code);
}

/* ---- the person's storage, id-mapped ---------------------------------------------------- */

/* A user namespace that only maps (inside -> outside): uid and gid apart, and [kept_uid] to itself unless it is
 * NO_KEPT_UID. Its fd, or -1. */
static int make_idmap_userns_keeping(unsigned uid_inside, unsigned gid_inside, unsigned outside, unsigned kept_uid)
{
	int ready[2], hold[2];
	if (pipe2(ready, O_CLOEXEC) || pipe2(hold, O_CLOEXEC))
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		/* Its own copy of hold's write end would keep the read below from ever seeing EOF. */
		close(hold[1]);
		close(ready[0]);
		char c = unshare(CLONE_NEWUSER) ? 'E' : 'K';
		write_all(ready[1], &c, 1);
		read(hold[0], &c, 1);
		_exit(0);
	}
	char c = 0, map[64], path[64];
	int fd = -1;
	if (pid > 0 && !read_all(ready[0], &c, 1) && c == 'K') {
		int n = snprintf(map, sizeof map, "%u %u 1\n", uid_inside, outside);
		if (kept_uid != NO_KEPT_UID)
			snprintf(map + n, sizeof map - (size_t)n, "%u %u 1\n", kept_uid, kept_uid);
		int failed = write_proc_file(pid, "uid_map", map);
		snprintf(map, sizeof map, "%u %u 1\n", gid_inside, outside);
		failed = failed || write_proc_file(pid, "gid_map", map);
		snprintf(path, sizeof path, "/proc/%d/ns/user", pid);
		fd = failed ? -1 : open(path, O_RDONLY | O_CLOEXEC);
	}
	close(hold[1]);
	if (pid > 0)
		waitpid(pid, NULL, 0);
	close(ready[0]), close(ready[1]), close(hold[0]);
	return fd;
}

int make_idmap_userns(unsigned uid_inside, unsigned gid_inside, unsigned outside)
{
	return make_idmap_userns_keeping(uid_inside, gid_inside, outside, NO_KEPT_UID);
}

/* Where the id map goes: the whole tree, else the storage alone. A network share mounted in the storage
 * (~/mnt/<name> of Files: CIFS, NFS or FUSE) cannot be id-mapped, and the kernel then refuses the recursive map
 * whole; the share keeps its own owner, media_rw, whose group the container's user has. */
static const unsigned IDMAP_SCOPES[] = { AT_RECURSIVE, 0 };

static int set_storage_idmap(int tree, int userns)
{
	struct mount_attr attr = { .attr_set = MOUNT_ATTR_IDMAP, .userns_fd = (unsigned)userns };
	for (size_t i = 0; i < sizeof IDMAP_SCOPES / sizeof *IDMAP_SCOPES; i++)
		if (!syscall(SYS_mount_setattr, tree, "", AT_EMPTY_PATH | IDMAP_SCOPES[i], &attr, sizeof attr))
			return 0;
	return -1;
}

/* A detached copy of the storage folder of a MOUNT_STORAGE step, where MediaProvider's files (and media_rw's
 * group) belong to the container's user. -1 when the kernel or the file system cannot: the init then binds it
 * as is. */
static int make_storage_mount(const struct sys_env *env, const struct start_spec *spec, const struct mount_step *home)
{
	if (env->is_rootless || !spec->storage_uid)
		return -1;
	int tree = (int)syscall(SYS_open_tree, AT_FDCWD, home->source, OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | AT_RECURSIVE);
	/* The storage's folders belong to the user media_rw. The kernel refuses any write to a file whose owner the
	 * id-mapped mount does not map (#79: no folder or file could be made in the home), so media_rw stays
	 * media_rw: a host id no process of the container has, shown there as nobody. */
	int userns = tree >= 0 ? make_idmap_userns_keeping(spec->storage_uid, AID_MEDIA_RW, spec->id_base + CONTAINER_USER_ID,
							     AID_MEDIA_RW)
			       : -1;
	int failed = userns < 0 || set_storage_idmap(tree, userns);
	if (userns >= 0)
		close(userns);
	if (failed && tree >= 0) {
		close(tree);
		return -1;
	}
	return tree;
}

/* The mounts of the plan's storage steps (the home, and Android's storage at /mnt/android with an own home),
 * by step; -1 where a step has none. */
struct storage_mounts {
	int fds[MOUNT_STEPS_MAX];
};

static void make_storage_mounts(const struct sys_env *env, const struct start_spec *spec, struct storage_mounts *m)
{
	for (int i = 0; i < MOUNT_STEPS_MAX; i++)
		m->fds[i] = i < spec->plan_count && spec->plan[i].kind == MOUNT_STORAGE ? make_storage_mount(env, spec, &spec->plan[i]) : -1;
}

static void close_storage_mounts(struct storage_mounts *m)
{
	for (int i = 0; i < MOUNT_STEPS_MAX; i++)
		if (m->fds[i] >= 0)
			close(m->fds[i]);
}

/* ---- carrying out the mount plan (inside the new mount namespace) ---------------------- */

struct setup {
	const struct sys_env *env;
	const struct start_spec *spec;
	int root_fd;    /* the rootfs, bind-mounted on itself */
	const struct storage_mounts *storage;
	int has_home;
};

/* Steps whose source is a host path, which may be missing (no GPU, no sound card). */
static int is_missing_host_source(const struct mount_step *s)
{
	static const enum mount_kind HOST_SOURCED[] = { MOUNT_BIND, MOUNT_RBIND, MOUNT_STORAGE, MOUNT_SYSFS };
	struct stat st;
	for (size_t i = 0; i < sizeof HOST_SOURCED / sizeof *HOST_SOURCED; i++)
		if (s->kind == HOST_SOURCED[i])
			return stat(s->source, &st) != 0;
	return 0;
}

/* The target made inside the root (a folder, or an empty file for a device node), as /proc/self/fd/N. */
static int open_target(struct setup *u, const struct mount_step *s, char *path, size_t cap)
{
	char base[NAME_MAX + 1];
	int dir = open_parent_in_root(u->root_fd, s->target, base, sizeof base, NULL, NULL);
	if (dir < 0)
		return -1;
	int made = s->is_file ? openat(dir, base, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644) : mkdirat(dir, base, 0755);
	if (s->is_file && made >= 0)
		close(made);
	if (!s->is_file && made == 0)
		fchmodat(dir, base, 0755, 0); /* past the daemon's umask */
	close(dir);
	int fd = open_in_root(u->root_fd, s->target, O_PATH | O_NOFOLLOW, 0);
	snprintf(path, cap, "/proc/self/fd/%d", fd);
	return fd;
}

static int mount_fs(const char *type, const char *path, const struct mount_step *s)
{
	return mount(type, path, type, s->flags, *s->options ? s->options : NULL);
}

/* devpts with gid=5 needs that gid mapped: a host trial maps only 0. */
static int mount_devpts(const char *path, const struct mount_step *s)
{
	return mount_fs("devpts", path, s) && mount("devpts", path, "devpts", s->flags, "newinstance,ptmxmode=0666,mode=0620");
}

/* The host's /sys, read-only when the kernel lets a user namespace add that flag. */
static int mount_sysfs(const char *path, const struct mount_step *s)
{
	if (mount(s->source, path, NULL, MS_BIND | MS_REC, NULL))
		return -1;
	mount(NULL, path, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	return 0;
}

static int mount_storage(struct setup *u, const char *path, const struct mount_step *s)
{
	int storage_fd = u->storage->fds[s - u->spec->plan];
	u->has_home = u->has_home || !strncmp(s->target, "/home/", 6);
	/* path is /proc/self/fd/N, a magic link: unlike mount(2), move_mount(2) does not follow it without
	 * MOVE_MOUNT_T_SYMLINKS and fails with EINVAL, and the plain bind below cannot reach /data/media. */
	int flags = MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_SYMLINKS;
	if (storage_fd >= 0 && !syscall(SYS_move_mount, storage_fd, "", AT_FDCWD, path, flags))
		return 0;
	return mount(s->source, path, NULL, MS_BIND | MS_REC, NULL);
}

static int make_symlink(struct setup *u, const struct mount_step *s)
{
	char base[NAME_MAX + 1];
	int dir = open_parent_in_root(u->root_fd, s->target, base, sizeof base, NULL, NULL);
	if (dir < 0)
		return -1;
	unlinkat(dir, base, 0);
	int failed = symlinkat(s->source, dir, base);
	close(dir);
	return failed;
}

static int run_step(struct setup *u, const struct mount_step *s)
{
	char path[64];
	if (s->kind == MOUNT_SYMLINK)
		return make_symlink(u, s);
	/* The steps run inside the container's user namespace, whose root cannot search /data/media
	 * (dr-xr-x--- media_rw): stat fails there although the parent already opened the storage. */
	int is_storage_ready = s->kind == MOUNT_STORAGE && u->storage->fds[s - u->spec->plan] >= 0;
	if (s->is_optional && !is_storage_ready && is_missing_host_source(s))
		return 0;
	int fd = open_target(u, s, path, sizeof path), failed = fd < 0;
	switch (failed ? -1 : (int)s->kind) {
	case MOUNT_PROC: failed = mount_fs("proc", path, s); break;
	case MOUNT_SYSFS: failed = mount_sysfs(path, s); break;
	case MOUNT_CGROUP2: failed = mount_fs("cgroup2", path, s); break;
	case MOUNT_TMPFS: failed = mount_fs("tmpfs", path, s); break;
	case MOUNT_DEVPTS: failed = mount_devpts(path, s); break;
	case MOUNT_MQUEUE: failed = mount_fs("mqueue", path, s); break;
	case MOUNT_BIND: failed = mount(s->source, path, NULL, MS_BIND, NULL); break;
	case MOUNT_RBIND: failed = mount(s->source, path, NULL, MS_BIND | MS_REC, NULL); break;
	case MOUNT_STORAGE: failed = mount_storage(u, path, s); break;
	default: break;
	}
	if (fd >= 0)
		close(fd);
	return failed && !s->is_optional ? -1 : 0;
}

/* pivot_root onto the current folder; a root that cannot be pivoted (an initramfs) is moved over instead. */
static int switch_root(void)
{
	if (!syscall(SYS_pivot_root, ".", "."))
		return umount2(".", MNT_DETACH) || chdir("/");
	return mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/");
}

static int enter_root(struct setup *u, int status)
{
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) || mount(u->spec->rootfs, u->spec->rootfs, NULL, MS_BIND | MS_REC, NULL))
		return report_error(status, "rootfs"), -1;
	u->root_fd = open(u->spec->rootfs, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (u->root_fd < 0)
		return report_error(status, "rootfs"), -1;
	for (int i = 0; i < u->spec->plan_count; i++)
		if (run_step(u, &u->spec->plan[i]))
			return report_error(status, u->spec->plan[i].target), -1;
	if (fchdir(u->root_fd) || switch_root())
		return report_error(status, "pivot_root"), -1;
	return 0;
}

/* After pivot_root: names, the account and, without the storage, a home of its own. */
static void write_inside(struct setup *u)
{
	char home[128];
	struct container_files f = { "", u->spec->name, u->spec->user, u->spec->resolv_conf };
	sethostname(u->spec->name, strlen(u->spec->name));
	write_container_files(&f);
	snprintf(home, sizeof home, "/home/%s", u->spec->user);
	if (!u->has_home && !mkdir(home, 0755) && chown(home, CONTAINER_USER_ID, CONTAINER_USER_ID))
		errno = 0;
	/* Android's folder names point the XDG folders of the shared home only; an own home keeps the distro's. */
	if (u->spec->is_own_home)
		seed_home(&f);
	else
		write_user_dirs(&f);
	write_button_layout(&f);
}

/* ---- the init: reaps orphans, ends everything on SIGTERM -------------------------------- */

static void reap(void)
{
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
}

static void end_all(void)
{
	time_t until = time(NULL) + STOP_GRACE_SECONDS;
	/* kill(-1) reaches only the container's processes from the init of its pid namespace; anywhere
	 * else it reaches the whole machine. */
	if (getpid() != 1)
		_exit(1);
	kill(-1, SIGTERM);
	while (time(NULL) < until) {
		struct timespec step = { 0, 100 * 1000 * 1000 };
		if (waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD)
			break;
		nanosleep(&step, NULL);
	}
	_exit(0); /* the kernel kills what is left in the pid namespace */
}

static void on_signal(int sig) { (void)sig; }

static void run_init(void)
{
	static const int HANDLED[] = { SIGTERM, SIGINT, SIGCHLD };
	struct sigaction sa = { .sa_handler = on_signal };
	sigset_t all;
	/* A pid namespace's init gets only the signals it handles; these are then taken by sigwaitinfo. */
	for (size_t i = 0; i < sizeof HANDLED / sizeof *HANDLED; i++)
		sigaction(HANDLED[i], &sa, NULL);
	sigfillset(&all);
	sigprocmask(SIG_SETMASK, &all, NULL);
	prctl(PR_SET_NAME, "pc-init");
	for (;;) {
		siginfo_t info;
		int sig = sigwaitinfo(&all, &info);
		if (sig == SIGTERM || sig == SIGINT)
			end_all();
		reap();
	}
}

/* pid 1 of the container: sets it up, says so on status, then becomes the init. */
static void run_container(const struct sys_env *env, const struct start_spec *spec, const struct storage_mounts *storage, int status)
{
	struct setup u = { env, spec, -1, storage, 0 };
	if (enter_root(&u, status))
		_exit(1);
	write_inside(&u);
	write_all(status, "OK", 2);
	syscall(SYS_close_range, 0, ~0U, 0);
	int null = open("/dev/null", O_RDWR);
	for (int fd = 0; null >= 0 && fd < 3; fd++)
		dup2(null, fd);
	setsid();
	umask(022);
	run_init();
}

int allow_setuid(const char *rootfs)
{
	return mount(rootfs, rootfs, NULL, MS_BIND, NULL) || mount(NULL, rootfs, NULL, MS_BIND | MS_REMOUNT | MS_NODEV, NULL);
}

/* The setuid rootfs in a mount namespace of the daemon's root; host trials (--rootless) cannot. */
static int prepare_rootfs(const struct sys_env *env, const char *rootfs)
{
	if (env->is_rootless)
		return 0;
	return unshare(CLONE_NEWNS) || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) || allow_setuid(rootfs);
}

/* The first child: joins the cgroup's namespaces after the parent moved it, then forks pid 1. */
static void run_namespace_child(const struct sys_env *env, const struct start_spec *spec, const struct storage_mounts *storage, int to_child,
				int from_child, int status)
{
	char c;
	int flags = CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWCGROUP;
	if (prepare_rootfs(env, spec->rootfs))
		fail_exit(status, "setuid rootfs", 1);
	if (read_all(to_child, &c, 1) || unshare(flags))
		fail_exit(status, "unshare", 1);
	c = 'U';
	if (write_all(from_child, &c, 1) || read_all(to_child, &c, 1) || c != 'M')
		_exit(1);
	if (setresgid(0, 0, 0) || setresuid(0, 0, 0))
		fail_exit(status, "setuid", 1);
	if (setgroups(0, NULL))
		errno = 0; /* denied in host trials */
	pid_t init = fork();
	if (init == 0)
		run_container(env, spec, storage, status);
	write_all(from_child, &init, sizeof init);
	_exit(init < 0);
}

static int join_cgroup(const struct sys_env *env, const char *cgroup_dir, int pid)
{
	char path[PATH_MAX], text[32];
	snprintf(path, sizeof path, "%s/cgroup.procs", cgroup_dir);
	snprintf(text, sizeof text, "%d\n", pid);
	/* Host trials: a plain folder stands in for the cgroup, and the file just keeps the init's pid. */
	int fd = open(path, O_WRONLY | O_CLOEXEC | (env->is_rootless ? O_CREAT | O_TRUNC : 0), 0644);
	int failed = fd < 0 || write_all(fd, text, strlen(text));
	if (fd >= 0)
		close(fd);
	return failed ? -1 : 0;
}

/* Reads "OK" or an error text the container's pid 1 wrote before becoming the init. */
static int read_status(int fd)
{
	char text[ERROR_MAX + 1] = { 0 };
	ssize_t n = read(fd, text, ERROR_MAX);
	if (n == 2 && !memcmp(text, "OK", 2))
		return 0;
	fprintf(stderr, "pc-containerd: start failed: %s\n", n > 0 ? text : "no answer");
	return -1;
}

static int linux_start_init(const struct sys_env *env, const struct start_spec *spec, int *pid)
{
	int to_child[2], from_child[2], status[2];
	if (pipe2(to_child, O_CLOEXEC) || pipe2(from_child, O_CLOEXEC) || pipe2(status, O_CLOEXEC))
		return -1;
	struct storage_mounts storage;
	make_storage_mounts(env, spec, &storage);
	pid_t child = fork();
	if (child == 0) {
		/* The parent's ends: kept open here, a failing parent would leave the child waiting forever. */
		close(to_child[1]), close(from_child[0]), close(status[0]);
		run_namespace_child(env, spec, &storage, to_child[0], from_child[1], status[1]);
	}
	close(to_child[0]), close(from_child[1]), close(status[1]);
	close_storage_mounts(&storage);
	char c = 'G';
	pid_t init = -1;
	int failed = child < 0 || join_cgroup(env, spec->cgroup_dir, child) || write_all(to_child[1], &c, 1) ||
		     read_all(from_child[0], &c, 1) || write_id_maps(env, child, spec->id_base);
	c = 'M';
	failed = failed || write_all(to_child[1], &c, 1) || read_all(from_child[0], &init, sizeof init) || init <= 0;
	close(to_child[1]), close(from_child[0]);
	if (child > 0)
		waitpid(child, NULL, 0);
	failed = failed || read_status(status[0]) || (env->is_rootless && join_cgroup(env, spec->cgroup_dir, init));
	close(status[0]);
	*pid = init;
	return failed ? -1 : 0;
}

/* ---- exec ------------------------------------------------------------------------------- */

static const char *const NAMESPACES[] = { "user", "mnt", "pid", "uts", "ipc", "cgroup" };
#define NS_COUNT (sizeof NAMESPACES / sizeof *NAMESPACES)

static int open_namespaces(int pid, int *fds)
{
	char path[64];
	for (size_t i = 0; i < NS_COUNT; i++) {
		snprintf(path, sizeof path, "/proc/%d/ns/%s", pid, NAMESPACES[i]);
		fds[i] = open(path, O_RDONLY | O_CLOEXEC);
		if (fds[i] < 0)
			return -1;
	}
	return 0;
}

/* The container's own devpts: the pty number is the one programs inside see. */
static int open_pty(const struct exec_spec *spec, int *slave)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/root/dev/pts/ptmx", spec->init_pid);
	int master = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
	int unlock = 0;
	struct winsize ws = { (unsigned short)spec->rows, (unsigned short)spec->cols, 0, 0 };
	if (master < 0 || ioctl(master, TIOCSPTLCK, &unlock) || ioctl(master, TIOCSWINSZ, &ws))
		return master >= 0 ? (close(master), -1) : -1;
	*slave = ioctl(master, TIOCGPTPEER, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (*slave < 0) {
		close(master);
		return -1;
	}
	/* The terminal belongs to the command's user and the container's tty group, as login would leave it. */
	if (!spec->is_rootless && fchown(*slave, spec->id_base + spec->uid, spec->id_base + TTY_GID))
		errno = 0;
	return master;
}

/* execve over the PATH of envp, like a shell would. */
static void exec_command(char *const *argv, char *const *envp)
{
	const char *path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
	for (char *const *e = envp; *e; e++)
		path = !strncmp(*e, "PATH=", 5) ? *e + 5 : path;
	if (strchr(argv[0], '/')) {
		execve(argv[0], argv, envp);
		return;
	}
	int saved = ENOENT;
	for (const char *dir = path; *dir;) {
		size_t len = strcspn(dir, ":");
		char full[PATH_MAX];
		snprintf(full, sizeof full, "%.*s/%s", (int)len, len ? dir : ".", argv[0]);
		execve(full, argv, envp);
		saved = errno == ENOENT || errno == ENOTDIR ? saved : errno;
		dir += len + (dir[len] == ':');
	}
	errno = saved;
}

static void set_groups(const struct exec_spec *spec)
{
	static char text[1 << 16];
	unsigned gids[32];
	int n = 0;
	char name[64] = "";
	if (spec->uid && !read_text_file("/etc/passwd", text, sizeof text))
		find_user_with_uid(text, spec->uid, name, sizeof name);
	if (*name && !read_text_file("/etc/group", text, sizeof text))
		n = find_member_gids(text, name, gids, 32);
	gid_t list[34];
	list[0] = spec->gid;
	for (int i = 0; i < n; i++)
		list[i + 1] = gids[i];
	/* Reaches the external volumes that are bound as they are (README, "External storage"). */
	size_t count = (size_t)n + 1;
	if (!spec->is_rootless)
		list[count++] = CONTAINER_MEDIA_RW_GID;
	if (setgroups(count, list))
		errno = 0; /* denied in host trials */
}

/* An app's output (exec with "log", PROTOCOL.md): appended to its log, cut when it has grown past EXEC_LOG_MAX.
 * Opened as the user, so a link or a file of another user there is never written; any failure leaves /dev/null. */
#define EXEC_LOG_MAX (64 * 1024)
static void open_output_log(const struct exec_spec *spec)
{
	if (spec->use_pty || !spec->log_path)
		return;
	int fd = open(spec->log_path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
	struct stat st;
	if (fd < 0)
		return;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == spec->uid) {
		if (st.st_size > EXEC_LOG_MAX && ftruncate(fd, 0))
			errno = 0;
		dprintf(fd, "pc-containerd: exec");
		for (int i = 0; spec->argv[i]; i++)
			dprintf(fd, " %s", spec->argv[i]);
		dprintf(fd, "\n");
		dup2(fd, STDOUT_FILENO);
		dup2(fd, STDERR_FILENO);
	}
	close(fd);
}

/* The command's process, already inside every namespace: terminal, ids, folder, then exec. */
static void run_command(const struct exec_spec *spec, int slave, int status)
{
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	signal(SIGCHLD, SIG_DFL);
	setsid();
	/* init gives the daemon umask 077; a login gives the container's programs 022, or files they write (dnf's
	 * state in /usr/lib/sysimage) are unreadable to the other users. */
	umask(022);
	int in = slave >= 0 ? slave : open("/dev/null", O_RDWR | O_CLOEXEC);
	if (slave >= 0)
		ioctl(slave, TIOCSCTTY, 0);
	for (int fd = 0; in >= 0 && fd < 3; fd++)
		dup2(in, fd);
	/* Nothing of the daemon's (its listening socket) reaches the command. */
	syscall(SYS_close_range, 3, ~0U, CLOSE_RANGE_CLOEXEC);
	set_groups(spec);
	if (setresgid(spec->gid, spec->gid, spec->gid) || setresuid(spec->uid, spec->uid, spec->uid))
		fail_exit(status, "setuid", 127);
	open_output_log(spec);
	if (chdir(spec->cwd) && chdir("/"))
		errno = 0;
	exec_command(spec->argv, spec->envp);
	report_error(status, spec->argv[0]);
	_exit(127);
}

static void run_entering_child(const struct sys_env *env, const struct exec_spec *spec, int slave, int status, int report)
{
	int ns[NS_COUNT];
	if (!env->is_rootless && join_cgroup(env, spec->cgroup_dir, (int)syscall(SYS_getpid)))
		errno = 0; /* stats miss it, nothing else */
	if (open_namespaces(spec->init_pid, ns))
		fail_exit(status, "namespaces", 1);
	for (size_t i = 0; i < NS_COUNT; i++)
		if (setns(ns[i], 0))
			fail_exit(status, NAMESPACES[i], 1);
	pid_t pid = fork();
	if (pid == 0)
		run_command(spec, slave, status);
	write_all(report, &pid, sizeof pid);
	_exit(0);
}

static int linux_exec_in(const struct sys_env *env, const struct exec_spec *spec, int *pty, int *pid, char *error, size_t cap)
{
	int status[2], report[2], slave = -1;
	*pty = spec->use_pty ? open_pty(spec, &slave) : -1;
	if ((spec->use_pty && *pty < 0) || pipe2(status, O_CLOEXEC) || pipe2(report, O_CLOEXEC)) {
		snprintf(error, cap, "pty: %s", strerror(errno));
		return -1;
	}
	pid_t child = fork();
	if (child == 0)
		run_entering_child(env, spec, slave, status[1], report[1]);
	close(status[1]), close(report[1]);
	if (slave >= 0)
		close(slave);
	pid_t host_pid = -1;
	int failed = child < 0 || read_all(report[0], &host_pid, sizeof host_pid);
	if (child > 0)
		waitpid(child, NULL, 0);
	ssize_t n = read(status[0], error, cap - 1);
	close(status[0]), close(report[0]);
	error[n > 0 ? n : 0] = 0;
	failed = failed || n > 0;
	*pid = failed ? -1 : find_ns_pid(env->proc, host_pid);
	if (failed && *pty >= 0)
		close(*pty), *pty = -1;
	return failed ? -1 : 0;
}

/* ---- the Android shell ---------------------------------------------------------------- */

/* What adb shell gives: the shell user (2000) with adbd's groups (adb, log, input, inet, Bluetooth,
 * storage, network stats, readproc, uhid), in SELinux's shell domain. With Rooted debugging on in
 * Developer options (on a userdebug or eng build) it is root in the su domain, as adb shell is after adb root:
 * the image has no su and no adb client. The environment is the daemon's, from init: PATH,
 * BOOTCLASSPATH and the rest, which am, pm and cmd need. */
#define SHELL_PROGRAM "/system/bin/sh"
#define SHELL_HOME "/data/local/tmp"
#define AID_SHELL 2000
#define ROOT_DEBUGGING_STATE "/data/adbroot/enabled"
static const gid_t SHELL_GROUPS[] = { 1004, 1007, 1011, 1015, 1028, 1078, 1079, 3001, 3002, 3003, 3006, 3009, 3011 };

/* Rooted debugging's own state, which only its root service (adb_root) writes, and not
 * service.adb.root: adbd sets that only for an adb root from another computer, and the shell user can
 * set it too. Anything but "1", or a user build, is off. */
static int is_root_debugging(void)
{
#ifdef __ANDROID__
	/* ro.build.type and not ro.debuggable, which LineageOS leaves at 0 on userdebug builds too. */
	char type[PROP_VALUE_MAX] = "";
	__system_property_get("ro.build.type", type);
	if (!*type || !strcmp(type, "user"))
		return 0;
#endif
	/* Only root makes that file: a regular file of root's that no one else may write. Non-blocking, so a
	 * FIFO in its place cannot hang the daemon. */
	char state[8] = "";
	struct stat st;
	int fd = open(ROOT_DEBUGGING_STATE, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return 0;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != 0 || (st.st_mode & 022)) {
		close(fd);
		return 0;
	}
	ssize_t n = read(fd, state, sizeof state - 1);
	close(fd);
	return n > 0 && state[0] == '1' && (n == 1 || state[1] == '\n');
}

#define USER_FLAG_ADMIN 0x2
#define USER_FLAG_GUEST 0x4

static ssize_t read_all_upto(int fd, unsigned char *buf, size_t cap)
{
	size_t used = 0;
	ssize_t n;
	while (used < cap && (n = read(fd, buf + used, cap - used)) > 0)
		used += (size_t)n;
	return (ssize_t)used;
}

/* ---- who may have root: the user's own file, /data/system/users/<id>.xml ---------------- */

/* Only the system writes that file, and the attributes of its first tag, <user id flags type ...>, are
 * the system's own: the name the person chose comes later, as element text. The file is binary XML (ABX)
 * on current releases and text XML before; both are read here, the first tag only. Any doubt is "no". */
#define USERS_DIR "/data/system/users"
#define USER_FILE_MAX 65536
#define GUEST_TYPE "android.os.usertype.full.GUEST"

struct user_head {
	int has_id, has_flags;
	long id;
	unsigned long flags;
	char type[96];
};

struct abx {
	const unsigned char *p, *end;
	struct { const unsigned char *s; unsigned n; } pool[1024];
	unsigned pooled;
};

static int abx_bytes(struct abx *x, size_t n, const unsigned char **out)
{
	if ((size_t)(x->end - x->p) < n)
		return -1;
	*out = x->p;
	x->p += n;
	return 0;
}

static int abx_u16(struct abx *x, unsigned *v)
{
	const unsigned char *b;
	if (abx_bytes(x, 2, &b))
		return -1;
	*v = (unsigned)b[0] << 8 | b[1];
	return 0;
}

static int abx_u32(struct abx *x, unsigned long *v)
{
	const unsigned char *b;
	if (abx_bytes(x, 4, &b))
		return -1;
	*v = (unsigned long)b[0] << 24 | (unsigned long)b[1] << 16 | (unsigned long)b[2] << 8 | b[3];
	return 0;
}

static int abx_string(struct abx *x, const unsigned char **s, unsigned *n)
{
	return abx_u16(x, n) || abx_bytes(x, *n, s) ? -1 : 0;
}

static int abx_interned(struct abx *x, const unsigned char **s, unsigned *n)
{
	unsigned index;
	if (abx_u16(x, &index))
		return -1;
	if (index != 0xffff) {
		if (index >= x->pooled)
			return -1;
		*s = x->pool[index].s, *n = x->pool[index].n;
		return 0;
	}
	if (abx_string(x, s, n) || x->pooled >= sizeof x->pool / sizeof *x->pool)
		return -1;
	x->pool[x->pooled].s = *s, x->pool[x->pooled].n = *n, x->pooled++;
	return 0;
}

enum { ABX_NULL = 1, ABX_STRING, ABX_INTERNED, ABX_HEX, ABX_BASE64, ABX_INT, ABX_INT_HEX, ABX_LONG, ABX_LONG_HEX,
       ABX_FLOAT, ABX_DOUBLE, ABX_TRUE, ABX_FALSE };

/* One value of the given type: its text (strings) or its number (ints); others are skipped. */
static int abx_value(struct abx *x, int type, const unsigned char **s, unsigned *n, unsigned long *num, int *is_num)
{
	const unsigned char *skip;
	*s = NULL, *n = 0, *is_num = 0;
	switch (type) {
	case ABX_NULL: case ABX_TRUE: case ABX_FALSE: return 0;
	case ABX_STRING: return abx_string(x, s, n);
	case ABX_INTERNED: return abx_interned(x, s, n);
	case ABX_HEX: case ABX_BASE64: { unsigned len; return abx_u16(x, &len) || abx_bytes(x, len, &skip) ? -1 : 0; }
	case ABX_INT: case ABX_INT_HEX: *is_num = 1; return abx_u32(x, num);
	case ABX_FLOAT: return abx_bytes(x, 4, &skip);
	case ABX_LONG: case ABX_LONG_HEX: case ABX_DOUBLE: return abx_bytes(x, 8, &skip);
	default: return -1;
	}
}

static int is_name(const unsigned char *s, unsigned n, const char *want)
{
	return s && n == strlen(want) && !memcmp(s, want, n);
}

static int read_user_head_abx(const unsigned char *data, size_t size, struct user_head *h)
{
	static struct abx x;
	memset(&x, 0, sizeof x);
	x.p = data + 4, x.end = data + size;
	int in_user = 0;
	while (x.p < x.end) {
		int token = *x.p & 0x0f, type = *x.p >> 4;
		x.p++;
		const unsigned char *s, *vs;
		unsigned n, vn;
		unsigned long num;
		int is_num;
		if (token == 15) { /* attribute */
			if (abx_interned(&x, &s, &n) || abx_value(&x, type, &vs, &vn, &num, &is_num))
				return -1;
			if (!in_user)
				continue;
			if (is_name(s, n, "id") && is_num)
				h->has_id = 1, h->id = (long)(int)num;
			else if (is_name(s, n, "flags") && is_num)
				h->has_flags = 1, h->flags = num;
			else if (is_name(s, n, "type") && vs && vn < sizeof h->type)
				memcpy(h->type, vs, vn), h->type[vn] = 0;
			continue;
		}
		if (in_user)
			return 0; /* the first tag's attributes end here */
		if (token == 2) { /* start tag */
			if (abx_interned(&x, &s, &n))
				return -1;
			if (!is_name(s, n, "user"))
				return -1;
			in_user = 1;
		} else if (token == 0 || token == 1) {
			continue; /* start or end of document: no data */
		} else if (abx_value(&x, type, &vs, &vn, &num, &is_num)) {
			return -1;
		}
	}
	return in_user ? 0 : -1;
}

/* Text XML: the first <user ...> tag, up to its first '>'. */
static int read_user_head_text(const char *data, struct user_head *h)
{
	const char *tag = strstr(data, "<user ");
	const char *close = tag ? strchr(tag, '>') : NULL;
	if (!close)
		return -1;
	const char *names[] = { " id=\"", " flags=\"", " type=\"" };
	for (int i = 0; i < 3; i++) {
		const char *at = strstr(tag, names[i]);
		if (!at || at > close)
			continue;
		at += strlen(names[i]);
		const char *q = strchr(at, '"');
		if (!q || q > close)
			return -1;
		char value[96];
		size_t len = (size_t)(q - at);
		if (len >= sizeof value)
			return -1;
		memcpy(value, at, len), value[len] = 0;
		char *rest;
		if (i == 0)
			h->id = strtol(value, &rest, 10), h->has_id = *value && !*rest;
		else if (i == 1)
			h->flags = strtoul(value, &rest, 10), h->has_flags = *value && !*rest;
		else
			memcpy(h->type, value, len + 1);
	}
	return 0;
}

#define USER_FLAG_ADMIN 0x2
#define USER_FLAG_GUEST 0x4

/* User 0, or an administrator that is not a guest, by its own file. */
static int may_have_root(unsigned user)
{
	if (user == 0)
		return 1;
	static unsigned char data[USER_FILE_MAX + 1];
	char path[64];
	struct stat st;
	snprintf(path, sizeof path, USERS_DIR "/%u.xml", user);
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return 0;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (st.st_uid != 0 && st.st_uid != 1000) || st.st_size > USER_FILE_MAX) {
		close(fd);
		return 0;
	}
	ssize_t size = read_all_upto(fd, data, USER_FILE_MAX);
	close(fd);
	if (size < 8)
		return 0;
	data[size] = 0;
	struct user_head h;
	memset(&h, 0, sizeof h);
	int failed = !memcmp(data, "ABX\0", 4) ? read_user_head_abx(data, (size_t)size, &h)
					       : read_user_head_text((const char *)data, &h);
	return !failed && h.has_id && h.id == (long)user && h.has_flags && (h.flags & USER_FLAG_ADMIN) &&
	       !(h.flags & USER_FLAG_GUEST) && strcmp(h.type, GUEST_TYPE);
}

/* 0 when the next exec runs in that SELinux domain. */
static int set_exec_domain(const char *context)
{
	int attr = open("/proc/thread-self/attr/exec", O_WRONLY | O_CLOEXEC);
	if (attr < 0)
		return -1;
	int failed = write(attr, context, strlen(context)) < 0;
	close(attr);
	return failed ? -1 : 0;
}

/* 1 for a root shell; 0 for the shell user. A root shell only in the su domain: never root in another. */
static int enter_shell_user(int status, int root_allowed)
{
	if (root_allowed) {
		if (!set_exec_domain("u:r:su:s0"))
			return 1;
		dprintf(STDERR_FILENO, "Rooted debugging is on, but the root shell could not start: shell user.\r\n");
	}
	/* Refused without SELinux or without the policy: the shell still runs, in the daemon's domain. */
	if (set_exec_domain("u:r:shell:s0"))
		errno = 0;
	if (setgroups(sizeof SHELL_GROUPS / sizeof *SHELL_GROUPS, SHELL_GROUPS) && geteuid() == 0)
		fail_exit(status, "setgroups", 127);
	if (geteuid() == 0 && (setresgid(AID_SHELL, AID_SHELL, AID_SHELL) || setresuid(AID_SHELL, AID_SHELL, AID_SHELL)))
		fail_exit(status, "setuid", 127);
	return 0;
}

static void run_android_shell(int slave, int status, int root_allowed)
{
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	signal(SIGCHLD, SIG_DFL);
	setsid();
	ioctl(slave, TIOCSCTTY, 0);
	for (int fd = 0; fd < 3; fd++)
		dup2(slave, fd);
	syscall(SYS_close_range, 3, ~0U, CLOSE_RANGE_CLOEXEC);
	int root = enter_shell_user(status, root_allowed);
	if (chdir(SHELL_HOME) && chdir("/"))
		errno = 0;
	setenv("HOME", SHELL_HOME, 1);
	setenv("TERM", "xterm-256color", 1);
	setenv("USER", root ? "root" : "shell", 1);
	/* The window's title says which shell it is (OSC 0). */
	dprintf(STDOUT_FILENO, "\033]0;%s\007", root ? "Android shell (root)" : "Android shell");
	char *argv[] = { "sh", NULL };
	execv(SHELL_PROGRAM, argv);
	report_error(status, SHELL_PROGRAM);
	_exit(127);
}

/* The shell's parent leaves right away, so the shell is init's child and never a zombie of this process. */
static void run_shell_parent(int slave, int status, int report, int root_allowed)
{
	pid_t pid = fork();
	if (pid == 0)
		run_android_shell(slave, status, root_allowed);
	write_all(report, &pid, sizeof pid);
	_exit(0);
}

static int open_host_pty(const struct sys_env *env, int rows, int cols, int *slave)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/ptmx", env->dev);
	int master = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
	int unlock = 0;
	struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
	if (master < 0 || ioctl(master, TIOCSPTLCK, &unlock) || ioctl(master, TIOCSWINSZ, &ws))
		return master >= 0 ? (close(master), -1) : -1;
	*slave = ioctl(master, TIOCGPTPEER, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (*slave < 0) {
		close(master);
		return -1;
	}
	/* The terminal belongs to the shell user, as adbd leaves it. */
	if (geteuid() == 0 && fchown(*slave, AID_SHELL, AID_SHELL))
		errno = 0;
	return master;
}

static int linux_android_shell(const struct sys_env *env, unsigned user, int rows, int cols, int *pty, int *pid, char *error,
			       size_t cap)
{
	int status[2], report[2], slave = -1;
	/* Decided here, before the fork: the option's state and who asked. */
	int root_allowed = is_root_debugging() && may_have_root(user);
	*pty = open_host_pty(env, rows, cols, &slave);
	if (*pty < 0 || pipe2(status, O_CLOEXEC) || pipe2(report, O_CLOEXEC)) {
		snprintf(error, cap, "pty: %s", strerror(errno));
		if (*pty >= 0)
			close(*pty), close(slave), *pty = -1;
		return -1;
	}
	pid_t child = fork();
	if (child == 0)
		run_shell_parent(slave, status[1], report[1], root_allowed);
	close(status[1]), close(report[1]), close(slave);
	pid_t shell = -1;
	int failed = child < 0 || read_all(report[0], &shell, sizeof shell);
	if (child > 0)
		waitpid(child, NULL, 0);
	/* Empty once the shell's exec closed the pipe; an error message otherwise. */
	ssize_t n = read(status[0], error, cap - 1);
	close(status[0]), close(report[0]);
	error[n > 0 ? n : 0] = 0;
	failed = failed || n > 0;
	*pid = failed ? -1 : shell;
	if (failed)
		close(*pty), *pty = -1;
	return failed ? -1 : 0;
}

/* ---- the rest ------------------------------------------------------------------------- */

/* Only one real process: as root, kill(-1) signals every process on the machine, kill(0) the caller's
 * group and kill(1) the host's init. */
static int linux_send_signal(int pid, int sig)
{
	if (pid <= 1)
		return errno = EINVAL, -1;
	return kill(pid, sig);
}

/* pidfd_open and pidfd_send_signal by number: older C libraries have no wrappers. */
#ifndef __NR_pidfd_send_signal
#define __NR_pidfd_send_signal 424
#endif
#ifndef __NR_pidfd_open
#define __NR_pidfd_open 434
#endif

static int linux_open_process(int pid)
{
	if (pid <= 1)
		return errno = EINVAL, -1;
	return (int)syscall(__NR_pidfd_open, pid, 0);
}

static int linux_signal_process(int handle, int sig)
{
	return (int)syscall(__NR_pidfd_send_signal, handle, sig, NULL, 0);
}

/* A pidfd becomes readable when its process ends. */
static int linux_wait_process(int handle, int ms)
{
	struct pollfd p = { .fd = handle, .events = POLLIN };
	return poll(&p, 1, ms) > 0;
}

static int linux_chown_at(void *ctx, int dirfd, const char *name, unsigned uid, unsigned gid)
{
	(void)ctx;
	return fchownat(dirfd, name, uid, gid, AT_SYMLINK_NOFOLLOW | (*name ? 0 : AT_EMPTY_PATH));
}

/* Host trials cannot give files away: owners stay the daemon's user. */
static int keep_owner(void *ctx, int dirfd, const char *name, unsigned uid, unsigned gid)
{
	(void)ctx, (void)dirfd, (void)name, (void)uid, (void)gid;
	return 0;
}

static int linux_set_window_size(int fd, int rows, int cols)
{
	struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
	return ioctl(fd, TIOCSWINSZ, &ws);
}

static void linux_sleep_ms(int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

const struct sys_env *linux_sys_env(void)
{
	static const struct sys_env env = { "/data/linux", "/data/media", "/data/misc/pc-wayland", "/sys/fs/cgroup",
					    "/proc", "/dev", "/data/system/packages.list", 0, "/system_ext/pc-x11", "/mnt/media_rw", "/sys",
					    "/apex/com.android.tzdata/etc/tz/tzdata", "/system/fonts", "/product/fonts" };
	return &env;
}

const struct sys_ops *linux_sys_ops(void)
{
	static const struct sys_ops ops = { linux_start_init, linux_exec_in, linux_send_signal, linux_chown_at,
					    linux_set_window_size, linux_sleep_ms, linux_android_shell, linux_sync_media, linux_sync_nodes,
					    linux_sync_vpn, linux_open_process, linux_signal_process, linux_wait_process };
	return &ops;
}

const struct sys_ops *linux_rootless_sys_ops(void)
{
	static const struct sys_ops ops = { linux_start_init, linux_exec_in, linux_send_signal, keep_owner,
					    linux_set_window_size, linux_sleep_ms, linux_android_shell, linux_sync_media, linux_sync_nodes,
					    NULL, linux_open_process, linux_signal_process, linux_wait_process };
	return &ops;
}
