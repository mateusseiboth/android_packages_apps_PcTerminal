/*
 * Writes a container's rootfs as an uncompressed tar stream (ustar, with pax records for long names and big
 * numbers): what extract_tar reads back. Owners are shifted out of the container's host id range, so the archive
 * holds the container's own ids; device nodes and sockets are left out. The stream goes to a sink, which is
 * where the compression sits (backup.h).
 */
#pragma once
#include <stddef.h>

#include "tar.h"

struct tar_export {
	int root_fd;      /* the rootfs folder */
	unsigned id_base; /* host id of the container's id 0 */
	/* A file ".pc-backup.json" with this text is the first entry after the root (may be NULL). */
	const char *meta;
	/* Receives the stream; 0 when it took n bytes. */
	int (*write)(void *ctx, const void *buf, size_t n);
	/* Called after every entry (may be NULL). */
	void (*on_progress)(void *ctx, const struct tar_progress *p);
	/* Polled between entries and chunks; non-zero stops with "cancelled" (may be NULL). */
	int (*is_cancelled)(void *ctx);
	void *ctx;
};

#define BACKUP_META_NAME ".pc-backup.json"

/* NULL when done, else a PROTOCOL.md error code: io or cancelled. */
const char *write_tar(const struct tar_export *x, struct tar_progress *progress);
