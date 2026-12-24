/*
 * Where pc-containerd looks (sys_env) and the privileged calls it makes (sys_ops). The device uses the real
 * paths and linux_sys_ops(); the host tests point the paths at a temporary tree and use a fake.
 */
#pragma once
#include <stddef.h>

#include "mounts.h"

struct sys_env {
	const char *data_root;     /* /data/linux */
	const char *media_root;    /* /data/media */
	const char *wayland_root;  /* /data/misc/pc-wayland */
	const char *cgroup_root;   /* /sys/fs/cgroup */
	const char *proc;          /* /proc */
	const char *dev;           /* /dev */
	const char *packages_list; /* /data/system/packages.list */
	/* Host trials as a normal user (README, "Host trials"): only container id 0 is mapped, to the
	 * daemon's own uid, and nothing needs root. */
	int is_rootless;
	const char *x11_bundle;    /* /system_ext/pc-x11: X11 and dbus for distros without them */
	const char *external_root; /* /mnt/media_rw: where vold mounts USB sticks and SD cards; NULL: no external storage */
	const char *sys;           /* /sys: the USB devices and block disks that can be shared; NULL: none */
	const char *tzdata;        /* Android's time zones (bionic's tzdata); NULL: none */
	const char *system_fonts;  /* /system/fonts, bound read-only in every container; NULL: none */
	const char *product_fonts; /* /product/fonts */
};

struct start_spec {
	const char *name;       /* also the host name */
	const char *rootfs;     /* host path */
	const char *cgroup_dir; /* made by the caller */
	const char *user;       /* the person's account inside */
	unsigned id_base;       /* host id of container id 0 */
	unsigned storage_uid;   /* host owner of the person's files (MediaProvider); 0 when unknown */
	const struct mount_step *plan;
	int plan_count;
	const char *resolv_conf; /* text for /etc/resolv.conf, or NULL to leave it */
	int is_own_home;         /* the home is the container's own: no Android folder names in it, /etc/skel as its start */
};

/* A running container the daemon acts on: its external volumes are brought up to date (README, "External
 * storage") and device nodes are attached to it (README, "USB devices and drives"). */
struct media_spec {
	int init_pid; /* host pid of the container's init */
	unsigned id_base;
};

/* A device node of the host (a USB device, a disk or a partition) and where the container gets it. */
struct node_spec {
	const char *source; /* host path, e.g. /dev/bus/usb/001/004 or /dev/block/sda */
	const char *target; /* path inside the container, e.g. the same or /dev/sda */
};

struct exec_spec {
	int init_pid;           /* host pid of the container's init */
	const char *cgroup_dir;
	char *const *argv;      /* argv[0] without '/' is looked up in the PATH of envp */
	char *const *envp;
	const char *cwd;
	unsigned uid, gid;      /* inside the container */
	int use_pty, rows, cols;
	unsigned id_base;       /* host id of container id 0 */
	int is_rootless;
	/* Without a pty: stdout and stderr appended to this file of the container (opened as the command's user),
	 * else /dev/null. NULL: /dev/null. */
	const char *log_path;
};

struct sys_ops {
	/* Starts the container's init (namespaces, mounts, pivot_root, cgroup) and waits until it is ready. */
	int (*start_init)(const struct sys_env *env, const struct start_spec *spec, int *pid);
	/* Runs a command in the container; *pty is the master (or -1), *pid its pid inside the container. */
	int (*exec_in)(const struct sys_env *env, const struct exec_spec *spec, int *pty, int *pid, char *error, size_t cap);
	int (*send_signal)(int pid, int sig);
	/* lchown of name in dirfd ("" is dirfd itself); ctx is unused by the device. */
	int (*chown_at)(void *ctx, int dirfd, const char *name, unsigned uid, unsigned gid);
	int (*set_window_size)(int fd, int rows, int cols);
	void (*sleep_ms)(int ms);
	/* A shell on Android itself as the shell user, the one adb shell gives (su takes it to root): *pty is
	 * the master, *pid its pid. */
	/* user: the Android user who asked (root only for user 0 and administrators, with Rooted debugging on). */
	int (*android_shell)(const struct sys_env *env, unsigned user, int rows, int cols, int *pty, int *pid, char *error, size_t cap);
	/* Attaches the volumes named in attach (vold's, below env->external_root) at /media/<name> of the
	 * container and lazily detaches the ones named in detach. */
	int (*sync_media)(const struct sys_env *env, const struct media_spec *spec, const char *const *attach, int attach_count,
			  const char *const *detach, int detach_count);
	/* Attaches host device nodes in the container, each id-mapped so the container's user owns it (the node
	 * on the host keeps its owner and mode), and lazily detaches the nodes at the paths in detach. */
	int (*sync_nodes)(const struct sys_env *env, const struct media_spec *spec, const struct node_spec *attach, int attach_count,
			  const char *const *detach, int detach_count);
	/* Moves the user's containers' uid range from the network old_id (0: none) to new_id (0: none), netd's
	 * `network users`, so their traffic follows the VPN of that network. NULL when the host cannot. Not an error
	 * when old_id is already gone; -1 when new_id could not be given the range. */
	int (*sync_vpn)(const struct sys_env *env, unsigned user, long long old_id, long long new_id);
	/* A host process by a handle that stays the same process when its pid is reused (pidfd): open_process is the
	 * handle or -1 (gone); signal_process 0, or -1 when that process is gone; wait_process 1 when it ended within
	 * ms. The handle is closed with close(). */
	int (*open_process)(int pid);
	int (*signal_process)(int handle, int sig);
	int (*wait_process)(int handle, int ms);
};

int linux_sync_vpn(const struct sys_env *env, unsigned user, long long old_id, long long new_id);
const struct sys_env *linux_sys_env(void);
const struct sys_ops *linux_sys_ops(void);
/* Host trials: files keep the daemon user as owner. */
const struct sys_ops *linux_rootless_sys_ops(void);
int linux_sync_nodes(const struct sys_env *env, const struct media_spec *spec, const struct node_spec *attach, int attach_count,
		     const char *const *detach, int detach_count);
struct mount_attr;
/* mount_setattr on a detached mount (by its fd). */
int set_mount_attr(int tree, struct mount_attr *attr);
/* The ids new files get (setfsuid/setfsgid): a container's tmpfs only takes folders and files of an id it has. */
void set_fs_ids(unsigned id);
int linux_sync_media(const struct sys_env *env, const struct media_spec *spec, const char *const *attach, int attach_count,
		     const char *const *detach, int detach_count);/* A user namespace that only maps (inside -> outside), for id-mapped mounts. Its fd, or -1. */
int make_idmap_userns(unsigned uid_inside, unsigned gid_inside, unsigned outside);

/* Binds rootfs over itself with setuid allowed (sudo, su), as /data is nosuid. Run in a mount namespace
 * of its own as real root, before the user namespace, which then locks the mount that way. */
int allow_setuid(const char *rootfs);


