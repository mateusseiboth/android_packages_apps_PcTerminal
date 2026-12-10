/*
 * The device nodes the containers hold (README, "USB devices and drives"): who holds what, the clean-up when a
 * device goes away, the partitions that come and go with a disk, and the watcher's inputs (kernel uevents, a
 * partition table to read again after a program wrote it).
 */
#pragma once
#include "devices.h"
#include "server.h"

#define HOLDERS_MAX 256

struct node_holder {
	unsigned user;
	char container[32];
	char path[NODE_PATH_MAX];
};

/* Every device node every running container of every user holds; their number. */
int find_node_holders(const struct server *s, struct node_holder *out, int max);
/* An exclusive lock on the daemon's data folder: one change of the containers' nodes at a time. -1 when it
 * cannot be taken; close the fd to let go. */
int lock_nodes(const struct sys_env *env);
/* Tells the watcher that a container's nodes changed (it has no other way to hear of a request). */
void notify_nodes_changed(const struct sys_env *env);
/* Whether the container's own file of a node is the one of a host node that is gone (its link count is 0). */
int is_node_gone(const struct sys_env *env, int init_pid, const char *path);
/* Brings the nodes of one running container up to date: detaches the ones whose device is gone, attaches the
 * partitions a held disk has now. */
void refresh_nodes(const struct sys_env *env, const struct sys_ops *ops, int init_pid, unsigned id_base);

/* The watcher's inputs. Each returns a negative fd when it cannot be had (poll ignores it). */
int open_uevent_socket(void);
/* Reads the pending kernel events; 1 when one was about USB or block devices. */
int read_device_events(int fd);
/* inotify on the disks containers hold and on the marker of notify_nodes_changed. */
int open_rescan_watch(const struct sys_env *env);
/* Reads the partition table of each held disk that a program closed after writing (what udev does for the
 * nodes it watches): the kernel only takes BLKRRPART from the real root, which a container does not have. */
void handle_rescans(const struct sys_env *env, int fd);
