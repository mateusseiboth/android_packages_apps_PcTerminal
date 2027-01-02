/* Pieces of starting and entering a container that need no machine. */
#pragma once
#include <stddef.h>

#define EXEC_ENV_MAX 96

/* The PATH a command inside a container gets when its /etc/environment sets none (PROTOCOL.md, "exec"): Debian's and
 * Ubuntu's, games folders included (#794: Exec=openttd is /usr/games/openttd). */
#define DEFAULT_PATH "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/usr/games:/usr/local/games"
/* Room for a PATH read from a container's /etc/environment. */
#define EXEC_PATH_MAX 1024

/* Host uid of MediaProvider for this Android user (packages.list): the owner of the person's files. 0 if unknown. */
unsigned find_storage_uid(const char *packages_list, unsigned user);

struct env_input {
	const char *user;
	unsigned uid;
	const char *home;
	const char *shell;
	int use_pty;
	const char *lang;  /* Android's language as settings.c's build_lang gives it; NULL: C.UTF-8 */
	int cursor_size;   /* Android's pointer size; 0: 24 */
	const char *storage; /* where Android's storage is in the container (PC_STORAGE); NULL or "": the home */
	int has_fcitx5;      /* Fcitx5 is installed: apps use it as their input method (#734) */
	const char *path;    /* PATH of the container's /etc/environment; NULL or "": DEFAULT_PATH */
};

struct exec_env {
	char *vars[EXEC_ENV_MAX + 1]; /* NULL-terminated, pointing into buf */
	int count;
	char buf[16384];
};

/* KEY=value or KEY="value" of /etc/environment (pam_env's simple form), the last one set; "" when not set. */
void find_environment(const char *text, const char *key, char *out, size_t cap);

/* The defaults of PROTOCOL.md ("exec") with extra names set over them; -1 on a bad name or no room. */
int build_exec_env(struct exec_env *e, const struct env_input *in, const char *const *keys, const char *const *values, int count);
