/*
 * Android's external volumes (USB sticks, SD cards) in the running containers (README, "External storage").
 * vold mounts each at <external_root>/<name>; every container shows it at /media/<name>, id-mapped to the
 * person's account, and loses it again when vold unmounts it.
 */
#pragma once
#include "server.h"

#define MEDIA_DIR "/media"
#define MEDIA_NAME_MAX 64
#define MEDIA_MAX 16

struct media_set {
	int count;
	char names[MEDIA_MAX][MEDIA_NAME_MAX];
};

/* The names of the mounts that sit right below dir in a mountinfo text (names with odd characters are left out). */
void read_media_set(const char *mountinfo, const char *dir, struct media_set *out);
/* Brings /media of one running container up to date with the volumes the host has now. */
void sync_media(const struct sys_env *env, const struct sys_ops *ops, int init_pid, unsigned id_base);
/* Never returns: waits for mount changes of the host and syncs every running container (its own process). */
void watch_media(const struct server *s);
/* The mount point (fifth field) of a mountinfo line and its end in *end; NULL on a short line. */
const char *find_mount_point(const char *line, const char **end);
