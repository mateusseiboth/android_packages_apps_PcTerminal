/*
 * systemd's console (README, "systemd"). systemd as PID 1 writes its boot messages, and why it stops, only on
 * /dev/console, which a container does not have: its failures left no trace (#799). The init gives it a terminal of
 * the container's own devpts there, and a process of the session group copies what the terminal gets into
 * SYSTEMD_LOG, which Diagnostics collects (base_logs).
 */
#pragma once
#include <stddef.h>

/* Inside the rootfs. Written from the start of every run, at most CONSOLE_LOG_MAX bytes. */
#define SYSTEMD_LOG "var/tmp/pc-systemd.log"
#define CONSOLE_LOG_MAX (256 * 1024)

struct console_copy {
	int master; /* the terminal's master */
	int log;    /* -1: only drained */
	size_t written;
	size_t cap;
};

/* A new terminal of /dev/ptmx, unlocked; its slave's path in slave. The master, or -1. */
int open_console_pty(char *slave, size_t cap);
/* Copies what the master reads into the log until the cap, then only reads; returns when the read fails (EIO: no slave
 * is open, or the terminal was hung up). */
void copy_console(struct console_copy *c);
