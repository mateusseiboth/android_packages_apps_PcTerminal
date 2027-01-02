#define _GNU_SOURCE
#include "antigravity.h"

#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "accounts.h"
#include "basepkgs.h"
#include "ids.h"
#include "inroot.h"
#include "json.h"
#include "mounts.h"
#include "runtime.h"
#include "util.h"

#define ACCOUNT_TEXT_MAX (1 << 18)

static int has_pubkey_prefix(const char *s)
{
	static const char *const PREFIXES[] = { "ssh-", "ecdsa-", "sk-" };
	for (size_t i = 0; i < sizeof PREFIXES / sizeof *PREFIXES; i++)
		if (!strncmp(s, PREFIXES[i], strlen(PREFIXES[i])))
			return 1;
	return 0;
}

int validate_antigravity_pubkey(const char *raw, char *out, size_t cap)
{
	if (!raw || !out || cap < 2)
		return -1;
	size_t len = strlen(raw);
	while (len > 0 && (raw[len - 1] == '\n' || raw[len - 1] == '\r' || raw[len - 1] == ' ' || raw[len - 1] == '\t'))
		len--;
	if (!len || len + 2 > cap || !has_pubkey_prefix(raw))
		return -1;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)raw[i];
		if (c < 0x20 || c >= 0x7f)
			return -1;
	}
	memcpy(out, raw, len);
	out[len] = '\n';
	out[len + 1] = 0;
	return 0;
}

int is_valid_antigravity_port(long long port)
{
	return port >= ANTIGRAVITY_SSH_PORT_MIN && port <= ANTIGRAVITY_SSH_PORT_MAX;
}

void build_antigravity_state_path(const struct sys_env *env, unsigned user, char *out, size_t cap)
{
	if (!env || !env->data_root) {
		if (out && cap)
			*out = 0;
		return;
	}
	snprintf(out, cap, "%s/%u/" ANTIGRAVITY_STATE_FILE, env->data_root, user);
}

void read_antigravity_auth(const struct sys_env *env, unsigned user, struct antigravity_auth *out)
{
	char path[PATH_MAX], text[ANTIGRAVITY_PUBKEY_MAX + 512];
	out->ssh_port = ANTIGRAVITY_SSH_PORT_DEFAULT;
	out->ssh_key[0] = 0;
	build_antigravity_state_path(env, user, path, sizeof path);
	if (!*path || read_text_file(path, text, sizeof text))
		return;
	struct json *j = json_parse(text);
	if (j && j->type == JSON_OBJECT) {
		long long port = 0;
		if (!json_int(j, "ssh_port", &port) && is_valid_antigravity_port(port))
			out->ssh_port = (int)port;
		const char *key = json_string(j, "ssh_key");
		if (key && validate_antigravity_pubkey(key, out->ssh_key, sizeof out->ssh_key))
			out->ssh_key[0] = 0;
	}
	json_free(j);
}

int save_antigravity_auth(const struct sys_env *env, unsigned user, const struct antigravity_auth *auth)
{
	char path[PATH_MAX];
	if (!env || !env->data_root || !auth)
		return -1;
	build_antigravity_state_path(env, user, path, sizeof path);
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "ssh_port", is_valid_antigravity_port(auth->ssh_port) ? auth->ssh_port : ANTIGRAVITY_SSH_PORT_DEFAULT);
	jw_key_string(&w, "ssh_key", auth->ssh_key);
	jw_end_object(&w);
	int failed = save_text_file(path, jw_line(&w), 0600);
	jw_free(&w);
	return failed;
}

int build_antigravity_sshd_config(const char *user, int port, char *out, size_t cap)
{
	char allow[128];
	int listen_port = port > 0 ? port : ANTIGRAVITY_SSH_PORT_DEFAULT;
	int is_other_user = user && *user && strcmp(user, ANTIGRAVITY_USER);
	snprintf(allow, sizeof allow, "%s%s%s", ANTIGRAVITY_USER, is_other_user ? " " : "", is_other_user ? user : "");
	int n = snprintf(out, cap,
			 "# pc-containerd writes this file for Google Antigravity (README, \"Antigravity\").\n"
			 "Port %d\n"
			 "ListenAddress 127.0.0.1\n"
			 "HostKey /" ANTIGRAVITY_DIR "/ssh_host_ed25519_key\n"
			 "PidFile /run/pc-antigravity-sshd.pid\n"
			 "AuthorizedKeysFile /" ANTIGRAVITY_AUTH_KEYS "\n"
			 "PasswordAuthentication no\n"
			 "KbdInteractiveAuthentication no\n"
			 "PubkeyAuthentication yes\n"
			 "PermitRootLogin no\n"
			 "AllowUsers %s\n"
			 "StrictModes no\n"
			 "UsePAM no\n"
			 "Subsystem sftp internal-sftp\n"
			 "AcceptEnv LANG LC_*\n"
			 "SetEnv PATH=" DEFAULT_PATH ":/run/pc-x11/bin\n",
			 listen_port, allow);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

int build_antigravity_sshd_script(const char *sshd_path, const char *keygen_path, char *out, size_t cap)
{
	int n = snprintf(out, cap,
			 "mkdir -p /run/sshd /var/empty /" ANTIGRAVITY_DIR "\n"
			 "chmod 755 /run/sshd /var/empty\n"
			 "[ -e " SHARED_STORAGE_TARGET " ] || [ -z \"$PC_STORAGE\" ] || ln -s \"$PC_STORAGE\" " SHARED_STORAGE_TARGET "\n"
			 "[ -f /" ANTIGRAVITY_DIR "/ssh_host_ed25519_key ] || %s -q -t ed25519 -N '' -f /" ANTIGRAVITY_DIR "/ssh_host_ed25519_key\n"
			 "exec %s -D -f /" ANTIGRAVITY_SSHD_CONF "\n",
			 keygen_path, sshd_path);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

int build_antigravity_dropbear_script(const char *dropbear_path, const char *key_path, int port, char *out, size_t cap)
{
	int listen_port = port > 0 ? port : ANTIGRAVITY_SSH_PORT_DEFAULT;
	int n = snprintf(out, cap,
			 "mkdir -p /" ANTIGRAVITY_DIR "\n"
			 "[ -e " SHARED_STORAGE_TARGET " ] || [ -z \"$PC_STORAGE\" ] || ln -s \"$PC_STORAGE\" " SHARED_STORAGE_TARGET "\n"
			 "[ -f /" ANTIGRAVITY_DIR "/dropbear_ed25519_host_key ] || %s -t ed25519 -f /" ANTIGRAVITY_DIR "/dropbear_ed25519_host_key\n"
			 "exec %s -F -E -s -D /" ANTIGRAVITY_DIR " -p 127.0.0.1:%d -r /" ANTIGRAVITY_DIR "/dropbear_ed25519_host_key "
			 "-P /run/pc-antigravity-sshd.pid\n",
			 key_path, dropbear_path, listen_port);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

int build_antigravity_install_sshd_script(const char *distro, char *out, size_t cap)
{
	char install[2048];
	const struct base_profile *p = find_base_profile(distro);
	if (!p || build_ssh_install_script(p, install, sizeof install))
		return -1;
	int n = snprintf(out, cap,
			 "mkdir -p /run && exec 8>/run/pc-antigravity-ssh.lock && "
			 "command -v flock >/dev/null 2>&1 && { flock -n 8 || exit 0; }\n"
			 "%s"
			 "sshd=\"\"; keygen=\"\"\n"
			 "for d in /usr/sbin /sbin /usr/bin /bin; do\n"
			 "  [ -z \"$sshd\" ] && [ -x \"$d/sshd\" ] && sshd=\"$d/sshd\"\n"
			 "  [ -z \"$keygen\" ] && [ -x \"$d/ssh-keygen\" ] && keygen=\"$d/ssh-keygen\"\n"
			 "done\n"
			 "[ -n \"$sshd\" ] && [ -n \"$keygen\" ] || exit 1\n"
			 "mkdir -p /run/sshd /var/empty /" ANTIGRAVITY_DIR "\n"
			 "chmod 755 /run/sshd /var/empty\n"
			 "[ -e " SHARED_STORAGE_TARGET " ] || [ -z \"$PC_STORAGE\" ] || ln -s \"$PC_STORAGE\" " SHARED_STORAGE_TARGET "\n"
			 "[ -f /" ANTIGRAVITY_DIR "/ssh_host_ed25519_key ] || \"$keygen\" -q -t ed25519 -N '' -f /" ANTIGRAVITY_DIR
			 "/ssh_host_ed25519_key\n"
			 "exec \"$sshd\" -D -f /" ANTIGRAVITY_SSHD_CONF "\n",
			 install);
	return n < 0 || (size_t)n >= cap ? -1 : 0;
}

static int give_dir_to_root(void *ctx, int dirfd, const char *name)
{
	const struct session_target *t = ctx;
	if (fchmodat(dirfd, name, 0755, 0))
		return -1;
	return t->ops->chown_at(NULL, dirfd, name, t->id_base, t->id_base);
}

static int write_root_file(const struct session_target *t, const char *rel, const char *text, mode_t mode, unsigned owner)
{
	int fd = open_in_root(t->root_fd, rel, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
	if (fd < 0)
		return -1;
	size_t len = strlen(text);
	int failed = (len > 0 && write(fd, text, len) != (ssize_t)len) || fchmod(fd, mode) ||
		     t->ops->chown_at(NULL, fd, "", owner, owner);
	close(fd);
	return failed ? -1 : 0;
}

static int read_root_file(int root_fd, const char *rel, char *out, size_t cap)
{
	int fd = open_in_root(root_fd, rel, O_RDONLY | O_NOFOLLOW, 0);
	if (fd < 0)
		return -1;
	size_t used = 0;
	for (ssize_t n; used + 1 < cap && (n = read(fd, out + used, cap - 1 - used)) > 0;)
		used += (size_t)n;
	close(fd);
	out[used] = 0;
	return 0;
}

/* Keeps "droid" in /etc/{passwd,group,shadow}, sudoers and /home/droid when Antigravity is switched on
 * for a container that is already running (write_container_files already ran at start). */
static void ensure_droid_in_root(const struct session_target *t)
{
	static char old[ACCOUNT_TEXT_MAX];
	char shell[128] = "/bin/sh", rule[256];
	const char *user = t->user && *t->user ? t->user : "user";
	if (!read_root_file(t->root_fd, "etc/passwd", old, sizeof old)) {
		if (find_login_shell(old, user, shell, sizeof shell) || shell[0] != '/') {
			int bash = open_in_root(t->root_fd, "bin/bash", O_PATH, 0);
			snprintf(shell, sizeof shell, "%s", bash >= 0 ? "/bin/bash" : "/bin/sh");
			if (bash >= 0)
				close(bash);
		}
		char *next = build_antigravity_passwd(old, user, shell);
		if (next) {
			write_root_file(t, "etc/passwd", next, 0644, t->id_base);
			free(next);
		}
	}
	if (!read_root_file(t->root_fd, "etc/group", old, sizeof old)) {
		char *next = build_antigravity_group(old, user);
		if (next) {
			write_root_file(t, "etc/group", next, 0644, t->id_base);
			free(next);
		}
	}
	if (!read_root_file(t->root_fd, "etc/shadow", old, sizeof old)) {
		char *next = build_antigravity_shadow(old);
		if (next) {
			write_root_file(t, "etc/shadow", next, 0600, t->id_base);
			free(next);
		}
	}
	int sudoers = open_in_root(t->root_fd, "etc/sudoers.d", O_PATH, 0);
	if (sudoers >= 0) {
		struct stat st;
		if (!fstat(sudoers, &st) && S_ISDIR(st.st_mode)) {
			int is_droid = !strcmp(user, ANTIGRAVITY_USER);
			snprintf(rule, sizeof rule, "%s ALL=(ALL:ALL) NOPASSWD: ALL\n%s%s", user, is_droid ? "" : ANTIGRAVITY_USER,
				 is_droid ? "" : " ALL=(ALL:ALL) NOPASSWD: ALL\n");
			write_root_file(t, "etc/sudoers.d/pc-containerd", rule, 0440, t->id_base);
		}
		close(sudoers);
	}
	if (strcmp(user, ANTIGRAVITY_USER)) {
		char base[64];
		int dir = open_parent_in_root(t->root_fd, "home/" ANTIGRAVITY_USER, base, sizeof base, give_dir_to_root, (void *)t);
		if (dir >= 0) {
			struct stat st;
			int exists = !fstatat(dir, base, &st, AT_SYMLINK_NOFOLLOW);
			if (!exists || S_ISLNK(st.st_mode)) {
				if (exists)
					unlinkat(dir, base, 0);
				if (!symlinkat(user, dir, base))
					t->ops->chown_at(NULL, dir, base, t->id_base, t->id_base);
			}
			close(dir);
		}
	}
}

int prepare_antigravity_container(const struct session_target *t)
{
	char conf[2048];
	struct antigravity_auth auth;
	unsigned android_user = t->id_base >= HOST_ID_START ? (t->id_base - HOST_ID_START) / AID_USER_OFFSET : 0;
	read_antigravity_auth(t->env, android_user, &auth);
	if (build_antigravity_sshd_config(t->user, auth.ssh_port, conf, sizeof conf))
		return -1;
	if (make_dirs_in_root(t->root_fd, ANTIGRAVITY_DIR, 0755, give_dir_to_root, (void *)t))
		return -1;
	if (write_root_file(t, ANTIGRAVITY_SSHD_CONF, conf, 0644, t->id_base))
		return -1;
	if (write_root_file(t, ANTIGRAVITY_AUTH_KEYS, auth.ssh_key, 0600, t->id_base + CONTAINER_USER_ID))
		return -1;
	ensure_droid_in_root(t);
	return 0;
}

void stop_antigravity_ssh(const struct session_target *t)
{
	char error[256] = "";
	int pty = -1, pid = 0;
	char *argv[] = { "/bin/sh", "-c",
			 "if [ -f /run/pc-antigravity-sshd.pid ]; then kill \"$(cat /run/pc-antigravity-sshd.pid)\" 2>/dev/null; "
			 "rm -f /run/pc-antigravity-sshd.pid; fi",
			 NULL };
	struct exec_spec spec = { t->init_pid, t->cgroup_dir, argv, t->envp, "/", 0, 0, 0, 0, 0, t->id_base, t->env->is_rootless, 0, -1 };
	if (t->ops->exec_in(t->env, &spec, &pty, &pid, error, sizeof error))
		fprintf(stderr, "pc-containerd: stop antigravity ssh: %s\n", error);
}
