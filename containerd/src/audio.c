#define _GNU_SOURCE
#include "audio.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const SUFFIXES[] = { AUDIO_OUT_SUFFIX, AUDIO_IN_SUFFIX };

/* <wayland_root>/<user>/audio, never through a link. */
static int open_audio_dir(const char *wayland_root, unsigned user, int is_made)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%u", wayland_root, user);
	int parent = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (parent < 0)
		return -1;
	if (is_made && mkdirat(parent, AUDIO_DIR, 0711) && errno != EEXIST)
		errno = 0;
	int dir = openat(parent, AUDIO_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	close(parent);
	return dir;
}

static int is_fifo_at(int dir, const char *name)
{
	struct stat st;
	return !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) && S_ISFIFO(st.st_mode);
}

static int make_fifo(const struct sys_ops *ops, int dir, const char *name, unsigned owner)
{
	if (!is_fifo_at(dir, name)) {
		unlinkat(dir, name, 0);
		if (mknodat(dir, name, S_IFIFO | 0666, 0) && errno != EEXIST)
			return -1;
	}
	/* chmod after mknod: init gives services umask 077. A host trial cannot chown: the FIFO stays its. */
	ops->chown_at(NULL, dir, name, owner, owner);
	return fchmodat(dir, name, 0666, 0);
}

int make_audio_fifos(const struct sys_ops *ops, const char *wayland_root, unsigned user, const char *name, unsigned owner)
{
	char fifo[64];
	int dir = open_audio_dir(wayland_root, user, 1), failed = dir < 0;
	if (dir >= 0) {
		ops->chown_at(NULL, dir, "", owner, owner);
		fchmod(dir, 0711);
	}
	for (size_t i = 0; !failed && i < sizeof SUFFIXES / sizeof *SUFFIXES; i++) {
		snprintf(fifo, sizeof fifo, "%s%s", name, SUFFIXES[i]);
		failed = make_fifo(ops, dir, fifo, owner);
	}
	if (dir >= 0)
		close(dir);
	return failed ? -1 : 0;
}

void remove_audio_fifos(const char *wayland_root, unsigned user, const char *name)
{
	char fifo[64];
	int dir = open_audio_dir(wayland_root, user, 0);
	for (size_t i = 0; dir >= 0 && i < sizeof SUFFIXES / sizeof *SUFFIXES; i++) {
		snprintf(fifo, sizeof fifo, "%s%s", name, SUFFIXES[i]);
		if (is_fifo_at(dir, fifo))
			unlinkat(dir, fifo, 0);
	}
	if (dir >= 0)
		close(dir);
}
