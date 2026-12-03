#define _GNU_SOURCE
#include "devices.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "media.h"
#include "util.h"

#define USB_NODE_PREFIX "/dev/bus/usb/"
#define USB_NODE_LEN 20 /* "/dev/bus/usb/001/004" */

static int is_lower(char c) { return c >= 'a' && c <= 'z'; }

static int is_digit(char c) { return c >= '0' && c <= '9'; }

/* How many characters from s on satisfy is_fn, at most max. */
static size_t count_run(const char *s, int (*is_fn)(char), size_t max)
{
	size_t n = 0;
	while (n < max + 1 && s[n] && is_fn(s[n]))
		n++;
	return n;
}

int is_disk_name(const char *name)
{
	size_t letters = strncmp(name, "sd", 2) ? 0 : count_run(name + 2, is_lower, 3);
	return letters >= 1 && letters <= 3 && !name[2 + letters];
}

int is_part_name(const char *name)
{
	size_t letters = strncmp(name, "sd", 2) ? 0 : count_run(name + 2, is_lower, 3);
	size_t digits = letters ? count_run(name + 2 + letters, is_digit, 3) : 0;
	return letters >= 1 && letters <= 3 && digits >= 1 && digits <= 3 && !name[2 + letters + digits];
}

void build_usb_node_path(int bus, int dev, char *out, size_t cap)
{
	snprintf(out, cap, USB_NODE_PREFIX "%03d/%03d", bus, dev);
}

static int is_usb_node(const char *path)
{
	size_t prefix = strlen(USB_NODE_PREFIX);
	return strlen(path) == USB_NODE_LEN && !strncmp(path, USB_NODE_PREFIX, prefix) && count_run(path + prefix, is_digit, 3) == 3 &&
	       path[prefix + 3] == '/' && count_run(path + prefix + 4, is_digit, 3) == 3;
}

int is_disk_node(const char *path)
{
	return !strncmp(path, "/dev/", 5) && is_disk_name(path + 5);
}

static int is_block_node(const char *path)
{
	return !strncmp(path, "/dev/", 5) && (is_disk_name(path + 5) || is_part_name(path + 5));
}

/* The disk's own name, or the disk's name and one to three digits. */
static int is_name_of_disk(const char *name, const char *disk)
{
	size_t len = strlen(disk);
	if (strncmp(name, disk, len))
		return 0;
	const char *rest = name + len;
	return !*rest || (count_run(rest, is_digit, 3) == strlen(rest) && strlen(rest) <= 3);
}

int is_node_of_disk(const char *path, const char *disk)
{
	return !strncmp(path, "/dev/", 5) && is_name_of_disk(path + 5, disk);
}

/* ---- sysfs ------------------------------------------------------------------------------ */

/* A one-line attribute of a sysfs folder without its trailing white space. */
static int read_attr(const char *dir, const char *leaf, char *out, size_t cap)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", dir, leaf);
	if (read_text_file(path, out, cap))
		return -1;
	size_t len = strlen(out);
	while (len && strchr(" \t\r\n", out[len - 1]))
		out[--len] = 0;
	return 0;
}

static int read_number(const char *dir, const char *leaf, int base, long long *out)
{
	char text[32], *end = NULL;
	if (read_attr(dir, leaf, text, sizeof text) || !*text)
		return -1;
	*out = strtoll(text, &end, base);
	return *end ? -1 : 0;
}

static int has_storage_interface(const char *dir, const char *name)
{
	char prefix[64], path[PATH_MAX * 2], text[16];
	snprintf(prefix, sizeof prefix, "%.60s:", name);
	DIR *d = opendir(dir);
	int found = 0;
	for (struct dirent *e; d && !found && (e = readdir(d));) {
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		found = !strncmp(e->d_name, prefix, strlen(prefix)) && !read_attr(path, "bInterfaceClass", text, sizeof text) && !strcmp(text, "08");
	}
	if (d)
		closedir(d);
	return found;
}

static void build_device_name(const char *dir, struct usb_device *d)
{
	char text[96];
	if (!read_attr(dir, "product", text, sizeof text) && *text)
		snprintf(d->name, sizeof d->name, "%s", text);
	else if (!read_attr(dir, "manufacturer", text, sizeof text) && *text)
		snprintf(d->name, sizeof d->name, "%s", text);
	else
		snprintf(d->name, sizeof d->name, "%s:%s", d->vendor, d->product);
}

/* Fills one device from its sysfs folder; -1 for hubs and folders that are not a device. */
static int read_usb_device(const char *dir, const char *name, struct usb_device *d)
{
	char text[16];
	long long bus = 0, dev = 0;
	*d = (struct usb_device){ 0 };
	if (read_number(dir, "busnum", 10, &bus) || read_number(dir, "devnum", 10, &dev) || bus < 1 || bus > 999 || dev < 1 || dev > 999)
		return -1;
	if (read_attr(dir, "idVendor", d->vendor, sizeof d->vendor) || read_attr(dir, "idProduct", d->product, sizeof d->product))
		return -1;
	if (!read_attr(dir, "bDeviceClass", text, sizeof text) && !strcmp(text, "09"))
		return -1;
	d->bus = (int)bus;
	d->dev = (int)dev;
	build_device_name(dir, d);
	d->is_storage = has_storage_interface(dir, name);
	return realpath(dir, d->syspath) ? 0 : -1;
}

static int compare_devices(const void *a, const void *b)
{
	const struct usb_device *x = a, *y = b;
	return x->bus != y->bus ? x->bus - y->bus : x->dev - y->dev;
}

int list_usb_devices(const struct sys_env *env, struct usb_device *out, int max)
{
	char base[PATH_MAX], dir[PATH_MAX + 512];
	int n = 0;
	if (!env->sys)
		return 0;
	snprintf(base, sizeof base, "%s/bus/usb/devices", env->sys);
	DIR *d = opendir(base);
	for (struct dirent *e; d && n < max && (e = readdir(d));) {
		/* ".", "..", the interfaces (1-2:1.0) and the root hubs (usb1) are not devices to hand out. */
		if (e->d_name[0] == '.' || strchr(e->d_name, ':') || !strncmp(e->d_name, "usb", 3))
			continue;
		snprintf(dir, sizeof dir, "%s/%s", base, e->d_name);
		if (!read_usb_device(dir, e->d_name, &out[n]))
			n++;
	}
	if (d)
		closedir(d);
	qsort(out, (size_t)n, sizeof *out, compare_devices);
	return n;
}

int find_usb_device(const struct sys_env *env, int bus, int dev, struct usb_device *out)
{
	static struct usb_device all[USB_DEVICES_MAX];
	int n = list_usb_devices(env, all, USB_DEVICES_MAX);
	for (int i = 0; i < n; i++)
		if (all[i].bus == bus && all[i].dev == dev) {
			*out = all[i];
			return 0;
		}
	return -1;
}

static int read_devno(const char *dir, unsigned *major, unsigned *minor)
{
	char text[32];
	return read_attr(dir, "dev", text, sizeof text) || sscanf(text, "%u:%u", major, minor) != 2 ? -1 : 0;
}

static int compare_parts(const void *a, const void *b)
{
	return strcmp(((const struct disk_part *)a)->name, ((const struct disk_part *)b)->name);
}

static void read_partitions(const char *dir, struct usb_disk *d)
{
	char path[PATH_MAX + 512];
	DIR *p = opendir(dir);
	for (struct dirent *e; p && d->part_count < DISK_PARTS_MAX && (e = readdir(p));) {
		struct disk_part *part = &d->parts[d->part_count];
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		if (!is_part_name(e->d_name) || !is_name_of_disk(e->d_name, d->name) || read_devno(path, &part->major, &part->minor))
			continue;
		snprintf(part->name, sizeof part->name, "%.15s", e->d_name);
		d->part_count++;
	}
	if (p)
		closedir(p);
	qsort(d->parts, (size_t)d->part_count, sizeof *d->parts, compare_parts);
}

static void build_disk_model(const char *dir, struct usb_disk *d)
{
	char device[PATH_MAX + 16], vendor[24] = "", model[32] = "";
	snprintf(device, sizeof device, "%s/device", dir);
	read_attr(device, "vendor", vendor, sizeof vendor);
	read_attr(device, "model", model, sizeof model);
	snprintf(d->model, sizeof d->model, "%s%s%s", vendor, *vendor && *model ? " " : "", model);
}

/* One disk from /sys/block/<name>; -1 when it is not on USB. */
static int read_usb_disk(const char *base, const char *name, struct usb_disk *d)
{
	char dir[PATH_MAX], text[32];
	*d = (struct usb_disk){ 0 };
	snprintf(dir, sizeof dir, "%s/%s", base, name);
	/* Below usbN in the device tree: a USB stick, a card reader or a drive's bridge. */
	if (!realpath(dir, d->syspath) || !strstr(d->syspath, "/usb") || read_devno(dir, &d->major, &d->minor))
		return -1;
	snprintf(d->name, sizeof d->name, "%s", name);
	if (!read_attr(dir, "size", text, sizeof text))
		d->bytes = strtoull(text, NULL, 10) * 512;
	build_disk_model(dir, d);
	read_partitions(dir, d);
	return 0;
}

static int compare_disks(const void *a, const void *b)
{
	return strcmp(((const struct usb_disk *)a)->name, ((const struct usb_disk *)b)->name);
}

int list_usb_disks(const struct sys_env *env, struct usb_disk *out, int max)
{
	char base[PATH_MAX];
	int n = 0;
	if (!env->sys)
		return 0;
	snprintf(base, sizeof base, "%s/block", env->sys);
	DIR *d = opendir(base);
	for (struct dirent *e; d && n < max && (e = readdir(d));)
		if (is_disk_name(e->d_name) && !read_usb_disk(base, e->d_name, &out[n]))
			n++;
	if (d)
		closedir(d);
	qsort(out, (size_t)n, sizeof *out, compare_disks);
	return n;
}

int find_usb_disk(const struct sys_env *env, const char *name, struct usb_disk *out)
{
	char base[PATH_MAX];
	if (!env->sys || !is_disk_name(name))
		return -1;
	snprintf(base, sizeof base, "%s/block", env->sys);
	return read_usb_disk(base, name, out);
}

int is_disk_of_device(const struct usb_disk *disk, const struct usb_device *device)
{
	size_t len = strlen(device->syspath);
	return !strncmp(disk->syspath, device->syspath, len) && disk->syspath[len] == '/';
}

/* ---- mount tables ----------------------------------------------------------------------- */

int read_host_mountinfo(const struct sys_env *env, char *out, size_t cap)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/self/mountinfo", env->proc);
	return read_text_file(path, out, cap);
}

int read_guest_mountinfo(const struct sys_env *env, int init_pid, char *out, size_t cap)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%d/mountinfo", env->proc, init_pid);
	return read_text_file(path, out, cap);
}

static const char *next_line(const char *line)
{
	const char *end = strchr(line, '\n');
	return end ? end + 1 : NULL;
}

static int is_disk_device(const struct usb_disk *d, unsigned major, unsigned minor)
{
	if (d->major == major && d->minor == minor)
		return 1;
	for (int i = 0; i < d->part_count; i++)
		if (d->parts[i].major == major && d->parts[i].minor == minor)
			return 1;
	return 0;
}

int is_disk_mounted(const char *mountinfo, const struct usb_disk *disk)
{
	for (const char *line = mountinfo; line && *line; line = next_line(line)) {
		unsigned id, parent, major, minor;
		if (sscanf(line, "%u %u %u:%u", &id, &parent, &major, &minor) == 4 && is_disk_device(disk, major, minor))
			return 1;
	}
	return 0;
}

int has_disk_mounts(const char *mountinfo, const char *disk)
{
	char prefix[32];
	snprintf(prefix, sizeof prefix, "/dev/%s", disk);
	for (const char *line = mountinfo; line && *line; line = next_line(line)) {
		const char *sep = strstr(line, " - ");
		char type[64], source[256];
		const char *eol = strchr(line, '\n');
		if (!sep || (eol && sep > eol) || sscanf(sep + 3, "%63s %255s", type, source) != 2)
			continue;
		if (!strncmp(source, prefix, strlen(prefix)) && is_node_of_disk(source, disk))
			return 1;
	}
	return 0;
}

static int has_node(const struct node_set *set, const char *path)
{
	for (int i = 0; i < set->count; i++)
		if (!strcmp(set->paths[i], path))
			return 1;
	return 0;
}

void read_node_mounts(const char *mountinfo, struct node_set *out)
{
	out->count = 0;
	for (const char *line = mountinfo; line && *line; line = next_line(line)) {
		const char *end = NULL;
		const char *point = find_mount_point(line, &end);
		char path[NODE_PATH_MAX];
		if (!point || (size_t)(end - point) >= sizeof path)
			continue;
		snprintf(path, sizeof path, "%.*s", (int)(end - point), point);
		if ((is_usb_node(path) || is_block_node(path)) && out->count < NODES_MAX && !has_node(out, path))
			snprintf(out->paths[out->count++], NODE_PATH_MAX, "%s", path);
	}
}
