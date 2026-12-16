/*
 * What a container gets mounted before pivot_root, in order (README, "Sharing"). Targets are paths inside
 * the container; sources are host paths. sysops_linux.c carries the plan out.
 */
#pragma once
#include <stddef.h>

#define MOUNT_STEPS_MAX 32 /* build_mount_plan makes 29 at most */

enum mount_kind {
	MOUNT_PROC,    /* a proc of the container's pid namespace */
	MOUNT_SYSFS,   /* the host's /sys, read-only */
	MOUNT_CGROUP2, /* cgroup2 seen from the container's cgroup namespace */
	MOUNT_TMPFS,
	MOUNT_DEVPTS,  /* a new devpts instance: the container's own ptys */
	MOUNT_MQUEUE,
	MOUNT_BIND,
	MOUNT_RBIND,
	MOUNT_SYMLINK, /* source is the link's text */
	MOUNT_STORAGE, /* the person's storage, id-mapped to the container's user when the kernel can */
};

struct mount_step {
	enum mount_kind kind;
	char source[256];
	char target[128];
	char options[96];
	unsigned long flags;
	int is_optional; /* skipped when the source is missing */
	int is_file;     /* the target is a file (a device node) */
};

struct plan_input {
	const char *dev;          /* /dev */
	const char *media_root;   /* /data/media */
	const char *wayland_root; /* /data/misc/pc-wayland */
	unsigned user_id;
	const char *user;
	const char *x11_bundle;   /* /system_ext/pc-x11, or NULL */
	int has_external;         /* a /media for Android's external volumes (sync_media attaches them) */
	const char *system_fonts; /* /system/fonts, or NULL */
	const char *product_fonts;
	const char *own_home; /* host folder of the container's own home (build_own_home_path), or NULL: the home is the storage */
};

/* Where Android's storage is inside a container with its own home. */
#define ANDROID_STORAGE_TARGET "/mnt/android"

/* <media_root>/<user_id>/linux/<name>/home: in the person's storage, so Android shows it at linux/<name>/home. */
void build_own_home_path(const char *media_root, unsigned user_id, const char *name, char *out, size_t cap);

/* Where Android's fonts are in every container (container_files.c adds them to fontconfig). */
#define FONTS_ROOT "/run/pc-fonts"

/* The number of steps, or -1 when they do not fit in max. */
int build_mount_plan(const struct plan_input *in, struct mount_step *steps, int max);
