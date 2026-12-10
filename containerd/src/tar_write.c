#define _GNU_SOURCE
#include "tar_write.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "ids.h"

#define BLOCK 512
#define CHUNK 65536
#define NOBODY 65534u
#define OCTAL7_MAX 07777777ull           /* uid and gid fields: 7 digits */
#define OCTAL11_MAX 077777777777ull      /* size and mtime fields: 11 digits */
#define NAME_FIELD 100
#define PAX_MAX (PATH_MAX * 2 + 256)

struct link_seen {
	dev_t dev;
	ino_t ino;
	char *path;
};

struct writer {
	const struct tar_export *x;
	struct tar_progress *progress;
	const char *error;
	struct link_seen *links;
	size_t link_count, link_cap;
};

static int put(struct writer *w, const void *buf, size_t n)
{
	if (w->x->write(w->x->ctx, buf, n))
		return w->error = "io", -1;
	w->progress->bytes += n;
	return 0;
}

static int put_padding(struct writer *w, unsigned long long size)
{
	static const char zeros[BLOCK];
	size_t rest = (size_t)(size % BLOCK);
	return rest ? put(w, zeros, BLOCK - rest) : 0;
}

static int check_cancelled(struct writer *w)
{
	if (w->x->is_cancelled && w->x->is_cancelled(w->x->ctx))
		return w->error = "cancelled", -1;
	return 0;
}

/* ---- headers ----------------------------------------------------------------------------- */

struct meta {
	const char *name, *link;
	char type;
	unsigned mode;
	unsigned long long uid, gid, size, mtime;
};

static void set_octal(char *field, size_t len, unsigned long long v)
{
	snprintf(field, len, "%0*llo", (int)len - 1, v);
}

static void write_header(unsigned char *h, const char *name, const char *link, const struct meta *m, unsigned long long size)
{
	memset(h, 0, BLOCK);
	snprintf((char *)h, NAME_FIELD, "%s", name);
	set_octal((char *)h + 100, 8, m->mode & 07777);
	set_octal((char *)h + 108, 8, m->uid > OCTAL7_MAX ? NOBODY : m->uid);
	set_octal((char *)h + 116, 8, m->gid > OCTAL7_MAX ? NOBODY : m->gid);
	set_octal((char *)h + 124, 12, size > OCTAL11_MAX ? 0 : size);
	set_octal((char *)h + 136, 12, m->mtime > OCTAL11_MAX ? 0 : m->mtime);
	memset(h + 148, ' ', 8);
	h[156] = (unsigned char)m->type;
	if (link)
		snprintf((char *)h + 157, NAME_FIELD, "%s", link);
	memcpy(h + 257, "ustar\0" "00", 8);
	unsigned sum = 0;
	for (int i = 0; i < BLOCK; i++)
		sum += h[i];
	snprintf((char *)h + 148, 7, "%06o", sum);
	h[155] = ' ';
}

/* A pax record: "<length> key=value\n", the length counting itself. */
static size_t add_pax_record(char *out, size_t cap, const char *key, const char *value)
{
	size_t body = strlen(key) + strlen(value) + 3, digits = 1, total = body + 1;
	for (;;) {
		total = body + digits;
		size_t shown = (size_t)snprintf(NULL, 0, "%zu", total);
		if (shown == digits)
			break;
		digits = shown;
	}
	int n = snprintf(out, cap, "%zu %s=%s\n", total, key, value);
	return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static int put_pax(struct writer *w, const struct meta *m, int is_big)
{
	char text[PAX_MAX], num[32];
	size_t len = 0, n;
	unsigned char h[BLOCK];
	struct meta px = { "././@PaxHeader", NULL, 'x', 0644, 0, 0, 0, 0 };
	if (strlen(m->name) > NAME_FIELD - 1 && (n = add_pax_record(text + len, sizeof text - len, "path", m->name)))
		len += n;
	if (m->link && strlen(m->link) > NAME_FIELD - 1 && (n = add_pax_record(text + len, sizeof text - len, "linkpath", m->link)))
		len += n;
	if (is_big) {
		snprintf(num, sizeof num, "%llu", m->size);
		if ((n = add_pax_record(text + len, sizeof text - len, "size", num)))
			len += n;
	}
	if (!len)
		return 0;
	write_header(h, px.name, NULL, &px, len);
	return put(w, h, BLOCK) || put(w, text, len) || put_padding(w, len);
}

static int put_entry(struct writer *w, const struct meta *m)
{
	unsigned char h[BLOCK];
	int is_big = m->size > OCTAL11_MAX;
	int is_long = strlen(m->name) > NAME_FIELD - 1 || (m->link && strlen(m->link) > NAME_FIELD - 1);
	if ((is_long || is_big) && put_pax(w, m, is_big))
		return -1;
	write_header(h, m->name, m->link, m, m->size);
	return put(w, h, BLOCK);
}

/* ---- entries ----------------------------------------------------------------------------- */

static unsigned long long find_id(const struct writer *w, unsigned host)
{
	unsigned base = w->x->id_base;
	return host >= base && host - base < CONTAINER_ID_COUNT ? host - base : NOBODY;
}

static struct meta build_meta(const struct writer *w, const struct stat *st, const char *name, char type)
{
	return (struct meta){ name, NULL, type, st->st_mode, find_id(w, st->st_uid), find_id(w, st->st_gid),
			      0, st->st_mtime > 0 ? (unsigned long long)st->st_mtime : 0 };
}

static int put_progress(struct writer *w)
{
	w->progress->files++;
	if (w->x->on_progress)
		w->x->on_progress(w->x->ctx, w->progress);
	return check_cancelled(w);
}

static int put_data(struct writer *w, int fd, unsigned long long size)
{
	char buf[CHUNK];
	unsigned long long left = size;
	while (left) {
		size_t step = left < sizeof buf ? (size_t)left : sizeof buf;
		ssize_t got = read(fd, buf, step);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0) /* the file shrank meanwhile: the rest is zeros, the entry keeps its size */
			memset(buf, 0, step), got = (ssize_t)step;
		if (put(w, buf, (size_t)got) || check_cancelled(w))
			return -1;
		left -= (unsigned long long)got;
	}
	return put_padding(w, size);
}

static const char *find_seen(const struct writer *w, const struct stat *st)
{
	for (size_t i = 0; i < w->link_count; i++)
		if (w->links[i].dev == st->st_dev && w->links[i].ino == st->st_ino)
			return w->links[i].path;
	return NULL;
}

static void remember_link(struct writer *w, const struct stat *st, const char *path)
{
	if (st->st_nlink < 2)
		return;
	if (w->link_count == w->link_cap) {
		size_t cap = w->link_cap ? w->link_cap * 2 : 256;
		struct link_seen *grown = realloc(w->links, cap * sizeof *grown);
		if (!grown)
			return;
		w->links = grown;
		w->link_cap = cap;
	}
	char *copy = strdup(path);
	if (copy)
		w->links[w->link_count++] = (struct link_seen){ st->st_dev, st->st_ino, copy };
}

static int put_file(struct writer *w, int dirfd, const char *base, const char *path, const struct stat *st)
{
	struct meta m = build_meta(w, st, path, '0');
	const char *first = find_seen(w, st);
	if (first) {
		m.type = '1';
		m.link = first;
		return put_entry(w, &m);
	}
	int fd = openat(dirfd, base, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return 0; /* vanished or unreadable: left out */
	m.size = (unsigned long long)st->st_size;
	int failed = put_entry(w, &m) || put_data(w, fd, m.size);
	close(fd);
	remember_link(w, st, path);
	return failed;
}

static int put_symlink(struct writer *w, int dirfd, const char *base, const char *path, const struct stat *st)
{
	char target[PATH_MAX];
	ssize_t n = readlinkat(dirfd, base, target, sizeof target - 1);
	if (n < 0)
		return 0;
	target[n] = 0;
	struct meta m = build_meta(w, st, path, '2');
	m.link = target;
	return put_entry(w, &m);
}

static int put_tree(struct writer *w, int dirfd, const char *prefix);

static int put_dir(struct writer *w, int dirfd, const char *base, const char *path, const struct stat *st)
{
	char dir_path[PATH_MAX];
	snprintf(dir_path, sizeof dir_path, "%s/", path);
	struct meta m = build_meta(w, st, dir_path, '5');
	if (put_entry(w, &m))
		return -1;
	int fd = openat(dirfd, base, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return 0;
	int failed = put_tree(w, fd, path);
	close(fd);
	return failed;
}

static int put_one(struct writer *w, int dirfd, const char *base, const char *path)
{
	struct stat st;
	if (fstatat(dirfd, base, &st, AT_SYMLINK_NOFOLLOW))
		return 0;
	int failed = 0;
	switch (st.st_mode & S_IFMT) {
	case S_IFDIR:
		failed = put_dir(w, dirfd, base, path, &st);
		break;
	case S_IFREG:
		failed = put_file(w, dirfd, base, path, &st);
		break;
	case S_IFLNK:
		failed = put_symlink(w, dirfd, base, path, &st);
		break;
	case S_IFIFO: {
		struct meta m = build_meta(w, &st, path, '6');
		failed = put_entry(w, &m);
		break;
	}
	default: /* devices and sockets are not part of a rootfs */
		return 0;
	}
	return failed || put_progress(w);
}

static int put_tree(struct writer *w, int dirfd, const char *prefix)
{
	int copy = dup(dirfd);
	DIR *d = copy >= 0 ? fdopendir(copy) : NULL;
	if (!d) {
		if (copy >= 0)
			close(copy);
		return w->error = "io", -1;
	}
	int failed = 0;
	for (struct dirent *e; !failed && (e = readdir(d));) {
		char path[PATH_MAX];
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (snprintf(path, sizeof path, "%s/%s", prefix, e->d_name) >= (int)sizeof path)
			continue;
		failed = put_one(w, dirfd, e->d_name, path);
	}
	closedir(d);
	return failed;
}

static int put_meta_file(struct writer *w)
{
	struct meta m = { "./" BACKUP_META_NAME, NULL, '0', 0600, 0, 0, strlen(w->x->meta), 0 };
	return put_entry(w, &m) || put(w, w->x->meta, m.size) || put_padding(w, m.size);
}

static int put_root(struct writer *w)
{
	struct stat st;
	if (fstat(w->x->root_fd, &st))
		return w->error = "io", -1;
	struct meta m = build_meta(w, &st, "./", '5');
	return put_entry(w, &m);
}

const char *write_tar(const struct tar_export *x, struct tar_progress *progress)
{
	struct tar_progress local = { 0 };
	static const char zeros[BLOCK * 2];
	struct writer w = { x, progress ? progress : &local, NULL, NULL, 0, 0 };
	*w.progress = (struct tar_progress){ 0 };
	int failed = put_root(&w) || (x->meta && put_meta_file(&w)) || put_tree(&w, x->root_fd, ".");
	if (!failed)
		failed = put(&w, zeros, sizeof zeros);
	for (size_t i = 0; i < w.link_count; i++)
		free(w.links[i].path);
	free(w.links);
	return failed ? (w.error ? w.error : "io") : NULL;
}
