/*
 * The host's USB devices and USB disks that a container can be given (README, "USB devices and drives"), read
 * from sysfs, and the device nodes a container already holds, read from its mount table.
 */
#pragma once
#include <limits.h>
#include <stddef.h>

#include "sysops.h"

#define USB_DEVICES_MAX 64
#define DISKS_MAX 16
#define DISK_PARTS_MAX 16
#define NODE_PATH_MAX 40
#define NODES_MAX 64
#define MOUNTINFO_MAX (1 << 20)

struct usb_device {
	int bus, dev;
	char vendor[8], product[8]; /* hexadecimal ids: "1a86", "5512" */
	char name[96];              /* the product string, else the maker's, else vendor:product */
	char syspath[512];          /* the resolved sysfs folder */
	int is_storage;             /* has a mass storage interface */
};

struct disk_part {
	char name[16];
	unsigned major, minor;
};

struct usb_disk {
	char name[16]; /* the kernel's name: sda */
	unsigned major, minor;
	unsigned long long bytes;
	char model[64];
	char syspath[512];
	int part_count;
	struct disk_part parts[DISK_PARTS_MAX];
};

/* The device nodes a container holds: /dev/bus/usb/BBB/DDD and /dev/sdX, /dev/sdXN. */
struct node_set {
	int count;
	char paths[NODES_MAX][NODE_PATH_MAX];
};

/* sd followed by one to three letters. */
int is_disk_name(const char *name);
/* A disk name followed by one to three digits. */
int is_part_name(const char *name);
/* "/dev/bus/usb/001/004" */
void build_usb_node_path(int bus, int dev, char *out, size_t cap);

/* The USB devices that are not hubs, sorted by bus and address; their number. */
int list_usb_devices(const struct sys_env *env, struct usb_device *out, int max);
int find_usb_device(const struct sys_env *env, int bus, int dev, struct usb_device *out);
/* The disks on USB, sorted by name. */
int list_usb_disks(const struct sys_env *env, struct usb_disk *out, int max);
int find_usb_disk(const struct sys_env *env, const char *name, struct usb_disk *out);
/* The disk sits below the device in sysfs. */
int is_disk_of_device(const struct usb_disk *disk, const struct usb_device *device);

/* The mount table (a /proc/<pid>/mountinfo text) of the daemon, or of the container whose init is pid. */
int read_host_mountinfo(const struct sys_env *env, char *out, size_t cap);
int read_guest_mountinfo(const struct sys_env *env, int init_pid, char *out, size_t cap);
/* Android has the disk or one of its partitions mounted (a mount of one of their device numbers). */
int is_disk_mounted(const char *mountinfo, const struct usb_disk *disk);
/* A mount of the disk's file systems in the container (a FUSE driver on /dev/sdX1). */
int has_disk_mounts(const char *mountinfo, const char *disk);
/* The mount points in a mountinfo text that are device nodes. */
void read_node_mounts(const char *mountinfo, struct node_set *out);
/* "/dev/sda" and "/dev/sda1" belong to disk sda. */
int is_node_of_disk(const char *path, const char *disk);
int is_disk_node(const char *path);
