/* systemd's console (console.h): what PID 1 writes on it lands in the container's log, cut at its cap. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "console.h"

static int make_log(char *path, size_t cap)
{
	snprintf(path, cap, "/tmp/test_console.XXXXXX");
	return mkstemp(path);
}

static size_t read_all_text(int fd, char *out, size_t cap)
{
	lseek(fd, 0, SEEK_SET);
	ssize_t n = read(fd, out, cap - 1);
	out[n > 0 ? n : 0] = 0;
	return n > 0 ? (size_t)n : 0;
}

static void opens_a_terminal_with_a_slave_path(void)
{
	char slave[64];
	int master = open_console_pty(slave, sizeof slave);
	CHECK(master >= 0);
	CHECK(!strncmp(slave, "/dev/pts/", 9));
	int fd = open(slave, O_RDWR | O_NOCTTY);
	CHECK(fd >= 0 && isatty(fd));
	close(fd);
	close(master);
}

static void copies_what_the_terminal_gets_into_the_log(void)
{
	char slave[64], path[64], text[256];
	int master = open_console_pty(slave, sizeof slave), log = make_log(path, sizeof path);
	int fd = open(slave, O_RDWR | O_NOCTTY);
	static const char LINE[] = "Failed to allocate manager object\n";
	CHECK(write(fd, LINE, strlen(LINE)) == (ssize_t)strlen(LINE));
	close(fd); /* no slave left: the copy ends */
	struct console_copy c = { master, log, 0, CONSOLE_LOG_MAX };
	copy_console(&c);
	read_all_text(log, text, sizeof text);
	/* The terminal turns \n into \r\n. */
	CHECK(strstr(text, "Failed to allocate manager object") != NULL);
	close(log), close(master), unlink(path);
}

static void stops_writing_at_the_cap_but_keeps_reading(void)
{
	char slave[64], path[64], text[256];
	int master = open_console_pty(slave, sizeof slave), log = make_log(path, sizeof path);
	int fd = open(slave, O_RDWR | O_NOCTTY);
	CHECK(write(fd, "0123456789abcdef", 16) == 16);
	close(fd);
	struct console_copy c = { master, log, 0, 10 };
	copy_console(&c);
	CHECK(read_all_text(log, text, sizeof text) == 10);
	CHECK(c.written == 10);
	close(log), close(master), unlink(path);
}

static void drains_without_a_log(void)
{
	char slave[64];
	int master = open_console_pty(slave, sizeof slave);
	int fd = open(slave, O_RDWR | O_NOCTTY);
	CHECK(write(fd, "boot\n", 5) == 5);
	close(fd);
	struct console_copy c = { master, -1, 0, CONSOLE_LOG_MAX };
	copy_console(&c);
	CHECK(c.written == 0);
	close(master);
}

int main(void)
{
	RUN(opens_a_terminal_with_a_slave_path);
	RUN(copies_what_the_terminal_gets_into_the_log);
	RUN(stops_writing_at_the_cap_but_keeps_reading);
	RUN(drains_without_a_log);
	return CHECK_DONE();
}
