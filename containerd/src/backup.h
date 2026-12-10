/*
 * Backup and restore of a container (README, "Backup and restore"): the rootfs as a tar compressed with zstd, written
 * to or read from a file the app opened for the person (a document of the folder they chose). The zstd stream is
 * the only thing here; the tar is tar_write.c and tar.c.
 */
#pragma once
#include <stddef.h>

#include "tar_write.h"

/* The size of the largest chunk handed to the compressor or read from the file. */
#define BACKUP_CHUNK 65536

struct zstd_writer;

/* A sink for tar_export.write that compresses into out_fd. NULL when the compressor cannot start. */
struct zstd_writer *open_zstd_writer(int out_fd, int level);
int write_zstd(void *ctx, const void *buf, size_t n);
/* Ends the frame; 0 when everything reached the file. Frees the writer either way. */
int close_zstd_writer(struct zstd_writer *w, unsigned long long *compressed_bytes);

/* Forks a child that decompresses in_fd (a zstd stream) into a pipe; returns the pipe's read end (a tar stream)
 * and the child's pid, or -1. wait_zstd_reader says whether the whole stream decoded (0), and reaps the child. */
int open_zstd_reader(int in_fd, int *pid);
int wait_zstd_reader(int pid);
