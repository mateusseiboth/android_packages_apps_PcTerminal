#define _GNU_SOURCE
#include "backup.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zstd.h>

struct zstd_writer {
	ZSTD_CCtx *cctx;
	int fd;
	unsigned long long written;
	int failed;
};

static int write_all(int fd, const void *buf, size_t n)
{
	for (size_t done = 0; done < n;) {
		ssize_t k = write(fd, (const char *)buf + done, n - done);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return -1;
		done += (size_t)k;
	}
	return 0;
}

struct zstd_writer *open_zstd_writer(int out_fd, int level)
{
	struct zstd_writer *w = calloc(1, sizeof *w);
	if (!w)
		return NULL;
	w->cctx = ZSTD_createCCtx();
	w->fd = out_fd;
	if (!w->cctx || ZSTD_isError(ZSTD_CCtx_setParameter(w->cctx, ZSTD_c_compressionLevel, level)) ||
	    ZSTD_isError(ZSTD_CCtx_setParameter(w->cctx, ZSTD_c_checksumFlag, 1))) {
		ZSTD_freeCCtx(w->cctx);
		free(w);
		return NULL;
	}
	return w;
}

static int compress_chunk(struct zstd_writer *w, ZSTD_inBuffer *in, ZSTD_EndDirective mode)
{
	char out_buf[BACKUP_CHUNK * 2];
	size_t remaining;
	do {
		ZSTD_outBuffer out = { out_buf, sizeof out_buf, 0 };
		remaining = ZSTD_compressStream2(w->cctx, &out, in, mode);
		if (ZSTD_isError(remaining) || write_all(w->fd, out_buf, out.pos))
			return w->failed = 1, -1;
		w->written += out.pos;
	} while (mode == ZSTD_e_end ? remaining != 0 : in->pos < in->size);
	return 0;
}

int write_zstd(void *ctx, const void *buf, size_t n)
{
	struct zstd_writer *w = ctx;
	ZSTD_inBuffer in = { buf, n, 0 };
	return w->failed ? -1 : compress_chunk(w, &in, ZSTD_e_continue);
}

int close_zstd_writer(struct zstd_writer *w, unsigned long long *compressed_bytes)
{
	ZSTD_inBuffer none = { NULL, 0, 0 };
	int failed = w->failed || compress_chunk(w, &none, ZSTD_e_end);
	if (compressed_bytes)
		*compressed_bytes = w->written;
	ZSTD_freeCCtx(w->cctx);
	free(w);
	return failed ? -1 : 0;
}

/* The child: decodes in_fd into out_fd; exit status 0 only when the frame ended where the stream did. */
static void run_zstd_child(int in_fd, int out_fd)
{
	char in_buf[BACKUP_CHUNK], out_buf[BACKUP_CHUNK * 2];
	ZSTD_DCtx *dctx = ZSTD_createDCtx();
	size_t hint = 1;
	if (!dctx)
		_exit(1);
	for (;;) {
		ssize_t got = read(in_fd, in_buf, sizeof in_buf);
		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0)
			_exit(1);
		if (got == 0)
			_exit(hint == 0 ? 0 : 1); /* hint 0: a frame is complete */
		ZSTD_inBuffer in = { in_buf, (size_t)got, 0 };
		size_t produced;
		do { /* until the input is used and the decoder has nothing left that filled the buffer */
			ZSTD_outBuffer out = { out_buf, sizeof out_buf, 0 };
			hint = ZSTD_decompressStream(dctx, &out, &in);
			if (ZSTD_isError(hint) || (out.pos && write_all(out_fd, out_buf, out.pos)))
				_exit(1);
			produced = out.pos;
		} while (in.pos < in.size || produced == sizeof out_buf);
	}
}

int open_zstd_reader(int in_fd, int *pid)
{
	int pipes[2];
	if (pipe2(pipes, O_CLOEXEC))
		return -1;
	pid_t child = fork();
	if (child < 0) {
		close(pipes[0]);
		close(pipes[1]);
		return -1;
	}
	if (child == 0) {
		close(pipes[0]);
		run_zstd_child(in_fd, pipes[1]);
	}
	close(pipes[1]);
	*pid = (int)child;
	return pipes[0];
}

int wait_zstd_reader(int pid)
{
	int status = 0;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : -1;
}
