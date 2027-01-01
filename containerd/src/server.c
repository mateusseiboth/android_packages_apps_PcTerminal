#define _GNU_SOURCE
#include "server.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "accounts.h"
#include "appwatch.h"
#include "antigravity.h"
#include "audio.h"
#include "autostart.h"
#include "backup.h"
#include "basepkgs.h"
#include "cgroup.h"
#include "console.h"
#include "desktop.h"
#include "devices.h"
#include "switches.h"
#include "hostdev.h"
#include "ids.h"
#include "inroot.h"
#include "json.h"
#include "media.h"
#include "mounts.h"
#include "netpolicy.h"
#include "nodes.h"
#include "runtime.h"
#include "session.h"
#include "settings.h"
#include "store.h"
#include "tar.h"
#include "tar_write.h"
#include "util.h"

#define CONTAINERS_MAX 64
#define ARGV_MAX 64
#define DNS_MAX 3
#define PROGRESS_EVERY_MS 250
#define STOP_WAIT_STEPS 70 /* of STEP_MS: the init gives its processes 5 s */
#define KILL_WAIT_STEPS 20
#define TERM_WAIT_STEPS 20 /* of STEP_MS: a closed app's grace after SIGTERM */
#define STEP_MS 100
/* SIGRTMIN+3 as systemd counts it (glibc's SIGRTMIN is 34; bionic's macro is not the same number). */
#define SYSTEMD_HALT_SIGNAL 37
#define TERMINAL_MAX 1000
#define BACKUP_ZSTD_LEVEL 3
#define BASE_LOG_TAIL 16384 /* bytes of each container's base package log in base_logs */
/* The session's log (autostart.h): PcWayland's pc-portal, the screen casts it starts and the autostart entries
 * write it; its end follows the base log. */
#define PORTAL_LOG_TAIL 8192

struct request {
	struct server *s;
	const struct json *j;
	long long id;
	unsigned user;
	int fd; /* attached to the request; closed after the handler unless it took it (-1) */
	reply_fn reply;
	void *ctx;
	struct store st;
	char message[256];
	long long last_progress_ms;
};

void server_init(struct server *s, const struct sys_env *env, const struct sys_ops *ops)
{
	*s = (struct server){ .env = env, .ops = ops };
}

/* ---- replies ---------------------------------------------------------------------------- */

static const char *const DEFAULT_MESSAGES[][2] = {
	{ "bad_request", "the request is not valid" },  { "bad_name", "the container name is not valid" },
	{ "bad_user", "the user is not valid" },	  { "not_found", "no such container" },
	{ "exists", "a container with that name exists" }, { "running", "the container is running" },
	{ "no_fd", "the request needs an fd" },	  { "bad_archive", "the stream is not a tar archive" },
	{ "no_space", "the disk is full" },		  { "start_failed", "the container could not start" },
	{ "exec_failed", "the command could not run" },	  { "no_icon", "no icon file" },
	{ "not_running", "the container is not running" }, { "no_device", "no such device" },
	{ "busy", "the device is in use" },		  { "share_failed", "the device could not be given to the container" },
	{ "unsupported", "this system cannot share devices" },
	{ "io", "the daemon could not finish" },
	{ "cancelled", "the operation was cancelled" },
};

static const char *find_default_message(const char *code)
{
	for (size_t i = 0; i < sizeof DEFAULT_MESSAGES / sizeof *DEFAULT_MESSAGES; i++)
		if (!strcmp(DEFAULT_MESSAGES[i][0], code))
			return DEFAULT_MESSAGES[i][1];
	return code;
}

static void begin_reply(const struct request *q, struct jw *w)
{
	jw_init(w);
	jw_begin_object(w);
	jw_key_int(w, "id", q->id);
	jw_key_bool(w, "ok", 1);
}

static void send_reply(const struct request *q, struct jw *w, int fd)
{
	jw_end_object(w);
	q->reply(q->ctx, jw_line(w), fd);
	jw_free(w);
}

static void send_ok(const struct request *q)
{
	struct jw w;
	begin_reply(q, &w);
	send_reply(q, &w, -1);
}

static void send_error(const struct request *q, const char *code)
{
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "id", q->id);
	jw_key_bool(&w, "ok", 0);
	jw_key_string(&w, "error", code);
	jw_key_string(&w, "message", *q->message ? q->message : find_default_message(code));
	send_reply(q, &w, -1);
}

static const char *fail(struct request *q, const char *code, const char *message)
{
	snprintf(q->message, sizeof q->message, "%s", message);
	return code;
}

/* ---- containers ------------------------------------------------------------------------- */

static void build_cgroup_path(const struct request *q, const char *name, char *out, size_t cap)
{
	build_cgroup_dir(q->s->env->cgroup_root, q->user, name, out, cap);
}

static int find_running_init(const struct request *q, const char *name)
{
	char dir[PATH_MAX];
	build_cgroup_path(q, name, dir, sizeof dir);
	return find_init_pid(dir, q->s->env->proc);
}

static int open_rootfs(struct request *q, const struct container *c)
{
	char rootfs[PATH_MAX];
	build_container_path(&q->st, q->user, c->name, "rootfs", rootfs, sizeof rootfs);
	return open(rootfs, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

static const char *find_named(struct request *q, const char *key, struct container *c)
{
	const char *name = json_string(q->j, key);
	if (!name)
		return fail(q, "bad_request", "the request needs a name");
	return find_container(&q->st, q->user, name, c) ? "not_found" : NULL;
}

static void write_container(struct jw *w, const struct container *c, int running)
{
	jw_begin_object(w);
	jw_key_string(w, "name", c->name);
	jw_key_string(w, "distro", c->distro);
	jw_key_string(w, "release", c->release);
	jw_key_int(w, "created", c->created);
	jw_key_bool(w, "own_home", c->own_home);
	jw_key_string(w, "microphone", *c->microphone ? c->microphone : MICROPHONE_DEFAULT);
	jw_key_bool(w, "systemd", c->use_systemd);
	jw_key(w, "devices");
	jw_begin_object(w);
	for (int i = 0; i < DEVICE_CLASS_COUNT; i++)
		jw_key_bool(w, DEVICE_CLASS_NAMES[i], c->devices.is_on[i]);
	jw_end_object(w);
	jw_key_string(w, "user", c->user);
	jw_key_string(w, "state", running ? "running" : "stopped");
	jw_end_object(w);
}

static void send_container(const struct request *q, const struct container *c)
{
	struct jw w;
	begin_reply(q, &w);
	jw_key(&w, "container");
	write_container(&w, c, find_running_init(q, c->name) > 0);
	send_reply(q, &w, -1);
}

/* ---- starting and stopping ------------------------------------------------------------- */

/* systemd as the container's init (README, "systemd"): its group is delegated to the container's root, and the
 * processes the daemon starts in it go to a group of their own, as cgroup v2 keeps processes out of a group whose
 * controllers its children use. */
static void prepare_systemd_cgroup(const char *dir, unsigned id_base)
{
	char session[PATH_MAX];
	snprintf(session, sizeof session, "%s/" SESSION_SUBGROUP, dir);
	if (mkdir(session, 0755) && errno != EEXIST)
		fprintf(stderr, "pc-containerd: %s: no session group\n", dir);
	if (delegate_cgroup(dir, id_base) | delegate_cgroup(session, id_base))
		fprintf(stderr, "pc-containerd: %s: the group is not delegated\n", dir);
}

/* The group the daemon's processes of a container join: its own, or the session group under systemd. */
static void build_exec_cgroup_path(const struct request *q, const struct container *c, char *out, size_t cap)
{
	char dir[PATH_MAX];
	build_cgroup_path(q, c->name, dir, sizeof dir);
	snprintf(out, cap, "%s%s", dir, c->use_systemd ? "/" SESSION_SUBGROUP : "");
}

/* Memory and pids accounting for the containers' groups; Android may have enabled some already. The limits go on the
 * group of all containers (what they use together) and on this one (README, "Memory"). */
static void prepare_cgroup(const struct request *q, const struct container *c, const char *dir)
{
	char parent[PATH_MAX], control[PATH_MAX];
	snprintf(parent, sizeof parent, "%s/pc-containers", q->s->env->cgroup_root);
	/* chmod past the daemon's umask (077): the compositor finds a bridge peer's container by these folders. */
	if (!mkdir(parent, 0755))
		chmod(parent, 0755);
	static const char *const CONTROLLERS[] = { "+memory", "+pids" };
	const char *const LEVELS[] = { q->s->env->cgroup_root, parent };
	for (size_t i = 0; i < 2; i++)
		for (size_t k = 0; k < 2; k++) {
			snprintf(control, sizeof control, "%s/cgroup.subtree_control", LEVELS[i]);
			int fd = open(control, O_WRONLY | O_CLOEXEC);
			if (fd >= 0 && write(fd, CONTROLLERS[k], strlen(CONTROLLERS[k])) < 0)
				errno = 0;
			if (fd >= 0)
				close(fd);
		}
	if (!mkdir(dir, 0755))
		chmod(dir, 0755);
	if (q->s->env->is_rootless)
		return;
	apply_memory_limits(parent, q->s->env->proc);
	apply_memory_limits(dir, q->s->env->proc);
	if (c->use_systemd)
		prepare_systemd_cgroup(dir, c->id_base);
}

/* /data/misc/pc-wayland/<user>: owned by that user's system uid (the compositor connects as it and puts
 * wayland-0 there), mode 0711 so the container's uids reach the socket. Put right at every start. */
static void prepare_wayland_dir(const struct server *s, unsigned user)
{
	char name[16];
	struct stat st;
	unsigned owner = user * AID_USER_OFFSET + AID_SYSTEM;
	snprintf(name, sizeof name, "%u", user);
	if (mkdir(s->env->wayland_root, 0711) && errno != EEXIST)
		return;
	int root = open(s->env->wayland_root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (root < 0)
		return;
	mkdirat(root, name, 0711);
	if (!fstatat(root, name, &st, AT_SYMLINK_NOFOLLOW) && S_ISDIR(st.st_mode) &&
	    !s->ops->chown_at(NULL, root, name, owner, owner))
		fchmodat(root, name, 0711, 0);
	close(root);
}

static unsigned read_storage_uid(const struct request *q)
{
	static char text[1 << 20];
	return read_text_file(q->s->env->packages_list, text, sizeof text) ? 0 : find_storage_uid(text, q->user);
}

/* setgid, as vold makes /data/media/<user>: what Android writes in them (Files, a browser's downloads) gets
 * media_rw's group, not MediaProvider's own gid (#595). */
#define OWN_FOLDER_MODE (S_ISGID | 0775)

/* <media_root>/<user>/linux/<name>/home, in the person's storage (README, "Own home"): the folders above it
 * belong to media_rw as Android's own storage folders do, the home to the owner the container's user maps to
 * (MediaProvider's uid, else the user's own host id). Made best effort: without it the init makes a home inside the rootfs. */
static void prepare_own_home(struct request *q, const struct container *c)
{
	const struct sys_env *env = q->s->env;
	unsigned storage_uid = read_storage_uid(q), user_id = c->id_base + CONTAINER_USER_ID;
	struct own_folder {
		const char *name;
		unsigned uid, gid;
		mode_t mode;
	} const folders[] = { { "linux", AID_MEDIA_RW, AID_MEDIA_RW, OWN_FOLDER_MODE },
			      { c->name, AID_MEDIA_RW, AID_MEDIA_RW, OWN_FOLDER_MODE },
			      { "home", storage_uid ? storage_uid : user_id, storage_uid ? AID_MEDIA_RW : user_id, OWN_FOLDER_MODE } };
	char root[PATH_MAX];
	if (!env->media_root)
		return;
	snprintf(root, sizeof root, "%s/%u", env->media_root, q->user);
	int dir = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	for (size_t i = 0; dir >= 0 && i < sizeof folders / sizeof *folders; i++) {
		struct stat st;
		int made = !mkdirat(dir, folders[i].name, folders[i].mode);
		if (made && q->s->ops->chown_at(NULL, dir, folders[i].name, folders[i].uid, folders[i].gid))
			fprintf(stderr, "pc-containerd: %s: own home folder %s keeps its owner\n", c->name, folders[i].name);
		if (made)
			fchmodat(dir, folders[i].name, folders[i].mode, 0);
		int is_dir = !fstatat(dir, folders[i].name, &st, AT_SYMLINK_NOFOLLOW) && S_ISDIR(st.st_mode);
		/* Folders made before the setgid bit get it at the next start (#595). */
		if (is_dir && !(st.st_mode & S_ISGID))
			fchmodat(dir, folders[i].name, (st.st_mode & 07777) | S_ISGID, 0);
		int next = is_dir ? openat(dir, folders[i].name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
		close(dir);
		dir = next;
	}
	if (dir >= 0)
		close(dir);
}

static const char *start_container(struct request *q, const struct container *c, const char *resolv)
{
	char cgroup_dir[PATH_MAX], rootfs[PATH_MAX];
	struct mount_step plan[MOUNT_STEPS_MAX];
	char own_home[PATH_MAX];
	const struct sys_env *env = q->s->env;
	struct pc_features features;
	read_user_features(env, q->user, &features);
	int is_antigravity = is_antigravity_container(&features, c->name);
	struct plan_input in = { env->dev, env->media_root, env->wayland_root, q->user, c->user, env->x11_bundle, env->external_root != NULL,
				 env->system_fonts, env->product_fonts, NULL, !c->devices.is_on[DEVICE_GPU], is_antigravity };
	if (c->own_home) {
		prepare_own_home(q, c);
		build_own_home_path(env->media_root, q->user, c->name, own_home, sizeof own_home);
		in.own_home = own_home;
	}
	int count = build_mount_plan(&in, plan, MOUNT_STEPS_MAX), pid = 0;
	build_cgroup_path(q, c->name, cgroup_dir, sizeof cgroup_dir);
	build_container_path(&q->st, q->user, c->name, "rootfs", rootfs, sizeof rootfs);
	prepare_cgroup(q, c, cgroup_dir);
	/* Before the session: PipeWire's modules need the pipes at their first load. The user's folder is there
	 * since the client (a system app) connected; prepare_wayland_dir then puts it right. */
	if (make_audio_fifos(q->s->ops, env->wayland_root, q->user, c->name, q->user * AID_USER_OFFSET + AID_SYSTEM))
		fprintf(stderr, "pc-containerd: %s: no sound pipes\n", c->name);
	prepare_wayland_dir(q->s, q->user);
	open_container_dirs(&q->st, q->user, c->name); /* containers made before the folders were 0711 */
	struct start_spec spec = { c->name, rootfs, cgroup_dir, c->user, c->id_base, read_storage_uid(q), plan, count, resolv, c->own_home,
				   c->use_systemd, is_antigravity };
	if (count < 0 || q->s->ops->start_init(env, &spec, &pid)) {
		remove_group_tree(cgroup_dir);
		return "start_failed";
	}
	sync_media(env, q->s->ops, pid, c->id_base);
	struct session_target fresh = { .env = env, .ops = q->s->ops, .root_fd = open_rootfs(q, c) };
	if (fresh.root_fd >= 0) {
		clear_update_state(&fresh);
		close(fresh.root_fd);
	}
	sync_host_devices(env, q->s->ops, pid, c->id_base, &features, &c->devices);
	return NULL;
}

static int is_cgroup_empty(const char *dir) { return is_group_empty(dir); }

static int wait_until_empty(const struct request *q, const char *dir, int steps)
{
	for (int i = 0; i < steps && !is_cgroup_empty(dir); i++)
		q->s->ops->sleep_ms(STEP_MS);
	return is_cgroup_empty(dir);
}

/* The init gives its processes 5 s after SIGTERM; when it ends, the kernel ends its pid namespace. */
static void wait_for_init(const struct request *q, const char *dir)
{
	for (int i = 0; i < STOP_WAIT_STEPS && !is_cgroup_empty(dir) && find_init_pid(dir, q->s->env->proc) > 0; i++)
		q->s->ops->sleep_ms(STEP_MS);
}

/* cgroup.kill (Linux 5.14) ends every process at once; the init's SIGKILL ends its pid namespace. */
static void kill_group(const struct request *q, const char *dir, int init)
{
	char path[PATH_MAX + 32];
	snprintf(path, sizeof path, "%s/cgroup.kill", dir);
	if (q->s->env->is_rootless || save_text_file(path, "1", 0644))
		q->s->ops->send_signal(init, SIGKILL);
}

static void remove_cgroup(const struct request *q, const char *dir)
{
	for (int i = 0; i < KILL_WAIT_STEPS && remove_group_tree(dir) && errno == EBUSY; i++)
		q->s->ops->sleep_ms(STEP_MS);
}

static void stop_container(struct request *q, const struct container *c)
{
	char dir[PATH_MAX];
	build_cgroup_path(q, c->name, dir, sizeof dir);
	int init = find_init_pid(dir, q->s->env->proc);
	if (init > 0) {
		/* systemd takes SIGTERM as "re-execute yourself"; it halts on SIGRTMIN+3, as in every container manager. */
		q->s->ops->send_signal(init, c->use_systemd ? SYSTEMD_HALT_SIGNAL : SIGTERM);
		wait_for_init(q, dir);
	}
	init = find_init_pid(dir, q->s->env->proc);
	if (init > 0) {
		kill_group(q, dir, init);
		wait_until_empty(q, dir, KILL_WAIT_STEPS);
	}
	remove_cgroup(q, dir);
}

/* ---- handlers --------------------------------------------------------------------------- */

static void start_user_session(struct request *q, const struct container *c, int applies_settings);

static const char *handle_version(struct request *q)
{
	struct jw w;
	begin_reply(q, &w);
	jw_key_int(&w, "protocol", PROTOCOL_VERSION);
	send_reply(q, &w, -1);
	return NULL;
}

static const char *handle_list(struct request *q)
{
	struct container list[CONTAINERS_MAX];
	int n = list_containers(&q->st, q->user, list, CONTAINERS_MAX);
	struct jw w;
	begin_reply(q, &w);
	jw_key(&w, "containers");
	jw_begin_array(&w);
	for (int i = 0; i < n; i++)
		write_container(&w, &list[i], find_running_init(q, list[i].name) > 0);
	jw_end_array(&w);
	send_reply(q, &w, -1);
	return NULL;
}

/* ---- create ----------------------------------------------------------------------------- */

static int is_label(const char *s)
{
	size_t len = s ? strlen(s) : 0;
	if (!len || len > 63)
		return 0;
	for (size_t i = 0; i < len; i++)
		if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-", s[i]))
			return 0;
	return 1;
}

static long long read_clock_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void send_progress(void *ctx, const struct tar_progress *p)
{
	struct request *q = ctx;
	long long now = read_clock_ms();
	if (p->files > 1 && now - q->last_progress_ms < PROGRESS_EVERY_MS)
		return;
	q->last_progress_ms = now;
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "id", q->id);
	jw_key_string(&w, "event", "progress");
	jw_key_int(&w, "bytes", (long long)p->bytes);
	jw_key_int(&w, "files", (long long)p->files);
	send_reply(q, &w, -1);
}

static int chown_entry(void *ctx, int dirfd, const char *name, unsigned uid, unsigned gid)
{
	struct request *q = ctx;
	return q->s->ops->chown_at(NULL, dirfd, name, uid, gid);
}

static const char *check_create(struct request *q, struct container *c)
{
	const char *name = json_string(q->j, "name"), *user = json_string(q->j, "user");
	const char *distro = json_string(q->j, "distro"), *release = json_string(q->j, "release");
	if (!is_valid_name(name))
		return "bad_name";
	if (!is_valid_user_name(user ? user : "user"))
		return "bad_user";
	if (!is_label(distro) || !is_label(release))
		return fail(q, "bad_request", "distro and release are needed");
	if (q->fd < 0)
		return "no_fd";
	*c = (struct container){ .created = (long long)time(NULL), .id_base = find_host_id_base(q->user) };
	init_device_classes(&c->devices);
	snprintf(c->name, sizeof c->name, "%s", name);
	snprintf(c->distro, sizeof c->distro, "%s", distro);
	snprintf(c->release, sizeof c->release, "%s", release);
	snprintf(c->user, sizeof c->user, "%s", user ? user : "user");
	c->own_home = json_bool(q->j, "own_home", 0);
	return NULL;
}

static const char *extract_rootfs(struct request *q, const struct container *c)
{
	char rootfs[PATH_MAX];
	build_container_path(&q->st, q->user, c->name, "rootfs", rootfs, sizeof rootfs);
	int root = open(rootfs, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (root < 0)
		return "io";
	struct tar_target t = { .root_fd = root, .id_base = c->id_base, .chown_at = chown_entry, .ctx = q, .on_progress = send_progress };
	const char *error = extract_tar(q->fd, &t, NULL);
	if (!error && q->s->ops->chown_at(NULL, root, "", c->id_base, c->id_base))
		error = "io";
	close(root);
	return error;
}

/* The sound and graphics packages are pending (basepkgs.h) until the first install works. */
static void mark_new_container(struct request *q, const struct container *c)
{
	struct session_target t = { .env = q->s->env, .ops = q->s->ops, .root_fd = open_rootfs(q, c), .id_base = c->id_base, .distro = c->distro };
	if (t.root_fd < 0)
		return;
	mark_base_packages(&t);
	close(t.root_fd);
}

static const char *handle_create(struct request *q)
{
	struct container c, existing;
	const char *error = check_create(q, &c);
	if (error)
		return error;
	if (!find_container(&q->st, q->user, c.name, &existing))
		return "exists";
	if (add_container_dirs(&q->st, q->user, c.name))
		return errno == EEXIST ? "exists" : "io";
	error = extract_rootfs(q, &c);
	error = error ? error : save_container(&q->st, q->user, &c) ? "io" : NULL;
	if (error) {
		remove_container(&q->st, q->user, c.name);
		return error;
	}
	if (c.own_home)
		prepare_own_home(q, &c);
	mark_new_container(q, &c);
	send_container(q, &c);
	return NULL;
}

/* ---- start, stop, delete, rename -------------------------------------------------------- */

static const char *read_resolv(struct request *q, const char *key, char *out, size_t cap, const char **resolv)
{
	const struct json *dns = json_find(q->j, key);
	const char *servers[DNS_MAX];
	size_t n = json_count(dns);
	*resolv = NULL;
	if (!dns)
		return NULL;
	if (dns->type != JSON_ARRAY || n > DNS_MAX)
		return fail(q, "bad_request", "dns and vpn_dns are lists of at most 3 addresses");
	for (size_t i = 0; i < n; i++) {
		servers[i] = json_at(dns, i)->type == JSON_STRING ? json_at(dns, i)->str : "";
	}
	if (build_resolv_conf(servers, (int)n, out, cap))
		return fail(q, "bad_request", "dns holds something that is not an address");
	*resolv = out;
	return NULL;
}

/* The network the containers use: the request's `dns` (the physical network's), and, when it names the active
 * VPN (vpn_net_id, vpn_dns), the policy applied (netpolicy.h) and the VPN's name servers when the containers
 * follow it now. Without vpn_net_id the policy is left as it is. */
static const char *build_resolv(struct request *q, char *out, size_t cap, const char **resolv)
{
	char vpn_text[512];
	const char *vpn_resolv = NULL;
	long long net_id = 0;
	struct pc_features f;
	const char *error = read_resolv(q, "dns", out, cap, resolv);
	if (error || !json_find(q->j, "vpn_net_id"))
		return error;
	if (json_int(q->j, "vpn_net_id", &net_id) || net_id < 0 || net_id > VPN_NET_ID_MAX)
		return fail(q, "bad_request", "vpn_net_id is a network id, 0 for none");
	error = read_resolv(q, "vpn_dns", vpn_text, sizeof vpn_text, &vpn_resolv);
	if (error)
		return error;
	read_user_features(q->s->env, q->user, &f);
	long long applied = apply_network_policy(q->s->env, q->s->ops, q->user, &f, net_id);
	if (applied && vpn_resolv) {
		snprintf(out, cap, "%s", vpn_resolv);
		*resolv = out;
	}
	return NULL;
}

static void send_state(const struct request *q, const char *state)
{
	struct jw w;
	begin_reply(q, &w);
	jw_key_string(&w, "state", state);
	send_reply(q, &w, -1);
}

/* A running container keeps the file its last start wrote, and the network may have changed since (a hotspot
 * hands out another name server each time): a start that brings the current ones rewrites it. */
static void refresh_resolv(const struct request *q, const struct container *c, const char *resolv)
{
	char rootfs[PATH_MAX], path[PATH_MAX + 32];
	if (!resolv)
		return;
	build_container_path(&q->st, q->user, c->name, "rootfs", rootfs, sizeof rootfs);
	snprintf(path, sizeof path, "%s/etc/resolv.conf", rootfs);
	save_text_file(path, resolv, 0644);
}

static const char *handle_start(struct request *q)
{
	struct container c;
	char text[512];
	const char *resolv = NULL;
	const char *error = find_named(q, "name", &c);
	int is_new = !error && find_running_init(q, c.name) < 0;
	error = error ? error : build_resolv(q, text, sizeof text, &resolv);
	if (is_new && !error)
		error = start_container(q, &c, resolv);
	if (error)
		return error;
	if (!is_new)
		refresh_resolv(q, &c, resolv);
	start_user_session(q, &c, is_new);
	send_state(q, "running");
	return NULL;
}

/* The network changed while containers run: the policy follows the VPN and every running container gets the
 * name servers of the network it now uses. */
static const char *handle_network(struct request *q)
{
	char text[512];
	const char *resolv = NULL;
	struct container list[CONTAINERS_MAX];
	const char *error = build_resolv(q, text, sizeof text, &resolv);
	if (error)
		return error;
	int n = list_containers(&q->st, q->user, list, CONTAINERS_MAX);
	for (int i = 0; i < n; i++)
		if (find_running_init(q, list[i].name) > 0)
			refresh_resolv(q, &list[i], resolv);
	struct net_state st;
	read_net_state(q->s->env, q->user, &st);
	struct jw w;
	begin_reply(q, &w);
	jw_key_int(&w, "vpn_net_id", st.applied_net_id);
	send_reply(q, &w, -1);
	return NULL;
}

static const char *handle_stop(struct request *q)
{
	struct container c;
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	stop_container(q, &c);
	send_state(q, "stopped");
	return NULL;
}

/* Keeps features.json in sync when the container chosen for Antigravity is renamed or deleted. */
static void update_antigravity_name(const struct request *q, const char *old_name, const char *new_name)
{
	struct pc_features f;
	char path[PATH_MAX];
	build_features_path(q->s->env, q->user, path, sizeof path);
	read_features(path, &f);
	if (!is_antigravity_container(&f, old_name))
		return;
	snprintf(f.antigravity, sizeof f.antigravity, "%s", new_name ? new_name : "");
	save_features(path, &f);
}

static const char *handle_delete(struct request *q)
{
	struct container c;
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	stop_container(q, &c);
	if (remove_container(&q->st, q->user, c.name))
		return "io";
	remove_audio_fifos(q->s->env->wayland_root, q->user, c.name);
	update_antigravity_name(q, c.name, NULL);
	send_ok(q);
	return NULL;
}

/* <media_root>/<user>/linux/<name>: what an own home leaves in the storage, also after the container is deleted. */
static void build_own_folder_path(const struct request *q, const char *name, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%u/linux/%s", q->s->env->media_root ? q->s->env->media_root : "", q->user, name);
}

static int has_own_home_folder(const struct request *q, const char *name)
{
	char path[PATH_MAX];
	struct stat st;
	build_own_folder_path(q, name, path, sizeof path);
	return !lstat(path, &st);
}

/* The home goes with the new name, so linux/<name>/home keeps showing the container's files. */
static void rename_own_home_folder(const struct request *q, const char *name, const char *new_name)
{
	char from[PATH_MAX], to[PATH_MAX];
	build_own_folder_path(q, name, from, sizeof from);
	build_own_folder_path(q, new_name, to, sizeof to);
	if (rename(from, to) && errno != ENOENT)
		fprintf(stderr, "pc-containerd: %s: the own home folder stays at linux/%s\n", new_name, name);
}

static const char *handle_rename(struct request *q)
{
	struct container c, renamed;
	const char *new_name = json_string(q->j, "new_name");
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	if (!is_valid_name(new_name))
		return "bad_name";
	if (find_running_init(q, c.name) > 0)
		return "running";
	if (c.own_home && has_own_home_folder(q, new_name))
		return "exists";
	if (rename_container(&q->st, q->user, c.name, new_name))
		return errno == EEXIST || errno == ENOTEMPTY ? "exists" : "io";
	if (c.own_home)
		rename_own_home_folder(q, c.name, new_name);
	remove_audio_fifos(q->s->env->wayland_root, q->user, c.name); /* the next start makes the new name's */
	update_antigravity_name(q, c.name, new_name);
	if (find_container(&q->st, q->user, new_name, &renamed))
		return "io";
	send_container(q, &renamed);
	return NULL;
}

/* The person's choices for one container (PROTOCOL.md, container_options): the microphone ("ask", "allow", "deny"),
 * which the compositor reads from list, and systemd as the init, from the next start. */
static const char *handle_container_options(struct request *q)
{
	struct container c;
	const char *error = find_named(q, "name", &c);
	const struct json *systemd = json_find(q->j, "systemd");
	const char *microphone = json_string(q->j, "microphone");
	if (error)
		return error;
	if ((json_find(q->j, "microphone") && !is_microphone_choice(microphone)) || (systemd && systemd->type != JSON_BOOL))
		return fail(q, "bad_request", "microphone is ask, allow or deny, systemd true or false");
	if (microphone)
		snprintf(c.microphone, sizeof c.microphone, "%s", microphone);
	c.use_systemd = systemd ? systemd->boolean : c.use_systemd;
	if ((microphone || systemd) && save_container(&q->st, q->user, &c))
		return "io";
	send_container(q, &c);
	return NULL;
}

/* ---- exec ------------------------------------------------------------------------------- */

struct exec_request {
	char *argv[ARGV_MAX + 1];
	char shell[256], home[64], storage[64], cwd[PATH_MAX];
	const char *account;
	unsigned uid;
	int use_pty, rows, cols;
	struct pc_settings settings;
	char lang[48];
	int has_fcitx5;
	char path[EXEC_PATH_MAX];
	struct exec_env env;
};

static int read_terminal_size(const struct request *q, int *rows, int *cols)
{
	long long r = 24, c = 80;
	if ((json_find(q->j, "rows") && json_int(q->j, "rows", &r)) || (json_find(q->j, "cols") && json_int(q->j, "cols", &c)))
		return -1;
	if (r < 1 || r > TERMINAL_MAX || c < 1 || c > TERMINAL_MAX)
		return -1;
	*rows = (int)r;
	*cols = (int)c;
	return 0;
}

static void set_account(struct exec_request *x, const struct container *c, int is_root)
{
	x->account = is_root ? "root" : c->user;
	x->uid = is_root ? 0 : CONTAINER_USER_ID;
	snprintf(x->home, sizeof x->home, is_root ? "/root" : "/home/%s", c->user);
	snprintf(x->storage, sizeof x->storage, c->own_home ? ANDROID_STORAGE_TARGET : "/home/%s", c->user);
}

static const char *read_account(struct request *q, const struct container *c, struct exec_request *x)
{
	const char *user = json_string(q->j, "user");
	if (json_find(q->j, "user") && !user)
		return "bad_user";
	int is_root = user && !strcmp(user, "root");
	if (user && !is_root && strcmp(user, c->user))
		return "bad_user";
	set_account(x, c, is_root);
	return NULL;
}

/* The account's login shell from the container's /etc/passwd, else /bin/sh. */
static void read_shell(struct request *q, const struct container *c, struct exec_request *x)
{
	static char passwd[1 << 16];
	char rootfs[PATH_MAX];
	build_container_path(&q->st, q->user, c->name, "rootfs", rootfs, sizeof rootfs);
	int root = open(rootfs, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	int fd = root >= 0 ? open_in_root(root, "etc/passwd", O_RDONLY | O_NONBLOCK, 0) : -1;
	ssize_t n = fd >= 0 ? read(fd, passwd, sizeof passwd - 1) : -1;
	passwd[n > 0 ? n : 0] = 0;
	if (fd >= 0)
		close(fd);
	if (root >= 0)
		close(root);
	if (find_login_shell(passwd, x->account, x->shell, sizeof x->shell) || x->shell[0] != '/')
		snprintf(x->shell, sizeof x->shell, "/bin/sh");
}

static const char *read_argv(struct request *q, struct exec_request *x)
{
	static char login_flag[] = "-l";
	const struct json *argv = json_find(q->j, "argv");
	size_t n = json_count(argv);
	if (!argv) {
		x->argv[0] = x->shell;
		x->argv[1] = login_flag;
		x->argv[2] = NULL;
		return NULL;
	}
	if (argv->type != JSON_ARRAY || n < 1 || n > ARGV_MAX)
		return fail(q, "bad_request", "argv is a list of 1 to 64 strings");
	for (size_t i = 0; i < n; i++) {
		if (json_at(argv, i)->type != JSON_STRING)
			return fail(q, "bad_request", "argv is a list of 1 to 64 strings");
		x->argv[i] = json_at(argv, i)->str;
	}
	x->argv[n] = NULL;
	return NULL;
}

static const char *read_env(struct request *q, struct exec_request *x)
{
	const struct json *env = json_find(q->j, "env");
	const char *keys[EXEC_ENV_MAX], *values[EXEC_ENV_MAX];
	int n = 0;
	if (env && env->type != JSON_OBJECT)
		return fail(q, "bad_request", "env is an object of strings");
	for (const struct json *m = env ? env->child : NULL; m; m = m->next) {
		if (m->type != JSON_STRING || n == EXEC_ENV_MAX)
			return fail(q, "bad_request", "env is an object of strings");
		keys[n] = m->key;
		values[n++] = m->str;
	}
	struct env_input in = { x->account, x->uid, x->home, x->shell, x->use_pty, x->lang, x->settings.cursor_size, x->storage,
				x->has_fcitx5, x->path };
	return build_exec_env(&x->env, &in, keys, values, n) ? fail(q, "bad_request", "env has a name that is not valid") : NULL;
}

/* <data_root>/<user>/settings.json: Android's settings, sent by the compositor (handle_settings). */
static void build_settings_path(const struct request *q, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%u/" SETTINGS_FILE, q->s->env->data_root, q->user);
}

/* Whether Fcitx5 is installed in the rootfs, where the distros put it (#734). */
static int has_fcitx5(int root)
{
	static const char *const PATHS[] = { "usr/bin/fcitx5", "usr/local/bin/fcitx5" };
	for (size_t i = 0; root >= 0 && i < sizeof PATHS / sizeof *PATHS; i++) {
		int fd = open_in_root(root, PATHS[i], O_PATH, 0);
		if (fd >= 0) {
			close(fd);
			return 1;
		}
	}
	return 0;
}

/* The PATH the container's /etc/environment sets (Ubuntu's does), "" when none: the launch's PATH (#794). */
static void read_environment_path(int root, char *out, size_t cap)
{
	static char environment[8192];
	int fd = root >= 0 ? open_in_root(root, "etc/environment", O_RDONLY | O_NONBLOCK, 0) : -1;
	ssize_t n = fd >= 0 ? read(fd, environment, sizeof environment - 1) : -1;
	environment[n > 0 ? n : 0] = 0;
	if (fd >= 0)
		close(fd);
	find_environment(environment, "PATH", out, cap);
}

/* Android's settings and the LANG they give in this container (settings.h), its input method and its PATH. */
static void read_exec_settings(struct request *q, const struct container *c, struct exec_request *x)
{
	char path[PATH_MAX];
	build_settings_path(q, path, sizeof path);
	read_settings(path, &x->settings);
	int root = open_rootfs(q, c);
	build_lang(root, &x->settings, x->lang, sizeof x->lang);
	x->has_fcitx5 = has_fcitx5(root);
	read_environment_path(root, x->path, sizeof x->path);
	if (root >= 0)
		close(root);
}

static const char *read_exec(struct request *q, const struct container *c, struct exec_request *x)
{
	const char *cwd = json_string(q->j, "cwd");
	const char *error = read_account(q, c, x);
	if (error)
		return error;
	x->use_pty = json_bool(q->j, "pty", 0);
	if (read_terminal_size(q, &x->rows, &x->cols))
		return fail(q, "bad_request", "rows and cols go from 1 to 1000");
	read_shell(q, c, x);
	read_exec_settings(q, c, x);
	snprintf(x->cwd, sizeof x->cwd, "%s", cwd && cwd[0] == '/' ? cwd : x->home);
	error = read_argv(q, x);
	return error ? error : read_env(q, x);
}

/* The container's rootfs and its user's home (Android's storage, PROTOCOL.md "Container layout"). */
struct opened_places {
	struct app_places places;
	char home[64];
};

static int open_places(struct request *q, const struct container *c, struct opened_places *o)
{
	char storage[PATH_MAX];
	const char *media_root = q->s->env->media_root ? q->s->env->media_root : "";
	snprintf(o->home, sizeof o->home, "/home/%s", c->user);
	/* The apps of the home's own data folders: the person's storage, or the container's own home folder. */
	if (c->own_home)
		build_own_home_path(media_root, q->user, c->name, storage, sizeof storage);
	else
		snprintf(storage, sizeof storage, "%s/%u", media_root, q->user);
	o->places.root_fd = open_rootfs(q, c);
	o->places.home_fd = q->s->env->media_root ? open(storage, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
	o->places.home = o->home;
	return o->places.root_fd < 0 ? -1 : 0;
}

static void close_places(struct opened_places *o)
{
	if (o->places.root_fd >= 0)
		close(o->places.root_fd);
	if (o->places.home_fd >= 0)
		close(o->places.home_fd);
}

/* What the session helpers (session.h) need of a running container. root_fd is the caller's to close, when it is
 * not negative. False when the rootfs or the init cannot be had, or the environment does not fit. */
static int build_session_target(struct request *q, const struct container *c, struct session_target *t)
{
	static struct exec_request x;
	static char cgroup_dir[PATH_MAX];
	set_account(&x, c, 0);
	read_shell(q, c, &x);
	read_exec_settings(q, c, &x);
	struct env_input in = { x.account, x.uid, x.home, x.shell, 0, x.lang, x.settings.cursor_size, x.storage, x.has_fcitx5,
				x.path };
	int root = open_rootfs(q, c);
	build_exec_cgroup_path(q, c, cgroup_dir, sizeof cgroup_dir);
	*t = (struct session_target){ q->s->env, q->s->ops, root, cgroup_dir, find_running_init(q, c->name), c->id_base, x.env.vars, x.home,
				      c->name, &x.settings, c->distro, c->use_systemd, c->user };
	return root >= 0 && t->init_pid > 0 && !build_exec_env(&x.env, &in, NULL, NULL, 0);
}

/* The autostart entries of the container's user and distro (session.h), its home read as the menu reads it. */
static void run_container_autostart(struct request *q, const struct container *c, const struct session_target *t)
{
	struct opened_places o = { { -1, -1, "" }, "" };
	if (!open_places(q, c, &o))
		run_autostart(t, &o.places);
	close_places(&o);
}

/* The bus, sound and X11 of the container's user (session.h); what runs already is left alone. Host trials
 * map only container root, so the user's programs cannot run there. With applies_settings (a container that
 * just started, or new settings) Android's time zone and appearance are written too, and the autostart entries
 * run (once per run of the container: new settings find them started). */
static void start_user_session(struct request *q, const struct container *c, int applies_settings)
{
	struct session_target t;
	if (q->s->env->is_rootless)
		return;
	if (build_session_target(q, c, &t)) {
		start_session(&t);
		if (applies_settings) {
			apply_settings(&t);
			run_container_autostart(q, c, &t);
		}
	}
	if (t.root_fd >= 0)
		close(t.root_fd);
}

static void send_exec_reply(const struct request *q, int pid, int pty, const char *launch)
{
	struct jw w;
	begin_reply(q, &w);
	jw_key_int(&w, "pid", pid);
	if (pty >= 0)
		jw_key_bool(&w, "fd", 1);
	if (launch)
		jw_key_string(&w, "launch", launch);
	send_reply(q, &w, pty);
}

/* ---- launches (README, "Launches") ------------------------------------------------------- */

#define LAUNCHES_DIR "launches"
#define LAUNCH_ID_MAX 48
#define LAUNCH_KEEP_SECONDS 3600
#define LAUNCH_WAIT_MAX_MS 10000
#define LAUNCH_RECORD_MAX 16384
#define LAUNCH_EXIT_WAIT_MS 120000

static void build_launches_path(const struct request *q, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%u/" LAUNCHES_DIR, q->s->env->data_root, q->user);
}

/* Records older than an hour go: nobody asks about a launch that long after it. */
static void remove_old_launches(const char *dir)
{
	time_t now = time(NULL);
	DIR *d = opendir(dir);
	int dir_fd = d ? dirfd(d) : -1;
	for (struct dirent *e; d && (e = readdir(d));) {
		struct stat st;
		if (e->d_name[0] != 'L' || fstatat(dir_fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) || now - st.st_mtime < LAUNCH_KEEP_SECONDS)
			continue;
		unlinkat(dir_fd, e->d_name, 0);
	}
	if (d)
		closedir(d);
}

/* A new, empty record (the launch runs while it is empty), root's alone; its fd, or -1. */
static int create_launch_record(const struct request *q, char *id, size_t cap)
{
	static unsigned counter;
	char dir[PATH_MAX];
	build_launches_path(q, dir, sizeof dir);
	if (make_dirs(dir, 0700))
		return -1;
	remove_old_launches(dir);
	int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	snprintf(id, cap, "L%lld-%d-%u", (long long)time(NULL), (int)getpid(), counter++);
	int fd = dfd >= 0 ? openat(dfd, id, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
	if (dfd >= 0)
		close(dfd);
	return fd;
}

static int is_launch_id(const char *id)
{
	size_t len = id ? strlen(id) : 0;
	return len > 1 && len < LAUNCH_ID_MAX && id[0] == 'L' && strspn(id + 1, "0123456789-") == len - 1;
}

/* The record of a launch (empty while it runs), waiting up to wait_ms for the supervisor to write it; NULL while it
 * runs. The caller frees it. */
static struct json *wait_for_launch_record(const struct request *q, const char *path, long long wait_ms)
{
	static char text[LAUNCH_RECORD_MAX];
	/* The supervisor writes the newline after the object: a record without it is still being written. */
	int is_done = 0;
	for (long long waited = 0; !(is_done = !read_text_file(path, text, sizeof text) && strchr(text, '\n')) && waited < wait_ms;
	     waited += STEP_MS)
		q->s->ops->sleep_ms(STEP_MS);
	return is_done ? json_parse(text) : NULL;
}

static void write_launch_end(struct jw *w, const struct json *record)
{
	long long n = 0;
	jw_key_int(w, "status", json_int(record, "status", &n) ? -1 : n);
	jw_key_int(w, "signal", json_int(record, "signal", &n) ? 0 : n);
	jw_key_int(w, "elapsed_ms", json_int(record, "elapsed_ms", &n) ? 0 : n);
	jw_key_string(w, "stderr", json_string(record, "stderr") ? json_string(record, "stderr") : "");
}

static void build_launch_path(const struct request *q, const char *id, char *out, size_t cap)
{
	char dir[PATH_MAX];
	build_launches_path(q, dir, sizeof dir);
	snprintf(out, cap, "%s/%.47s", dir, id);
}

/* How a followed launch is doing: running while its record is empty, else the record the supervisor wrote. With
 * wait_ms the answer waits up to that long for the end. */
static const char *handle_launch_status(struct request *q)
{
	char path[PATH_MAX + LAUNCH_ID_MAX];
	const char *id = json_string(q->j, "launch");
	long long wait_ms = 0;
	if (!is_launch_id(id) || (json_find(q->j, "wait_ms") && (json_int(q->j, "wait_ms", &wait_ms) || wait_ms < 0)))
		return fail(q, "bad_request", "launch is the id exec gave, wait_ms a number of milliseconds");
	wait_ms = wait_ms > LAUNCH_WAIT_MAX_MS ? LAUNCH_WAIT_MAX_MS : wait_ms;
	build_launch_path(q, id, path, sizeof path);
	if (access(path, F_OK))
		return "not_found";
	struct json *record = wait_for_launch_record(q, path, wait_ms);
	struct jw w;
	begin_reply(q, &w);
	jw_key_string(&w, "state", record ? "exited" : "running");
	if (record)
		write_launch_end(&w, record);
	json_free(record);
	send_reply(q, &w, -1);
	return NULL;
}

/* After the reply to a followed exec, on the same connection: {"id":N,"event":"exit","pid":...} when the command
 * ends within LAUNCH_EXIT_WAIT_MS (an app that dies while it opens). An app still running then gets no event; ask
 * launch_status later. */
static void send_exit_event(const struct request *q, const char *id, int pid)
{
	char path[PATH_MAX + LAUNCH_ID_MAX];
	build_launch_path(q, id, path, sizeof path);
	struct json *record = wait_for_launch_record(q, path, LAUNCH_EXIT_WAIT_MS);
	if (!record)
		return;
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "id", q->id);
	jw_key_string(&w, "event", "exit");
	jw_key_int(&w, "pid", pid);
	write_launch_end(&w, record);
	send_reply(q, &w, -1);
	json_free(record);
}

/* Why the sound and graphics script failed (basepkgs.h), as the error code of provision; anything else is
 * provision_failed. */
static const struct {
	int failure;
	const char *code;
	const char *message;
} PROVISION_FAILURES[] = {
	{ BASE_FAIL_REFRESH, "provision_offline", "the packages could not be downloaded" },
	{ BASE_FAIL_KEYS, "provision_keys", "the package signatures could not be checked: the keyring is out of date" },
	{ BASE_FAIL_INSTALL, "provision_refused", "the package manager refused the sound packages" },
};

static const char *fail_provision(struct request *q, int failure)
{
	for (size_t i = 0; i < sizeof PROVISION_FAILURES / sizeof *PROVISION_FAILURES; i++)
		if (PROVISION_FAILURES[i].failure == failure)
			return fail(q, PROVISION_FAILURES[i].code, PROVISION_FAILURES[i].message);
	return fail(q, "provision_failed", "the sound and graphics packages could not be installed");
}

/* Installs the sound and graphics packages (basepkgs.h), starting the container when it is stopped, and answers when
 * they are in: at the end of a creation, and for a container made before they were. The session follows, so PipeWire
 * runs at once. */
static const char *handle_provision(struct request *q)
{
	struct container c;
	struct session_target t;
	char text[512];
	const char *resolv = NULL;
	const char *error = find_named(q, "name", &c);
	int is_new = !error && find_running_init(q, c.name) < 0;
	error = error ? error : build_resolv(q, text, sizeof text, &resolv);
	if (is_new && !error)
		error = start_container(q, &c, resolv);
	if (error)
		return error;
	if (!is_new)
		refresh_resolv(q, &c, resolv);
	int failure = build_session_target(q, &c, &t) ? install_base_packages(&t) : -1;
	if (t.root_fd >= 0)
		close(t.root_fd);
	if (failure)
		return fail_provision(q, failure);
	start_user_session(q, &c, is_new);
	send_state(q, "running");
	return NULL;
}

/* The end of a log of the container (rel, in its rootfs) in out, from its first whole line; NULL when it has none. A
 * container's process writes the file: only a regular one is read, and a pipe never blocks the daemon. */
static const char *read_log_tail(int root, const char *rel, char *out, size_t cap)
{
	struct stat st;
	int fd = root >= 0 ? open_in_root(root, rel, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0) : -1;
	int is_file = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode);
	off_t start = is_file && st.st_size >= (off_t)cap ? st.st_size - (off_t)(cap - 1) : 0;
	ssize_t n = is_file ? pread(fd, out, cap - 1, start) : -1;
	if (fd >= 0)
		close(fd);
	if (n < 0)
		return NULL;
	out[n] = 0;
	char *line = start ? strchr(out, '\n') : NULL;
	return line ? line + 1 : out;
}

/* The container's logs for Diagnostics, in this order: its sound and graphics log (basepkgs.h), the session's (autostart.h,
 * the portal's), PcWayland's camera bridge's (x11/pc-camera writes it), the app store's failed tasks (the app's
 * StoreErrors writes it, #735), then systemd's console (console.h, #799). Each but the first comes under a
 * "--- /<path> ---" line. */
#define CAMERA_LOG "var/tmp/pc-camera.log"
#define CAMERA_LOG_TAIL 8192
#define STORE_LOG "var/tmp/pc-store.log"
#define STORE_LOG_TAIL 8192
#define SYSTEMD_LOG_TAIL 8192
static const struct {
	const char *rel;
	size_t tail; /* at most BASE_LOG_TAIL */
} CONTAINER_LOGS[] = { { BASE_LOG, BASE_LOG_TAIL },
		       { SESSION_LOG, PORTAL_LOG_TAIL },
		       { CAMERA_LOG, CAMERA_LOG_TAIL },
		       { STORE_LOG, STORE_LOG_TAIL },
		       { SYSTEMD_LOG, SYSTEMD_LOG_TAIL } };
#define CONTAINER_LOGS_MAX (BASE_LOG_TAIL + PORTAL_LOG_TAIL + CAMERA_LOG_TAIL + STORE_LOG_TAIL + SYSTEMD_LOG_TAIL + 256)

/* NULL when the container has none of them. */
static const char *read_container_logs(struct request *q, const struct container *c, char *out, size_t cap)
{
	static char tail[BASE_LOG_TAIL];
	int root = open_rootfs(q, c), found = 0;
	size_t used = 0;
	*out = 0;
	for (size_t i = 0; i < sizeof CONTAINER_LOGS / sizeof *CONTAINER_LOGS && used + 1 < cap; i++) {
		const char *log = read_log_tail(root, CONTAINER_LOGS[i].rel, tail, CONTAINER_LOGS[i].tail);
		if (!log)
			continue;
		int n = snprintf(out + used, cap - used, "%s%s%s%s", i ? "\n--- /" : "", i ? CONTAINER_LOGS[i].rel : "",
				 i ? " ---\n" : "", log);
		used = n < 0 || (size_t)n >= cap - used ? cap - 1 : used + (size_t)n;
		found = 1;
	}
	if (root >= 0)
		close(root);
	return found ? out : NULL;
}

/* The logs of the user's containers, for the Diagnostics log zip. */
static const char *handle_base_logs(struct request *q)
{
	static struct container list[CONTAINERS_MAX];
	static char text[CONTAINER_LOGS_MAX];
	int n = list_containers(&q->st, q->user, list, CONTAINERS_MAX);
	struct jw w;
	begin_reply(q, &w);
	jw_key(&w, "logs");
	jw_begin_array(&w);
	for (int i = 0; i < n; i++) {
		const char *log = read_container_logs(q, &list[i], text, sizeof text);
		if (!log)
			continue;
		jw_begin_object(&w);
		jw_key_string(&w, "name", list[i].name);
		jw_key_string(&w, "distro", list[i].distro);
		jw_key_string(&w, "log", log);
		jw_end_object(&w);
	}
	jw_end_array(&w);
	send_reply(q, &w, -1);
	return NULL;
}

static const char *handle_exec(struct request *q)
{
	struct container c;
	static struct exec_request x;
	char cgroup_dir[PATH_MAX];
	int pty = -1, pid = 0;
	const char *error = find_named(q, "name", &c);
	error = error ? error : read_exec(q, &c, &x);
	int is_new = !error && find_running_init(q, c.name) < 0;
	if (is_new)
		error = start_container(q, &c, NULL);
	if (error)
		return error;
	start_user_session(q, &c, is_new);
	build_exec_cgroup_path(q, &c, cgroup_dir, sizeof cgroup_dir);
	char launch[LAUNCH_ID_MAX] = "";
	int is_tracked = json_bool(q->j, "track", 0) && !x.use_pty && !q->s->env->is_rootless;
	int track_fd = is_tracked ? create_launch_record(q, launch, sizeof launch) : -1;
	struct exec_spec spec = { find_running_init(q, c.name), cgroup_dir, x.argv, x.env.vars, x.cwd, x.uid, x.uid,
				  x.use_pty, x.rows, x.cols, c.id_base, q->s->env->is_rootless, track_fd >= 0, track_fd };
	if (spec.init_pid < 0)
		error = "start_failed";
	else if (q->s->ops->exec_in(q->s->env, &spec, &pty, &pid, q->message, sizeof q->message))
		error = "exec_failed";
	if (track_fd >= 0)
		close(track_fd);
	if (error)
		return error;
	send_exec_reply(q, pid, pty, track_fd >= 0 ? launch : NULL);
	if (track_fd >= 0)
		send_exit_event(q, launch, pid);
	return NULL;
}

/* The X11 bridge serves every X11 window of a container: ending it would end all of them. */
static int is_x11_bridge(const struct request *q, long long pid)
{
	char path[PATH_MAX], comm[64];
	snprintf(path, sizeof path, "%s/%lld/comm", q->s->env->proc, pid);
	return !read_text_file(path, comm, sizeof comm) && (!strncmp(comm, "xwayland-satell", 15) || !strncmp(comm, "Xwayland", 8));
}

/* A process of one of the caller's containers (host pid), told by its cgroup. The caller's user is the peer's uid
 * from SO_PEERCRED (q->user), never a field of the request. */
static int is_process_of_user(const struct request *q, long long pid)
{
	char path[PATH_MAX], text[4096], prefix[48];
	snprintf(path, sizeof path, "%s/%lld/cgroup", q->s->env->proc, pid);
	snprintf(prefix, sizeof prefix, "pc-containers/u%u-", q->user);
	return !read_text_file(path, text, sizeof text) && strstr(text, prefix);
}

/* SIGTERM, and SIGKILL when the process is still there after the grace, through the handle: the pid is not looked
 * up again, so a pid reused meanwhile is never signaled. */
static void end_process(const struct request *q, int handle)
{
	const struct sys_ops *ops = q->s->ops;
	ops->signal_process(handle, SIGTERM);
	if (!ops->wait_process(handle, TERM_WAIT_STEPS * STEP_MS))
		ops->signal_process(handle, SIGKILL);
}

/* Ends the app of a Linux window that does not answer a close. The Wayland socket's pid is the host's, so the
 * Wayland compositor asks here, where container uids and a hidden /proc do not matter. The handle is opened
 * first and the process still has to be alive after the checks of its cgroup and name, so the checks were of the
 * process the handle refers to. The X11 bridge is never ended: the reply says "x11" and the caller finds the X11
 * app itself. */
static const char *handle_kill(struct request *q)
{
	long long pid = 0;
	if (json_int(q->j, "pid", &pid) || pid <= 1 || pid > INT_MAX)
		return fail(q, "bad_request", "the request needs a pid");
	int handle = q->s->ops->open_process((int)pid);
	if (handle < 0)
		return fail(q, "not_found", "no such process");
	int is_ours = is_process_of_user(q, pid);
	int is_bridge = is_ours && is_x11_bridge(q, pid);
	int is_alive = !q->s->ops->signal_process(handle, 0);
	if (!is_ours || !is_alive) {
		close(handle);
		return fail(q, "not_found", "not a process of your containers");
	}
	struct jw w;
	begin_reply(q, &w);
	if (is_bridge)
		jw_key_bool(&w, "x11", 1);
	else
		end_process(q, handle);
	close(handle);
	send_reply(q, &w, -1);
	return NULL;
}

/* A shell on Android itself, as adb shell gives it (root with Rooted debugging on): the Terminal offers it to the PC's
 * administrators. */
static const char *handle_android_shell(struct request *q)
{
	int rows = 0, cols = 0, pty = -1, pid = 0;
	if (read_terminal_size(q, &rows, &cols))
		return fail(q, "bad_request", "rows and cols go from 1 to 1000");
	if (q->s->ops->android_shell(q->s->env, q->user, rows, cols, &pty, &pid, q->message, sizeof q->message))
		return "exec_failed";
	send_exec_reply(q, pid, pty, NULL);
	return NULL;
}

static const char *handle_resize(struct request *q)
{
	int rows = 0, cols = 0;
	if (q->fd < 0)
		return "no_fd";
	if (!json_find(q->j, "rows") || !json_find(q->j, "cols") || read_terminal_size(q, &rows, &cols))
		return fail(q, "bad_request", "rows and cols go from 1 to 1000");
	if (q->s->ops->set_window_size(q->fd, rows, cols))
		return "io";
	send_ok(q);
	return NULL;
}

/* ---- apps, icon, stats ------------------------------------------------------------------ */

/* A ';' list of a desktop entry as a JSON array ("\;" is a ';' inside an item). */
static void write_list(struct jw *w, const char *key, const char *list)
{
	static char copy[8192];
	snprintf(copy, sizeof copy, "%s", list);
	jw_key(w, key);
	jw_begin_array(w);
	for (char *save = NULL, *c = strtok_r(copy, ";", &save); c; c = strtok_r(NULL, ";", &save))
		jw_string(w, c);
	jw_end_array(w);
}

static void write_words(struct jw *w, const char *key, const struct app_argv *a)
{
	jw_key(w, key);
	jw_begin_array(w);
	for (int i = 0; i < a->argc; i++)
		jw_string(w, a->argv[i]);
	jw_end_array(w);
}

/* argv without field codes and exec_args with them (empty when Exec is malformed). */
static void write_exec(struct jw *w, const char *exec)
{
	static struct app_argv a;
	jw_key_string(w, "exec", exec);
	if (split_exec(exec, &a))
		a.argc = 0;
	write_words(w, "argv", &a);
	if (split_exec_template(exec, &a))
		a.argc = 0;
	write_words(w, "exec_args", &a);
}

static void write_actions(struct jw *w, const struct desktop_app *a)
{
	jw_key(w, "actions");
	jw_begin_array(w);
	for (int i = 0; i < a->action_count; i++) {
		jw_begin_object(w);
		jw_key_string(w, "id", a->actions[i].id);
		jw_key_string(w, "name", a->actions[i].name);
		write_exec(w, a->actions[i].exec);
		jw_key_string(w, "icon", a->actions[i].icon);
		jw_end_object(w);
	}
	jw_end_array(w);
}

static const char *empty_as_null(const char *s)
{
	return *s ? s : NULL;
}

/* What version 2 adds (PROTOCOL.md, "apps"). */
static void write_app_details(struct jw *w, const struct desktop_app *a)
{
	static struct app_argv args;
	if (split_exec_template(a->exec, &args))
		args.argc = 0;
	write_words(w, "exec_args", &args);
	write_list(w, "keywords", a->keywords);
	write_list(w, "mime_types", a->mime_types);
	jw_key_string_or_null(w, "startup_wm_class", empty_as_null(a->startup_wm_class));
	jw_key_string_or_null(w, "path", empty_as_null(a->path));
	jw_key_bool(w, "no_display", a->no_display);
	jw_key_bool(w, "multi_window", a->multi_window);
	jw_key_string(w, "file", a->file);
	jw_key_string(w, "source", a->source ? a->source : "system");
	jw_key_string_or_null(w, "flatpak", empty_as_null(a->flatpak));
	write_actions(w, a);
}

static void write_app(struct jw *w, const struct desktop_app *a, long long version)
{
	jw_begin_object(w);
	jw_key_string(w, "id", a->id);
	jw_key_string(w, "name", a->name);
	jw_key_string(w, "exec", a->exec);
	write_words(w, "argv", &a->argv);
	jw_key_string(w, "icon", a->icon);
	jw_key_string_or_null(w, "icon_path", *a->icon_path ? a->icon_path : NULL);
	jw_key_string_or_null(w, "icon_format", a->icon_format);
	jw_key_bool(w, "terminal", a->terminal);
	write_list(w, "categories", a->categories);
	if (version >= 2)
		write_app_details(w, a);
	jw_end_object(w);
}

static const char *handle_apps(struct request *q)
{
	struct container c;
	struct opened_places o = { { -1, -1, "" }, "" };
	struct desktop_app *apps = NULL;
	long long version = 1;
	const char *error = find_named(q, "name", &c);
	if (error || open_places(q, &c, &o)) {
		close_places(&o);
		return error ? error : "io";
	}
	json_int(q->j, "version", &version);
	int n = list_apps_in(&o.places, json_string(q->j, "locale"), json_bool(q->j, "all", 0), &apps);
	close_places(&o);
	struct jw w;
	begin_reply(q, &w);
	jw_key(&w, "apps");
	jw_begin_array(&w);
	for (int i = 0; i < n; i++)
		write_app(&w, &apps[i], version);
	jw_end_array(&w);
	free(apps);
	send_reply(q, &w, -1);
	return NULL;
}

/* The icon path of the app with that desktop id; "" when it has none. */
static void find_icon_path(const struct app_places *p, const char *app, char *out, size_t cap)
{
	struct desktop_app *apps = NULL;
	int n = list_apps_in(p, NULL, 1, &apps);
	*out = 0;
	for (int i = 0; i < n; i++)
		if (!strcmp(apps[i].id, app))
			snprintf(out, cap, "%s", apps[i].icon_path);
	free(apps);
}

static const char *handle_icon(struct request *q)
{
	struct container c;
	struct opened_places o = { { -1, -1, "" }, "" };
	char path[512];
	const char *app = json_string(q->j, "app"), *given = json_string(q->j, "path"), *format = NULL;
	const char *error = find_named(q, "name", &c);
	int size = 0;
	if (!error && !app && !given)
		error = fail(q, "bad_request", "the request needs app or path");
	if (error || open_places(q, &c, &o)) {
		close_places(&o);
		return error ? error : "io";
	}
	if (app)
		find_icon_path(&o.places, app, path, sizeof path);
	else
		snprintf(path, sizeof path, "%s", given);
	int fd = *path ? open_icon_in(&o.places, path, &format, &size) : -1;
	close_places(&o);
	if (fd < 0)
		return "no_icon";
	struct jw w;
	begin_reply(q, &w);
	jw_key_bool(&w, "fd", 1);
	jw_key_string(&w, "format", format);
	jw_key_int(&w, "size", size);
	send_reply(q, &w, fd);
	return NULL;
}

static void write_stat(struct jw *w, const char *key, int has, unsigned long long value)
{
	if (has)
		jw_key_int(w, key, (long long)value);
	else
		jw_key_null(w, key);
}

static const char *handle_stats(struct request *q)
{
	struct container c;
	struct cgroup_stats s = { 0 };
	char dir[PATH_MAX], rootfs[PATH_MAX];
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	int running = find_running_init(q, c.name) > 0;
	build_cgroup_path(q, c.name, dir, sizeof dir);
	if (running)
		read_cgroup_stats(dir, &s);
	build_container_path(&q->st, q->user, c.name, "rootfs", rootfs, sizeof rootfs);
	struct jw w;
	begin_reply(q, &w);
	jw_key_string(&w, "state", running ? "running" : "stopped");
	write_stat(&w, "memory_bytes", s.has_memory, s.memory_bytes);
	write_stat(&w, "cpu_usec", s.has_cpu, s.cpu_usec);
	write_stat(&w, "pids", s.has_pids, s.pids);
	jw_key_int(&w, "disk_bytes", (long long)find_disk_usage(rootfs));
	send_reply(q, &w, -1);
	return NULL;
}

/* ---- USB devices and disks -------------------------------------------------------------- */

/* The container of this user that holds the node, or NULL. */
static const char *find_holder_name(const struct request *q, const struct node_holder *holders, int count, const char *path)
{
	for (int i = 0; i < count; i++)
		if (holders[i].user == q->user && !strcmp(holders[i].path, path))
			return holders[i].container;
	return NULL;
}

/* The container of this user holds the node (other containers may hold it too). */
static int is_held_by(const struct request *q, const struct node_holder *holders, int count, const char *name, const char *path)
{
	for (int i = 0; i < count; i++)
		if (holders[i].user == q->user && !strcmp(holders[i].container, name) && !strcmp(holders[i].path, path))
			return 1;
	return 0;
}

static int is_node_held(const struct node_holder *holders, int count, const char *path)
{
	for (int i = 0; i < count; i++)
		if (!strcmp(holders[i].path, path))
			return 1;
	return 0;
}

/* The container's init for a request that changes its nodes; the device must be shareable on this system. */
static const char *find_share_target(struct request *q, struct container *c, int *init)
{
	const char *error = find_named(q, "name", c);
	if (error)
		return error;
	if (!q->s->env->sys || q->s->env->is_rootless)
		return "unsupported";
	*init = find_running_init(q, c->name);
	return *init > 0 ? NULL : "not_running";
}

static int sync_one_node(const struct request *q, int init, unsigned id_base, const struct node_spec *attach, int attach_count,
			 const char *const *detach, int detach_count)
{
	struct media_spec spec = { init, id_base };
	int lock = lock_nodes(q->s->env);
	int failed = lock < 0 || q->s->ops->sync_nodes(q->s->env, &spec, attach, attach_count, detach, detach_count);
	if (lock >= 0)
		close(lock);
	notify_nodes_changed(q->s->env);
	return failed;
}

/* Android has a file system of one of the device's disks mounted. */
static int is_device_in_use(const struct sys_env *env, const struct usb_device *d, const char *mountinfo)
{
	static struct usb_disk disks[DISKS_MAX];
	int n = list_usb_disks(env, disks, DISKS_MAX);
	for (int i = 0; i < n; i++)
		if (is_disk_of_device(&disks[i], d) && is_disk_mounted(mountinfo, &disks[i]))
			return 1;
	return 0;
}

static int is_device_disk_held(const struct sys_env *env, const struct usb_device *d, const struct node_holder *holders, int count)
{
	static struct usb_disk disks[DISKS_MAX];
	char path[NODE_PATH_MAX];
	int n = list_usb_disks(env, disks, DISKS_MAX);
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof path, "/dev/%.15s", disks[i].name);
		if (is_disk_of_device(&disks[i], d) && is_node_held(holders, count, path))
			return 1;
	}
	return 0;
}

static const char *handle_usb_list(struct request *q)
{
	static struct usb_device devices[USB_DEVICES_MAX];
	static struct node_holder holders[HOLDERS_MAX];
	static char mountinfo[MOUNTINFO_MAX];
	char path[NODE_PATH_MAX];
	int n = list_usb_devices(q->s->env, devices, USB_DEVICES_MAX), held = find_node_holders(q->s, holders, HOLDERS_MAX);
	if (read_host_mountinfo(q->s->env, mountinfo, sizeof mountinfo))
		mountinfo[0] = 0;
	struct jw w;
	begin_reply(q, &w);
	jw_key(&w, "devices");
	jw_begin_array(&w);
	for (int i = 0; i < n; i++) {
		build_usb_node_path(devices[i].bus, devices[i].dev, path, sizeof path);
		jw_begin_object(&w);
		jw_key_int(&w, "bus", devices[i].bus);
		jw_key_int(&w, "dev", devices[i].dev);
		jw_key_string(&w, "vendor", devices[i].vendor);
		jw_key_string(&w, "product", devices[i].product);
		jw_key_string(&w, "name", devices[i].name);
		jw_key_bool(&w, "storage", devices[i].is_storage);
		jw_key_bool(&w, "android_mounted", is_device_in_use(q->s->env, &devices[i], mountinfo));
		/* Any device but storage is every container's with the USB class on (README, "Devices"): no single holder. */
		jw_key_string_or_null(&w, "container", devices[i].is_storage ? find_holder_name(q, holders, held, path) : NULL);
		jw_key_bool(&w, "automatic", !devices[i].is_storage);
		jw_end_object(&w);
	}
	jw_end_array(&w);
	send_reply(q, &w, -1);
	return NULL;
}

static int read_usb_address(const struct request *q, long long *bus, long long *dev)
{
	return json_int(q->j, "bus", bus) || json_int(q->j, "dev", dev) || *bus < 1 || *bus > 999 || *dev < 1 || *dev > 999;
}

/* At most this many serial ports and HID raw nodes go with one device: one sync_nodes batch holds 32. */
#define USB_CHILDREN_MAX 16

/* The serial ports and HID raw nodes of a device (devices.h) as nodes to attach after its own; their number. */
static int plan_usb_children(const struct sys_env *env, const struct usb_device *d, struct node_set *children, char sources[][PATH_MAX],
			     struct node_spec *out)
{
	int n = list_usb_child_nodes(env, d, children);
	n = n > USB_CHILDREN_MAX ? USB_CHILDREN_MAX : n;
	for (int i = 0; i < n; i++) {
		snprintf(sources[i], PATH_MAX, "%s%s", env->dev, children->paths[i] + 4);
		out[i] = (struct node_spec){ sources[i], children->paths[i] };
	}
	return n;
}

static const char *handle_usb_share(struct request *q)
{
	static struct node_holder holders[HOLDERS_MAX];
	static char mountinfo[MOUNTINFO_MAX];
	struct container c;
	struct usb_device d;
	char path[NODE_PATH_MAX], source[PATH_MAX];
	long long bus = 0, dev = 0;
	int init = 0;
	const char *error = find_share_target(q, &c, &init);
	if (error)
		return error;
	if (read_usb_address(q, &bus, &dev))
		return fail(q, "bad_request", "bus and dev are numbers from 1 to 999");
	/* The container's USB class is off (README, "Devices"): the watcher would take the node away again. */
	if (!c.devices.is_on[DEVICE_USB])
		return "disabled";
	if (find_usb_device(q->s->env, (int)bus, (int)dev, &d))
		return "no_device";
	build_usb_node_path(d.bus, d.dev, path, sizeof path);
	snprintf(source, sizeof source, "%s%s", q->s->env->dev, path + 4);
	int held = find_node_holders(q->s, holders, HOLDERS_MAX);
	if (is_held_by(q, holders, held, c.name, path)) {
		send_ok(q);
		return NULL;
	}
	/* Android's file systems and the containers' disks are not to be shared from under their owners. Any other
	 * device is every container's already (the USB class), so only a storage device is one container's at a time. */
	if (read_host_mountinfo(q->s->env, mountinfo, sizeof mountinfo))
		mountinfo[0] = 0;
	if ((d.is_storage && is_node_held(holders, held, path)) || is_device_in_use(q->s->env, &d, mountinfo) ||
	    is_device_disk_held(q->s->env, &d, holders, held))
		return "busy";
	static struct node_set children;
	static char sources[USB_CHILDREN_MAX][PATH_MAX];
	struct node_spec nodes[1 + USB_CHILDREN_MAX] = { { source, path } };
	int count = 1 + plan_usb_children(q->s->env, &d, &children, sources, nodes + 1);
	if (sync_one_node(q, init, c.id_base, nodes, count, NULL, 0))
		return "share_failed";
	send_ok(q);
	return NULL;
}

static const char *handle_usb_unshare(struct request *q)
{
	static struct node_holder holders[HOLDERS_MAX];
	struct container c;
	char path[NODE_PATH_MAX];
	long long bus = 0, dev = 0;
	int init = 0;
	const char *error = find_share_target(q, &c, &init);
	if (error && strcmp(error, "not_running"))
		return error;
	if (read_usb_address(q, &bus, &dev))
		return fail(q, "bad_request", "bus and dev are numbers from 1 to 999");
	build_usb_node_path((int)bus, (int)dev, path, sizeof path);
	int held = find_node_holders(q->s, holders, HOLDERS_MAX);
	if (!error && is_held_by(q, holders, held, c.name, path)) {
		static struct node_set children;
		struct usb_device d;
		const char *detach[1 + NODES_MAX] = { path };
		int count = 1;
		children.count = 0;
		/* Its serial ports and HID raw nodes too; once it is unplugged, the watcher detaches them (nodes.h). */
		if (!find_usb_device(q->s->env, (int)bus, (int)dev, &d))
			list_usb_child_nodes(q->s->env, &d, &children);
		for (int i = 0; i < children.count; i++)
			if (is_held_by(q, holders, held, c.name, children.paths[i]))
				detach[count++] = children.paths[i];
		if (sync_one_node(q, init, c.id_base, NULL, 0, detach, count))
			return "share_failed";
	}
	send_ok(q);
	return NULL;
}

static void write_disk(struct jw *w, const struct usb_disk *d, int is_mounted, const char *holder)
{
	jw_begin_object(w);
	jw_key_string(w, "name", d->name);
	jw_key_int(w, "bytes", (long long)d->bytes);
	jw_key_string(w, "model", d->model);
	jw_key(w, "partitions");
	jw_begin_array(w);
	for (int i = 0; i < d->part_count; i++)
		jw_string(w, d->parts[i].name);
	jw_end_array(w);
	jw_key_bool(w, "android_mounted", is_mounted);
	jw_key_string_or_null(w, "container", holder);
	jw_end_object(w);
}

static const char *handle_disk_list(struct request *q)
{
	static struct usb_disk disks[DISKS_MAX];
	static struct node_holder holders[HOLDERS_MAX];
	static char mountinfo[MOUNTINFO_MAX];
	char path[NODE_PATH_MAX];
	int n = list_usb_disks(q->s->env, disks, DISKS_MAX), held = find_node_holders(q->s, holders, HOLDERS_MAX);
	if (read_host_mountinfo(q->s->env, mountinfo, sizeof mountinfo))
		mountinfo[0] = 0;
	struct jw w;
	begin_reply(q, &w);
	jw_key(&w, "disks");
	jw_begin_array(&w);
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof path, "/dev/%.15s", disks[i].name);
		write_disk(&w, &disks[i], is_disk_mounted(mountinfo, &disks[i]), find_holder_name(q, holders, held, path));
	}
	jw_end_array(&w);
	send_reply(q, &w, -1);
	return NULL;
}

struct disk_nodes {
	struct node_spec specs[DISK_PARTS_MAX + 1];
	char sources[DISK_PARTS_MAX + 1][PATH_MAX];
	char targets[DISK_PARTS_MAX + 1][NODE_PATH_MAX];
	int count;
};

/* The disk and its partitions as nodes to attach: /dev/block/sda on the host, /dev/sda in the container. */
static void build_disk_nodes(const struct sys_env *env, const struct usb_disk *d, struct disk_nodes *out)
{
	out->count = 0;
	for (int i = 0; i <= d->part_count; i++) {
		const char *name = i ? d->parts[i - 1].name : d->name;
		snprintf(out->sources[out->count], PATH_MAX, "%s/block/%s", env->dev, name);
		snprintf(out->targets[out->count], NODE_PATH_MAX, "/dev/%s", name);
		if (access(out->sources[out->count], F_OK))
			continue;
		out->specs[out->count] = (struct node_spec){ out->sources[out->count], out->targets[out->count] };
		out->count++;
	}
}

static int is_disk_held(const struct node_holder *holders, int count, const char *disk)
{
	for (int i = 0; i < count; i++)
		if (is_node_of_disk(holders[i].path, disk))
			return 1;
	return 0;
}

static int is_disk_held_by(const struct request *q, const struct node_holder *holders, int count, const char *disk, const char *name)
{
	for (int i = 0; i < count; i++)
		if (holders[i].user == q->user && !strcmp(holders[i].container, name) && is_node_of_disk(holders[i].path, disk))
			return 1;
	return 0;
}

static const char *handle_disk_share(struct request *q)
{
	static struct node_holder holders[HOLDERS_MAX];
	static char mountinfo[MOUNTINFO_MAX];
	static struct disk_nodes nodes;
	struct container c;
	struct usb_disk d;
	int init = 0;
	const char *disk = json_string(q->j, "disk");
	const char *error = find_share_target(q, &c, &init);
	if (error)
		return error;
	if (!disk || !is_disk_name(disk))
		return fail(q, "bad_request", "disk is a name such as sda");
	if (find_usb_disk(q->s->env, disk, &d))
		return "no_device";
	int held = find_node_holders(q->s, holders, HOLDERS_MAX);
	if (is_disk_held_by(q, holders, held, disk, c.name)) {
		send_ok(q);
		return NULL;
	}
	/* Two systems never have the same file system mounted: Android lets go of the disk first. */
	if (read_host_mountinfo(q->s->env, mountinfo, sizeof mountinfo))
		mountinfo[0] = 0;
	if (is_disk_held(holders, held, disk) || is_disk_mounted(mountinfo, &d))
		return "busy";
	build_disk_nodes(q->s->env, &d, &nodes);
	if (!nodes.count || sync_one_node(q, init, c.id_base, nodes.specs, nodes.count, NULL, 0))
		return "share_failed";
	send_ok(q);
	return NULL;
}

static const char *handle_disk_unshare(struct request *q)
{
	static struct node_holder holders[HOLDERS_MAX];
	static char mountinfo[MOUNTINFO_MAX];
	static char paths[NODES_MAX][NODE_PATH_MAX];
	const char *detach[NODES_MAX];
	struct container c;
	int init = 0, count = 0;
	const char *disk = json_string(q->j, "disk");
	const char *error = find_share_target(q, &c, &init);
	if (error && strcmp(error, "not_running"))
		return error;
	if (!disk || !is_disk_name(disk))
		return fail(q, "bad_request", "disk is a name such as sda");
	int held = find_node_holders(q->s, holders, HOLDERS_MAX);
	for (int i = 0; !error && i < held; i++)
		if (holders[i].user == q->user && !strcmp(holders[i].container, c.name) && is_node_of_disk(holders[i].path, disk)) {
			snprintf(paths[count], NODE_PATH_MAX, "%s", holders[i].path);
			detach[count] = paths[count];
			count++;
		}
	/* A file system the container mounted on it (a FUSE driver) must be unmounted there first. */
	if (count && !read_guest_mountinfo(q->s->env, init, mountinfo, sizeof mountinfo) && has_disk_mounts(mountinfo, disk))
		return "busy";
	if (count && sync_one_node(q, init, c.id_base, NULL, 0, detach, count))
		return "share_failed";
	send_ok(q);
	return NULL;
}

/* ---- Android's settings ------------------------------------------------------------------ */

/* Kept for the containers that start later, and applied to the running ones at once. */
static const char *handle_settings(struct request *q)
{
	struct pc_settings s;
	struct container list[CONTAINERS_MAX];
	char path[PATH_MAX];
	int applied = 0;
	build_settings_path(q, path, sizeof path);
	read_settings(path, &s);
	if (merge_settings(&s, q->j))
		return fail(q, "bad_request", "a setting is not valid");
	snprintf(path, sizeof path, "%s/%u", q->s->env->data_root, q->user);
	if (make_dirs(path, 0711))
		return "io";
	build_settings_path(q, path, sizeof path);
	if (save_settings(path, &s))
		return "io";
	int n = list_containers(&q->st, q->user, list, CONTAINERS_MAX);
	for (int i = 0; i < n; i++) {
		if (find_running_init(q, list[i].name) < 0)
			continue;
		start_user_session(q, &list[i], 1);
		applied++;
	}
	struct jw w;
	begin_reply(q, &w);
	jw_key_int(&w, "applied", applied);
	send_reply(q, &w, -1);
	return NULL;
}

/* ---- backup and restore ------------------------------------------------------------------ */

/* A long request ends when the client sends anything (a cancel line) or hangs up. */
static int is_request_cancelled(void *ctx)
{
	const struct request *q = ctx;
	char buf[256];
	struct pollfd p = { q->s->cancel_fd, POLLIN, 0 };
	if (!q->s->has_cancel_fd || poll(&p, 1, 0) <= 0)
		return 0;
	if (p.revents & (POLLHUP | POLLERR))
		return 1;
	return recv(p.fd, buf, sizeof buf, MSG_DONTWAIT) != -1 || (errno != EAGAIN && errno != EWOULDBLOCK);
}

struct backup_job {
	struct request *q;
	struct zstd_writer *zstd;
};

static int write_backup_chunk(void *ctx, const void *buf, size_t n) { return write_zstd(((struct backup_job *)ctx)->zstd, buf, n); }

static void send_backup_progress(void *ctx, const struct tar_progress *p) { send_progress(((struct backup_job *)ctx)->q, p); }

static int is_backup_cancelled(void *ctx) { return is_request_cancelled(((struct backup_job *)ctx)->q); }

/* What import needs to rebuild the container: the first file of the archive (BACKUP_META_NAME). */
static void build_backup_meta(const struct container *c, char *out, size_t cap)
{
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "format", 1);
	jw_key_string(&w, "name", c->name);
	jw_key_string(&w, "distro", c->distro);
	jw_key_string(&w, "release", c->release);
	jw_key_string(&w, "user", c->user);
	jw_key_int(&w, "created", c->created);
	jw_end_object(&w);
	snprintf(out, cap, "%s", jw_line(&w));
	jw_free(&w);
}

static const char *write_backup(struct request *q, const struct container *c, int root, unsigned long long *bytes, unsigned long long *files)
{
	char meta[1024];
	struct tar_progress progress;
	struct backup_job job = { q, open_zstd_writer(q->fd, BACKUP_ZSTD_LEVEL) };
	if (!job.zstd)
		return "io";
	build_backup_meta(c, meta, sizeof meta);
	struct tar_export x = { .root_fd = root, .id_base = c->id_base, .meta = meta, .write = write_backup_chunk,
				.on_progress = send_backup_progress, .is_cancelled = is_backup_cancelled, .ctx = &job };
	const char *error = write_tar(&x, &progress);
	*files = progress.files;
	return close_zstd_writer(job.zstd, bytes) && !error ? "io" : error;
}

/* The archive of a stopped container goes to the fd the app opened (a document the person chose). */
static const char *handle_export(struct request *q)
{
	struct container c;
	unsigned long long bytes = 0, files = 0;
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	if (q->fd < 0)
		return "no_fd";
	if (find_running_init(q, c.name) > 0)
		return "running";
	int root = open_rootfs(q, &c);
	if (root < 0)
		return "io";
	error = write_backup(q, &c, root, &bytes, &files);
	close(root);
	if (error)
		return error;
	struct jw w;
	begin_reply(q, &w);
	jw_key_int(&w, "bytes", (long long)bytes);
	jw_key_int(&w, "files", (long long)files);
	send_reply(q, &w, -1);
	return NULL;
}

/* The archive's own file ".pc-backup.json" says what the container was; it is read and taken out of the rootfs. */
static const char *read_backup_meta(int root, struct container *c)
{
	char text[2048];
	int fd = open_in_root(root, BACKUP_META_NAME, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
	ssize_t n = fd >= 0 ? read(fd, text, sizeof text - 1) : -1;
	if (fd >= 0)
		close(fd);
	unlinkat(root, BACKUP_META_NAME, 0);
	if (n <= 0)
		return "bad_archive";
	text[n] = 0;
	struct json *j = json_parse(text);
	const char *name = json_string(j, "name"), *distro = json_string(j, "distro"), *release = json_string(j, "release");
	const char *user = json_string(j, "user");
	long long created = 0;
	int is_valid = j && is_valid_name(name) && is_label(distro) && is_label(release) && is_valid_user_name(user ? user : "");
	if (is_valid) {
		json_int(j, "created", &created);
		snprintf(c->name, sizeof c->name, "%s", name);
		snprintf(c->distro, sizeof c->distro, "%s", distro);
		snprintf(c->release, sizeof c->release, "%s", release);
		snprintf(c->user, sizeof c->user, "%s", user);
		c->created = created;
	}
	json_free(j);
	return is_valid ? NULL : "bad_archive";
}

/* The decompressed stream, extracted into a container of a temporary name. */
static const char *extract_backup(struct request *q, struct container *tmp)
{
	char rootfs[PATH_MAX];
	int decoder = 0;
	int tar = open_zstd_reader(q->fd, &decoder);
	if (tar < 0)
		return "io";
	build_container_path(&q->st, q->user, tmp->name, "rootfs", rootfs, sizeof rootfs);
	int root = open(rootfs, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	const char *error = root < 0 ? "io" : NULL;
	if (!error) {
		struct tar_target t = { .root_fd = root, .id_base = tmp->id_base, .chown_at = chown_entry, .ctx = q,
					.on_progress = send_progress, .is_cancelled = is_request_cancelled };
		error = extract_tar(tar, &t, NULL);
		error = error ? error : q->s->ops->chown_at(NULL, root, "", tmp->id_base, tmp->id_base) ? "io" : NULL;
		error = error ? error : read_backup_meta(root, tmp);
		close(root);
	}
	close(tar);
	/* A stream that stopped at a block boundary reads as a short archive: the decoder says if it was whole. */
	int is_decoded = !wait_zstd_reader(decoder);
	return error ? error : is_decoded ? NULL : "bad_archive";
}

static const char *place_backup(struct request *q, struct container *c, const char *tmp, const char *name)
{
	struct container existing;
	if (name)
		snprintf(c->name, sizeof c->name, "%s", name);
	if (!find_container(&q->st, q->user, c->name, &existing))
		return "exists";
	char saved[sizeof c->name];
	snprintf(saved, sizeof saved, "%s", c->name);
	snprintf(c->name, sizeof c->name, "%s", tmp);
	if (save_container(&q->st, q->user, c))
		return "io";
	snprintf(c->name, sizeof c->name, "%s", saved);
	return rename_container(&q->st, q->user, tmp, c->name) ? (errno == EEXIST ? "exists" : "io") : NULL;
}

/* A container made again from an archive of `export`; `name` (optional) replaces the archive's. */
static const char *handle_import(struct request *q)
{
	struct container c = { .created = (long long)time(NULL), .id_base = find_host_id_base(q->user) }, existing;
	char tmp[32];
	init_device_classes(&c.devices); /* an archive keeps no device classes: the restored container gets the defaults */
	const char *name = json_string(q->j, "name");
	if (q->fd < 0)
		return "no_fd";
	if (json_find(q->j, "name") && !is_valid_name(name))
		return "bad_name";
	if (name && !find_container(&q->st, q->user, name, &existing))
		return "exists";
	snprintf(tmp, sizeof tmp, "import-%d", (int)getpid());
	snprintf(c.name, sizeof c.name, "%s", tmp);
	if (add_container_dirs(&q->st, q->user, tmp))
		return errno == EEXIST ? "exists" : "io";
	const char *error = extract_backup(q, &c);
	error = error ? error : place_backup(q, &c, tmp, name);
	if (error) {
		remove_container(&q->st, q->user, tmp);
		return error;
	}
	send_container(q, &c);
	return NULL;
}

/* ---- features: controllers, KVM, other host devices and the VPN --------------------------- */

static void write_features(struct jw *w, const struct sys_env *env, const struct pc_features *f)
{
	struct node_set pads;
	jw_key_bool(w, "gamepads", f->gamepads);
	jw_key_bool(w, "kvm", f->kvm);
	jw_key_bool(w, "screen_reader", f->screen_reader);
	jw_key_bool(w, "kfd", f->kfd);
	jw_key_bool(w, "uinput", f->uinput);
	jw_key_bool(w, "tun", f->tun);
	jw_key_string(w, "vpn", f->vpn_follow ? "follow" : "bypass");
	jw_key_string_or_null(w, "antigravity", *f->antigravity ? f->antigravity : NULL);
	jw_key_bool(w, "kvm_available", has_host_kvm(env));
	jw_key_bool(w, "kfd_available", has_host_kfd(env));
	jw_key_int(w, "gamepad_nodes", list_gamepad_nodes(env, &pads));
}

/* The running containers show the controllers and the nodes the switches now allow. */
static void sync_running_devices(const struct request *q, const struct pc_features *f)
{
	struct container list[CONTAINERS_MAX];
	int n = list_containers(&q->st, q->user, list, CONTAINERS_MAX);
	for (int i = 0; i < n; i++) {
		int init = find_running_init(q, list[i].name);
		if (init > 0)
			sync_host_devices(q->s->env, q->s->ops, init, list[i].id_base, f, &list[i].devices);
	}
}

static int has_feature_members(const struct json *j)
{
	static const char *const KEYS[] = { "gamepads", "kvm", "vpn", "screen_reader", "kfd", "uinput", "tun", "antigravity" };
	for (size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++)
		if (json_find(j, KEYS[i]))
			return 1;
	return 0;
}

/* Ends the Antigravity SSH server of a running container: switched off, moved to another container or port. */
static void stop_antigravity_in(struct request *q, const struct container *c)
{
	struct session_target t;
	if (build_session_target(q, c, &t))
		stop_antigravity_ssh(&t);
	if (t.root_fd >= 0)
		close(t.root_fd);
}

static const char *handle_features(struct request *q)
{
	struct pc_features f;
	char path[PATH_MAX], prev_antigravity[sizeof f.antigravity];
	build_features_path(q->s->env, q->user, path, sizeof path);
	read_features(path, &f);
	snprintf(prev_antigravity, sizeof prev_antigravity, "%s", f.antigravity);
	if (has_feature_members(q->j)) {
		if (merge_features(&f, q->j))
			return fail(q, "bad_request", "gamepads, kvm, screen_reader, kfd, uinput and tun are true or false, vpn is follow or bypass, "
						      "antigravity is a container name or null");
		snprintf(path, sizeof path, "%s/%u", q->s->env->data_root, q->user);
		if (make_dirs(path, 0711))
			return "io";
		build_features_path(q->s->env, q->user, path, sizeof path);
		if (save_features(path, &f))
			return "io";
		sync_running_devices(q, &f);
		if (json_find(q->j, "vpn"))
			apply_network_policy(q->s->env, q->s->ops, q->user, &f, -1);
		if (json_find(q->j, "antigravity") && strcmp(prev_antigravity, f.antigravity)) {
			struct container c;
			if (*prev_antigravity && !find_container(&q->st, q->user, prev_antigravity, &c) &&
			    find_running_init(q, c.name) > 0 && !q->s->env->is_rootless)
				stop_antigravity_in(q, &c);
			if (*f.antigravity && !find_container(&q->st, q->user, f.antigravity, &c) && find_running_init(q, c.name) > 0)
				start_user_session(q, &c, 0);
		}
	}
	struct jw w;
	begin_reply(q, &w);
	write_features(&w, q->s->env, &f);
	send_reply(q, &w, -1);
	return NULL;
}

/* ---- updates (README, "Updates") --------------------------------------------------------- */

#define UPDATES_TEXT_MAX 512

/* One of the scripts' results (basepkgs.h, UPDATES_DIR), parsed; NULL when there is none yet. */
static struct json *read_updates_file(int root, const char *leaf)
{
	char rel[128], text[UPDATES_TEXT_MAX] = "";
	snprintf(rel, sizeof rel, UPDATES_DIR "/%s", leaf);
	int fd = root >= 0 ? open_in_root(root, rel, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0) : -1;
	struct stat st;
	ssize_t n = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) ? read(fd, text, sizeof text - 1) : -1;
	if (fd >= 0)
		close(fd);
	text[n > 0 ? n : 0] = 0;
	return *text ? json_parse(text) : NULL;
}

static void write_count(struct jw *w, const char *key, const struct json *from, const char *member)
{
	long long n = -1;
	if (from && !json_int(from, member, &n))
		jw_key_int(w, key, n);
	else
		jw_key_null(w, key);
}

static int is_run_failed(const struct json *from)
{
	const struct json *m = from ? json_find(from, "failed") : NULL;
	return m && m->type == JSON_NUMBER && m->integer;
}

static void send_updates(struct request *q, const struct container *c, int is_running)
{
	char state[16] = "";
	int root = open_rootfs(q, c);
	struct json *packages = read_updates_file(root, "packages.json"), *flatpak = read_updates_file(root, "flatpak.json");
	int fd = root >= 0 ? open_in_root(root, UPDATES_DIR "/state", O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0) : -1;
	ssize_t n = fd >= 0 ? read(fd, state, sizeof state - 1) : -1;
	state[n > 0 ? n : 0] = 0;
	state[strcspn(state, "\n")] = 0;
	if (fd >= 0)
		close(fd);
	struct jw w;
	begin_reply(q, &w);
	jw_key_string(&w, "state", !is_running ? "stopped" : !strcmp(state, "checking") || !strcmp(state, "upgrading") ? state : "idle");
	write_count(&w, "packages", packages, "packages");
	write_count(&w, "system_flatpaks", packages, "system_flatpaks");
	write_count(&w, "flatpaks", flatpak, "flatpaks");
	write_count(&w, "checked", packages, "checked");
	jw_key_bool(&w, "failed", is_run_failed(packages) || is_run_failed(flatpak));
	send_reply(q, &w, -1);
	json_free(packages);
	json_free(flatpak);
	if (root >= 0)
		close(root);
}

/* What the last check found, and with check true a new check in the background (a running container only: a check
 * never starts one). */
static const char *handle_updates(struct request *q)
{
	struct container c;
	struct session_target t = { .root_fd = -1 };
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	int is_running = find_running_init(q, c.name) > 0;
	if (json_bool(q->j, "check", 0) && is_running && build_session_target(q, &c, &t))
		run_updates(&t, 0);
	if (t.root_fd >= 0)
		close(t.root_fd);
	send_updates(q, &c, is_running);
	return NULL;
}

/* Upgrades the container's packages and Flatpak apps in the background, starting it when it is stopped. */
static const char *handle_upgrade(struct request *q)
{
	struct container c;
	struct session_target t = { .root_fd = -1 };
	const char *error = find_named(q, "name", &c);
	if (!error && find_running_init(q, c.name) < 0)
		error = start_container(q, &c, NULL);
	if (error)
		return error;
	int is_built = build_session_target(q, &c, &t);
	int failed = !is_built || run_updates(&t, 1);
	if (t.root_fd >= 0)
		close(t.root_fd);
	if (failed)
		return fail(q, "unsupported", "this container's distribution has no package manager the daemon knows");
	send_state(q, "upgrading");
	return NULL;
}

/* ---- device classes (README, "Devices") ---------------------------------------------------- */

/* Turns classes of host devices on or off for one container; a running container gets or loses the nodes at once,
 * but the GPU, which is bound at the start, changes at its next start. */
static const char *handle_container_devices(struct request *q)
{
	struct container c;
	struct pc_features f;
	int is_changed = 0;
	const char *error = find_named(q, "name", &c);
	if (error)
		return error;
	for (int i = 0; i < DEVICE_CLASS_COUNT; i++) {
		const struct json *m = json_find(q->j, DEVICE_CLASS_NAMES[i]);
		if (m && m->type != JSON_BOOL)
			return fail(q, "bad_request", "every device class is true or false");
		c.devices.is_on[i] = m ? m->boolean : c.devices.is_on[i];
		is_changed |= m != NULL;
	}
	if (is_changed && save_container(&q->st, q->user, &c))
		return "io";
	int init = find_running_init(q, c.name);
	read_user_features(q->s->env, q->user, &f);
	if (is_changed && init > 0)
		sync_host_devices(q->s->env, q->s->ops, init, c.id_base, &f, &c.devices);
	send_container(q, &c);
	return NULL;
}

/* ---- app changes (PROTOCOL.md, "watch_apps") ------------------------------------------------ */

#define APPS_RESCAN_MS 1000  /* a container that started or stopped is seen within this */
#define APPS_COALESCE_MS 500 /* the file changes of one container within this make one event */

struct apps_watcher {
	struct request *q;
	struct app_watch w;
	long long due_ms[APP_WATCH_SLOTS]; /* when the slot's coalesced event goes out; 0 for none */
};

static void send_apps_changed(const struct request *q, const char *name, const char *reason)
{
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	jw_key_int(&w, "id", q->id);
	jw_key_string(&w, "event", "apps_changed");
	jw_key_string(&w, "name", name);
	jw_key_string(&w, "reason", reason);
	send_reply(q, &w, -1);
}

/* The container's folders as apps reads them (open_places), watched; the slot, -1 when that failed. */
static int watch_container_apps(struct apps_watcher *a, const struct container *c)
{
	struct opened_places o = { { -1, -1, "" }, "" };
	int slot = open_places(a->q, c, &o) ? -1 : app_watch_add(&a->w, c->name, &o.places);
	close_places(&o);
	return slot;
}

static void forget_container_apps(struct apps_watcher *a, int slot)
{
	send_apps_changed(a->q, a->w.names[slot], "stopped");
	app_watch_remove(&a->w, slot);
	a->due_ms[slot] = 0;
}

/* Running containers are watched, and a stopped or deleted one is let go; with announces, each start and stop is an
 * event. */
static void sync_watched_containers(struct apps_watcher *a, int announces)
{
	static struct container list[CONTAINERS_MAX];
	int is_kept[APP_WATCH_SLOTS] = { 0 };
	int n = list_containers(&a->q->st, a->q->user, list, CONTAINERS_MAX);
	for (int i = 0; i < n; i++) {
		if (find_running_init(a->q, list[i].name) <= 0)
			continue;
		int slot = app_watch_find(&a->w, list[i].name);
		int is_new = slot < 0;
		slot = is_new ? watch_container_apps(a, &list[i]) : slot;
		if (slot < 0)
			continue;
		is_kept[slot] = 1;
		if (is_new && announces)
			send_apps_changed(a->q, list[i].name, "started");
	}
	for (int slot = 0; slot < APP_WATCH_SLOTS; slot++)
		if (*a->w.names[slot] && !is_kept[slot])
			forget_container_apps(a, slot);
}

/* Watches again the containers whose folders came or went; one that has more applications/ folders now may have new
 * apps in them. */
static void rearm_containers(struct apps_watcher *a, const int *rearm, int *changed)
{
	struct container c;
	for (int slot = 0; slot < APP_WATCH_SLOTS; slot++) {
		if (!rearm[slot] || !*a->w.names[slot])
			continue;
		int before = a->w.targets[slot];
		if (find_container(&a->q->st, a->q->user, a->w.names[slot], &c) || watch_container_apps(a, &c) != slot) {
			forget_container_apps(a, slot);
			continue;
		}
		changed[slot] |= a->w.targets[slot] > before;
	}
}

static void read_app_changes(struct apps_watcher *a, long long now)
{
	int changed[APP_WATCH_SLOTS] = { 0 }, rearm[APP_WATCH_SLOTS] = { 0 };
	app_watch_read(&a->w, changed, rearm);
	rearm_containers(a, rearm, changed);
	for (int slot = 0; slot < APP_WATCH_SLOTS; slot++)
		if (changed[slot] && *a->w.names[slot] && !a->due_ms[slot])
			a->due_ms[slot] = now + APPS_COALESCE_MS;
}

/* Sends the events that are due; the time of the next one, 0 when none waits. */
static long long send_due_changes(struct apps_watcher *a, long long now)
{
	long long next = 0;
	for (int slot = 0; slot < APP_WATCH_SLOTS; slot++) {
		if (!a->due_ms[slot])
			continue;
		if (a->due_ms[slot] <= now) {
			send_apps_changed(a->q, a->w.names[slot], "files");
			a->due_ms[slot] = 0;
			continue;
		}
		next = !next || a->due_ms[slot] < next ? a->due_ms[slot] : next;
	}
	return next;
}

static void send_watching(const struct request *q, const struct app_watch *w)
{
	struct jw out;
	begin_reply(q, &out);
	jw_key(&out, "containers");
	jw_begin_array(&out);
	for (int slot = 0; slot < APP_WATCH_SLOTS; slot++)
		if (*w->names[slot])
			jw_string(&out, w->names[slot]);
	jw_end_array(&out);
	send_reply(q, &out, -1);
}

/* The reply, then apps_changed events on the same connection until the client hangs up or sends anything: the
 * launcher (PcWayland's AppWatch) reads apps again when a container's desktop files change, instead of polling. */
static const char *handle_watch_apps(struct request *q)
{
	static struct apps_watcher a;
	if (!q->s->has_cancel_fd)
		return fail(q, "bad_request", "watch_apps needs a connection of its own");
	memset(&a, 0, sizeof a);
	a.q = q;
	if (app_watch_init(&a.w))
		return fail(q, "io", "inotify is not available");
	sync_watched_containers(&a, 0);
	send_watching(q, &a.w);
	long long next_rescan = read_clock_ms() + APPS_RESCAN_MS;
	for (;;) {
		long long now = read_clock_ms();
		long long due = send_due_changes(&a, now);
		long long wake = due && due < next_rescan ? due : next_rescan;
		struct pollfd p[2] = { { a.w.fd, POLLIN, 0 }, { q->s->cancel_fd, POLLIN, 0 } };
		(void)poll(p, 2, wake > now ? (int)(wake - now) : 0);
		if (is_request_cancelled(q))
			break;
		now = read_clock_ms();
		if (p[0].revents & POLLIN)
			read_app_changes(&a, now);
		if (now >= next_rescan) {
			sync_watched_containers(&a, 1);
			next_rescan = now + APPS_RESCAN_MS;
		}
	}
	app_watch_close(&a.w);
	return NULL;
}

static const char *handle_antigravity(struct request *q)
{
	struct pc_features f;
	struct container c;
	struct antigravity_auth prev, next;
	char dir[PATH_MAX], text[512];
	const char *resolv = NULL, *error = NULL;
	int auth_changed = 0, port_changed = 0;

	read_user_features(q->s->env, q->user, &f);
	if (!*f.antigravity || find_container(&q->st, q->user, f.antigravity, &c))
		return "not_found";

	read_antigravity_auth(q->s->env, q->user, &prev);
	next = prev;

	const struct json *key_m = json_find(q->j, "ssh_key");
	if (key_m) {
		if (key_m->type != JSON_STRING || validate_antigravity_pubkey(key_m->str, next.ssh_key, sizeof next.ssh_key))
			return fail(q, "bad_request", "ssh_key is not a valid OpenSSH public key");
		auth_changed = 1;
	}
	if (json_find(q->j, "ssh_port")) {
		long long port = 0;
		if (json_int(q->j, "ssh_port", &port) || !is_valid_antigravity_port(port))
			return fail(q, "bad_request", "ssh_port must be from 1024 to 65535");
		if ((int)port != prev.ssh_port)
			port_changed = 1;
		next.ssh_port = (int)port;
		auth_changed = 1;
	}

	error = build_resolv(q, text, sizeof text, &resolv);
	if (error)
		return error;

	if (auth_changed) {
		snprintf(dir, sizeof dir, "%s/%u", q->s->env->data_root, q->user);
		if (make_dirs(dir, 0711) || save_antigravity_auth(q->s->env, q->user, &next))
			return "io";
	}

	int is_new = find_running_init(q, c.name) < 0;
	error = is_new ? start_container(q, &c, resolv) : NULL;
	if (error)
		return error;
	if (!is_new)
		refresh_resolv(q, &c, resolv);
	if (!is_new && port_changed && !q->s->env->is_rootless)
		stop_antigravity_in(q, &c);
	start_user_session(q, &c, is_new);
	struct jw w;
	begin_reply(q, &w);
	jw_key_string(&w, "name", c.name);
	jw_key_string(&w, "state", "running");
	send_reply(q, &w, -1);
	return NULL;
}

/* ---- dispatch --------------------------------------------------------------------------- */

static const struct {
	const char *cmd;
	const char *(*handle)(struct request *);
} HANDLERS[] = {
	{ "version", handle_version }, { "list", handle_list },	    { "create", handle_create }, { "start", handle_start },
	{ "provision", handle_provision }, { "stop", handle_stop },       { "delete", handle_delete }, { "rename", handle_rename }, { "exec", handle_exec },
	{ "resize", handle_resize },   { "apps", handle_apps },	    { "icon", handle_icon },	 { "stats", handle_stats },
	{ "android_shell", handle_android_shell }, { "launch_status", handle_launch_status },
	{ "container_options", handle_container_options }, { "updates", handle_updates }, { "upgrade", handle_upgrade }, { "container_devices", handle_container_devices }, { "settings", handle_settings }, { "features", handle_features },
	{ "antigravity", handle_antigravity }, { "network", handle_network },
	{ "export", handle_export }, { "import", handle_import }, { "kill", handle_kill }, { "base_logs", handle_base_logs },
	{ "usb_list", handle_usb_list },	   { "usb_share", handle_usb_share },	  { "usb_unshare", handle_usb_unshare },
	{ "disk_list", handle_disk_list },     { "disk_share", handle_disk_share },	  { "disk_unshare", handle_disk_unshare },
	{ "watch_apps", handle_watch_apps },
};

static const char *dispatch(struct request *q)
{
	const char *cmd = json_string(q->j, "cmd");
	if (!q->j)
		return fail(q, "bad_request", "not a JSON request");
	if (!cmd || json_int(q->j, "id", &q->id))
		return fail(q, "bad_request", "the request needs an integer id and a cmd");
	for (size_t i = 0; i < sizeof HANDLERS / sizeof *HANDLERS; i++)
		if (!strcmp(HANDLERS[i].cmd, cmd))
			return HANDLERS[i].handle(q);
	return fail(q, "bad_request", "unknown command");
}

void server_on_connect(struct server *s, unsigned peer_uid)
{
	if (peer_uid % AID_USER_OFFSET == AID_SYSTEM)
		prepare_wayland_dir(s, find_android_user(peer_uid));
}

void handle_request(struct server *s, unsigned peer_uid, const char *line, int fd, reply_fn reply, void *ctx)
{
	struct json *j = json_parse(line);
	struct request q = { .s = s, .j = j, .user = find_android_user(peer_uid), .fd = fd, .reply = reply, .ctx = ctx,
			     .st = { s->env->data_root } };
	const char *error = dispatch(&q);
	if (error)
		send_error(&q, error);
	if (q.fd >= 0)
		close(q.fd);
	json_free(j);
}
