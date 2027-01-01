#define _GNU_SOURCE
#include "console.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

int open_console_pty(char *slave, size_t cap)
{
	int unlock = 0, number = -1;
	int master = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (master < 0)
		return -1;
	if (ioctl(master, TIOCSPTLCK, &unlock) || ioctl(master, TIOCGPTN, &number)) {
		close(master);
		return -1;
	}
	snprintf(slave, cap, "/dev/pts/%d", number);
	return master;
}

static void keep(struct console_copy *c, const char *data, size_t len)
{
	size_t room = c->cap - c->written;
	size_t n = len < room ? len : room;
	if (c->log < 0 || !n)
		return;
	ssize_t done = write(c->log, data, n);
	c->written += done > 0 ? (size_t)done : 0;
}

void copy_console(struct console_copy *c)
{
	char buf[4096];
	for (;;) {
		ssize_t n = read(c->master, buf, sizeof buf);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return;
		keep(c, buf, (size_t)n);
	}
}
