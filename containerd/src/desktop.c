#define _GNU_SOURCE
#include "desktop.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "inroot.h"
#include "runtime.h"

#define ENTRY_MAX 65536
#define LINE_MAX_BYTES 16384
#define ICON_MAX_BYTES (4 * 1024 * 1024)
#define APPS_MAX 2048
#define GROUPS_MAX 16
#define DATA_DIRS_MAX APP_DIRS_MAX

/* ---- Exec ------------------------------------------------------------------------------- */

struct splitter {
	struct app_argv *a;
	size_t len;      /* bytes used in buf */
	int has_word;    /* the current argument has started (even if empty and quoted) */
	int keeps_codes; /* split_exec_template: field codes stay, a literal % is written %% */
};

static int put_char(struct splitter *s, char c)
{
	if (s->len + 2 > sizeof s->a->buf)
		return -1;
	if (!s->has_word) {
		if (s->a->argc == APP_ARGS_MAX)
			return -1;
		s->a->argv[s->a->argc++] = s->a->buf + s->len;
		s->has_word = 1;
	}
	s->a->buf[s->len++] = c;
	s->a->buf[s->len] = 0;
	return 0;
}

static int put_pair(struct splitter *s, char first, char second)
{
	return put_char(s, first) || put_char(s, second);
}

static void end_word(struct splitter *s)
{
	if (s->has_word)
		s->len++;
	s->has_word = 0;
}

/* %% is a percent sign; any other %x is a field code, which argv drops and the template keeps. */
static int put_percent(struct splitter *s, const char **p)
{
	char code = (*p)[1];
	*p += code ? 2 : 1;
	if (s->keeps_codes)
		return code ? put_pair(s, '%', code) : 0;
	return code == '%' ? put_char(s, '%') : 0;
}

/* Inside double quotes: \" \` \$ \\ are escapes, everything else is literal (no field codes there). */
static int put_quoted(struct splitter *s, const char **p)
{
	(*p)++;
	if (!s->has_word && put_char(s, 0) == 0)
		s->len--; /* an empty "" is still an argument */
	while (**p && **p != '"') {
		if (**p == '\\' && (*p)[1] && strchr("\"`$\\", (*p)[1]))
			(*p)++;
		char c = *(*p)++;
		if (s->keeps_codes && c == '%' ? put_pair(s, '%', '%') : put_char(s, c))
			return -1;
	}
	if (**p != '"')
		return -1;
	(*p)++;
	return 0;
}

static int split_words(const char *exec, struct app_argv *a, int keeps_codes)
{
	struct splitter s = { a, 0, 0, keeps_codes };
	*a = (struct app_argv){ 0 };
	for (const char *p = exec; *p;) {
		int failed = 0;
		if (*p == ' ' || *p == '\t') {
			end_word(&s);
			p++;
		} else if (*p == '"') {
			failed = put_quoted(&s, &p);
		} else if (*p == '%') {
			failed = put_percent(&s, &p);
		} else {
			failed = put_char(&s, *p++);
		}
		if (failed)
			return -1;
	}
	a->argv[a->argc] = NULL;
	return a->argc ? 0 : -1;
}

int split_exec(const char *exec, struct app_argv *a)
{
	return split_words(exec, a, 0);
}

int split_exec_template(const char *exec, struct app_argv *a)
{
	return split_words(exec, a, 1);
}

/* ---- Desktop Entry files ---------------------------------------------------------------- */

/* The Desktop Entry string escapes: \s \n \t \r \\ (Exec quoting comes after; \; stays for lists). */
static void unescape_value(const char *in, char *out, size_t cap)
{
	static const char ESCAPES[][2] = { { 's', ' ' }, { 'n', '\n' }, { 't', '\t' }, { 'r', '\r' }, { '\\', '\\' } };
	size_t n = 0;
	for (const char *p = in; *p && n + 1 < cap; p++) {
		char c = *p;
		for (size_t i = 0; c == '\\' && i < sizeof ESCAPES / sizeof *ESCAPES; i++)
			if (p[1] == ESCAPES[i][0]) {
				c = ESCAPES[i][1];
				p++;
				break;
			}
		out[n++] = c;
	}
	out[n] = 0;
}

/* The locale's names of a localized key, best first: ll_CC@mod as given, ll_CC, ll. */
struct locale_names {
	char names[3][64];
};

static void build_locale_names(const char *locale, struct locale_names *l)
{
	*l = (struct locale_names){ 0 };
	if (!locale || !*locale)
		return;
	snprintf(l->names[0], sizeof l->names[0], "%s", locale);
	snprintf(l->names[1], sizeof l->names[1], "%.*s", (int)strcspn(locale, ".@"), locale);
	snprintf(l->names[2], sizeof l->names[2], "%.*s", (int)strcspn(locale, "_.@"), locale);
}

/* How well "Key[<tag>]" fits the locale: 4, 3, 2 for the names above, 1 for "Key", 0 not at all. */
static int score_locale(const struct locale_names *l, const char *tag)
{
	if (!tag)
		return 1;
	for (int i = 0; i < 3; i++)
		if (*l->names[i] && !strcmp(l->names[i], tag))
			return 4 - i;
	return 0;
}

/* One group's value: the value of the best fitting key seen so far. */
struct value {
	char *out;
	size_t cap;
	int score;
};

struct entry_keys {
	char type[32], name[256], exec[1024], icon[256], categories[512], keywords[512], mime_types[8192];
	char startup_wm_class[128], path[256], try_exec[512], flatpak[128], actions[512];
	char only_show_in[256], not_show_in[256];
	char no_display[8], hidden[8], terminal[8], autostart_enabled[8], single_main_window[8];
};

struct action_keys {
	char id[64], name[128], exec[1024], icon[128];
};

struct entry_file {
	struct entry_keys entry;
	struct action_keys groups[GROUPS_MAX];
	int group_count;
};

struct key_slot {
	const char *key;
	int is_localized;
	char *out;
	size_t cap;
};

#define SLOT(k, localized, field) { k, localized, field, sizeof field }
#define SLOTS_MAX 24

static int pick_slot(const struct key_slot *slots, size_t count, const char *key, struct key_slot *slot)
{
	for (size_t i = 0; i < count; i++)
		if (!strcmp(slots[i].key, key)) {
			*slot = slots[i];
			return (int)i;
		}
	return -1;
}

/* The values the [Desktop Entry] group keeps (spec, "Recognized desktop entry keys"): the slot's
 * index, or -1 for keys it does not keep. */
static int find_entry_slot(struct entry_keys *k, const char *key, struct key_slot *slot)
{
	const struct key_slot SLOTS[] = {
		SLOT("Type", 0, k->type),
		SLOT("Name", 1, k->name),
		SLOT("Exec", 0, k->exec),
		SLOT("Icon", 0, k->icon),
		SLOT("Categories", 0, k->categories),
		SLOT("Keywords", 1, k->keywords),
		SLOT("MimeType", 0, k->mime_types),
		SLOT("StartupWMClass", 0, k->startup_wm_class),
		SLOT("Path", 0, k->path),
		SLOT("TryExec", 0, k->try_exec),
		SLOT("X-Flatpak", 0, k->flatpak),
		SLOT("Actions", 0, k->actions),
		SLOT("OnlyShowIn", 0, k->only_show_in),
		SLOT("NotShowIn", 0, k->not_show_in),
		SLOT("NoDisplay", 0, k->no_display),
		SLOT("Hidden", 0, k->hidden),
		SLOT("Terminal", 0, k->terminal),
		SLOT("X-GNOME-Autostart-enabled", 0, k->autostart_enabled),
		SLOT("SingleMainWindow", 0, k->single_main_window),
	};
	return pick_slot(SLOTS, sizeof SLOTS / sizeof *SLOTS, key, slot);
}

static int find_action_slot(struct action_keys *k, const char *key, struct key_slot *slot)
{
	const struct key_slot SLOTS[] = { SLOT("Name", 1, k->name), SLOT("Exec", 0, k->exec), SLOT("Icon", 0, k->icon) };
	return pick_slot(SLOTS, sizeof SLOTS / sizeof *SLOTS, key, slot);
}

static char *trim(char *s)
{
	while (*s == ' ' || *s == '\t')
		s++;
	char *end = s + strlen(s);
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
		*--end = 0;
	return s;
}

/* What the line reader is filling: the entry, an action group, or nothing (other groups). */
struct group_state {
	struct entry_file *file;
	struct action_keys *action; /* NULL in the entry */
	int is_entry;
	int scores[SLOTS_MAX];      /* the best locale score per slot of the current group */
};

static const char ACTION_PREFIX[] = "[Desktop Action ";

static void open_group(struct group_state *g, const char *line)
{
	size_t len = strlen(line), prefix = sizeof ACTION_PREFIX - 1;
	memset(g->scores, 0, sizeof g->scores);
	g->is_entry = !strcmp(line, "[Desktop Entry]");
	g->action = NULL;
	if (g->is_entry || strncmp(line, ACTION_PREFIX, prefix) || line[len - 1] != ']' || g->file->group_count == GROUPS_MAX)
		return;
	g->action = &g->file->groups[g->file->group_count++];
	snprintf(g->action->id, sizeof g->action->id, "%.*s", (int)(len - prefix - 1), line + prefix);
}

/* "Key[tag]" -> "Key" and "tag" (NULL without one). */
static const char *split_key(char *key)
{
	char *open = strchr(key, '[');
	size_t len = strlen(key);
	if (!open || key[len - 1] != ']')
		return NULL;
	*open = 0;
	key[len - 1] = 0;
	return open + 1;
}

static void store_value(struct group_state *g, const struct locale_names *l, char *key, const char *value)
{
	struct key_slot slot;
	const char *tag = split_key(key);
	int index = g->is_entry ? find_entry_slot(&g->file->entry, key, &slot)
				: g->action ? find_action_slot(g->action, key, &slot) : -1;
	if (index < 0 || (tag && !slot.is_localized))
		return;
	int score = score_locale(l, tag), *best = &g->scores[index];
	if (!score || score < *best)
		return;
	*best = score;
	unescape_value(value, slot.out, slot.cap);
}

static void read_groups(const char *text, const char *locale, struct entry_file *file)
{
	static char line[LINE_MAX_BYTES];
	struct locale_names l;
	struct group_state g = { file, NULL, 0, { 0 } };
	build_locale_names(locale, &l);
	for (const char *p = text; *p;) {
		size_t len = strcspn(p, "\n");
		snprintf(line, sizeof line, "%.*s", (int)len, p);
		p += len + (p[len] == '\n');
		char *t = trim(line), *eq = strchr(t, '=');
		if (*t == '[') {
			open_group(&g, t);
			continue;
		}
		if (*t == '#' || !eq)
			continue;
		*eq = 0;
		store_value(&g, &l, trim(t), trim(eq + 1));
	}
}

/* ---- lists (Categories=A;B;) ------------------------------------------------------------ */

/* Calls each item of a ';' list until it returns nonzero; that value, or 0. */
static int each_item(const char *list, int (*fn)(const char *item, void *ctx), void *ctx)
{
	char item[256];
	for (const char *p = list; *p;) {
		size_t len = strcspn(p, ";");
		snprintf(item, sizeof item, "%.*s", (int)len, p);
		p += len + (p[len] == ';');
		int result = *item ? fn(item, ctx) : 0;
		if (result)
			return result;
	}
	return 0;
}

static int is_same_text(const char *item, void *ctx)
{
	return !strcmp(item, (const char *)ctx);
}

static int has_item(const char *list, const char *item)
{
	return each_item(list, is_same_text, (void *)item);
}

/* This desktop's names for OnlyShowIn/NotShowIn: the XDG_CURRENT_DESKTOP of the exec environment (runtime.c), so
 * the menu and the autostart entries pick what GLib in the container picks: an entry only for other desktops
 * (GNOME, KDE, XFCE) is left out. */
static const char *const DESKTOP_NAMES[] = { "CapivaOS", NULL };

static int is_for_this_desktop(const struct entry_keys *k)
{
	int is_listed = !*k->only_show_in, is_excluded = 0;
	for (const char *const *name = DESKTOP_NAMES; *name; name++) {
		is_listed = is_listed || has_item(k->only_show_in, *name);
		is_excluded = is_excluded || has_item(k->not_show_in, *name);
	}
	return is_listed && !is_excluded;
}

/* ---- [Desktop Entry] -------------------------------------------------------------------- */

static const struct action_keys *find_group(const struct entry_file *f, const char *id)
{
	for (int i = 0; i < f->group_count; i++)
		if (!strcmp(f->groups[i].id, id))
			return &f->groups[i];
	return NULL;
}

struct action_fill {
	const struct entry_file *file;
	struct desktop_app *app;
};

static int add_action(const char *id, void *ctx)
{
	struct action_fill *fill = ctx;
	const struct action_keys *group = find_group(fill->file, id);
	if (!group || !*group->name || !*group->exec)
		return 0;
	struct desktop_action *a = &fill->app->actions[fill->app->action_count++];
	snprintf(a->id, sizeof a->id, "%s", group->id);
	snprintf(a->name, sizeof a->name, "%s", group->name);
	snprintf(a->exec, sizeof a->exec, "%s", group->exec);
	snprintf(a->icon, sizeof a->icon, "%s", group->icon);
	return fill->app->action_count == APP_ACTIONS_MAX;
}

static int is_shown_application(const struct entry_keys *k)
{
	return !strcmp(k->type, "Application") && *k->exec && *k->name && strcmp(k->hidden, "true") && is_for_this_desktop(k);
}

static const struct entry_file *read_entry_file(const char *text, const char *locale)
{
	static struct entry_file f;
	memset(&f, 0, sizeof f);
	read_groups(text, locale, &f);
	return &f;
}

int parse_desktop_file(const char *text, const char *locale, struct desktop_app *app)
{
	const struct entry_file *f = read_entry_file(text, locale);
	const struct entry_keys *k = &f->entry;
	if (!is_shown_application(k))
		return -1;
	*app = (struct desktop_app){ .terminal = !strcmp(k->terminal, "true"), .no_display = !strcmp(k->no_display, "true"),
				     .multi_window = !strcmp(k->single_main_window, "false") };
	snprintf(app->name, sizeof app->name, "%s", k->name);
	snprintf(app->exec, sizeof app->exec, "%s", k->exec);
	snprintf(app->icon, sizeof app->icon, "%s", k->icon);
	snprintf(app->categories, sizeof app->categories, "%s", k->categories);
	snprintf(app->keywords, sizeof app->keywords, "%s", k->keywords);
	snprintf(app->mime_types, sizeof app->mime_types, "%s", k->mime_types);
	snprintf(app->startup_wm_class, sizeof app->startup_wm_class, "%s", k->startup_wm_class);
	snprintf(app->path, sizeof app->path, "%s", k->path);
	snprintf(app->flatpak, sizeof app->flatpak, "%s", k->flatpak);
	snprintf(app->try_exec, sizeof app->try_exec, "%.255s", k->try_exec);
	struct action_fill fill = { f, app };
	each_item(k->actions, add_action, &fill);
	return 0;
}

/* XDG Autostart: an application of this desktop, not Hidden and not turned off by X-GNOME-Autostart-enabled=false
 * (GNOME's key, which the portal's Background frontend and most apps write). Name is not needed. */
static int is_autostarted(const struct entry_keys *k)
{
	return !strcmp(k->type, "Application") && *k->exec && strcmp(k->hidden, "true") && strcmp(k->autostart_enabled, "false") &&
	       is_for_this_desktop(k);
}

/* Fills name, exec, path, try_exec and terminal of an entry that starts with the session; -1 otherwise. */
static int parse_autostart_file(const char *text, const char *locale, struct desktop_app *app)
{
	const struct entry_keys *k = &read_entry_file(text, locale)->entry;
	if (!is_autostarted(k))
		return -1;
	*app = (struct desktop_app){ .terminal = !strcmp(k->terminal, "true") };
	snprintf(app->name, sizeof app->name, "%s", k->name);
	snprintf(app->exec, sizeof app->exec, "%s", k->exec);
	snprintf(app->path, sizeof app->path, "%s", k->path);
	snprintf(app->try_exec, sizeof app->try_exec, "%.255s", k->try_exec);
	return 0;
}

int parse_desktop_entry(const char *text, const char *locale, struct desktop_app *app)
{
	return parse_desktop_file(text, locale, app) || app->no_display ? -1 : 0;
}

/* ---- places ----------------------------------------------------------------------------- */

/* A path inside the container, opened in the home when it is under it, else in the rootfs. */
static int open_place(const struct app_places *p, const char *path, int flags)
{
	char rel[1024];
	size_t n = p->home ? strlen(p->home) : 0;
	int is_home = p->home_fd >= 0 && n && !strncmp(path, p->home, n) && (path[n] == '/' || !path[n]);
	if (normalize_rel(is_home ? path + n : path, rel, sizeof rel))
		return -1;
	return open_in_root(is_home ? p->home_fd : p->root_fd, rel, flags, 0);
}

/* Links are followed, inside the container's root (open_in_root): Flatpak exports its apps' icons and
 * entries as links into each app's own files. */
static int is_regular_place(const struct app_places *p, const char *path, int needs_exec)
{
	struct stat st;
	int fd = open_place(p, path, O_RDONLY | O_NONBLOCK);
	int ok = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && (!needs_exec || (st.st_mode & 0111));
	if (fd >= 0)
		close(fd);
	return ok;
}

static int read_place(const struct app_places *p, const char *path, char *out, size_t cap)
{
	int fd = open_place(p, path, O_RDONLY | O_NONBLOCK);
	ssize_t n = fd >= 0 ? read(fd, out, cap - 1) : -1;
	if (fd >= 0)
		close(fd);
	out[n > 0 ? n : 0] = 0;
	return n > 0 ? 0 : -1;
}

/* Whether a folder of the colon list has that program. */
static int has_program_in(const struct app_places *p, const char *dirs, const char *program)
{
	char path[1024];
	for (const char *dir = dirs; *dir;) {
		size_t len = strcspn(dir, ":");
		snprintf(path, sizeof path, "%.*s/%s", (int)len, dir, program);
		if (len && is_regular_place(p, path, 1))
			return 1;
		dir += len + (dir[len] == ':');
	}
	return 0;
}

/* TryExec: a program the app needs, by absolute path or in the PATH a launch gets (the container's /etc/environment
 * PATH, else DEFAULT_PATH: PROTOCOL.md, "exec"), or where Flatpak exports its apps' commands. */
static int has_program(const struct app_places *p, const char *program)
{
	static char environment[8192];
	char path[EXEC_PATH_MAX];
	if (!*program || strchr(program, '/'))
		return !*program || is_regular_place(p, program, 1);
	read_place(p, "/etc/environment", environment, sizeof environment);
	find_environment(environment, "PATH", path, sizeof path);
	return has_program_in(p, *path ? path : DEFAULT_PATH, program) ||
	       has_program_in(p, "/var/lib/flatpak/exports/bin:/var/lib/flatpak-user/exports/bin", program);
}

/* The XDG data folders, best first: XDG_DATA_HOME, XDG_DATA_DIRS (both from the container's
 * /etc/environment when it sets them), then what Flatpak exports, system-wide and for the user
 * (FLATPAK_USER_DIR, runtime.c): the distro's own packages hide a Flatpak app of the same id. The two Flatpak
 * folders always fit: the folders before them stop at FLATPAK_DIRS places short of the cap, so a long
 * XDG_DATA_DIRS never hides the apps Flatpak installed. */
#define FLATPAK_DIRS 2

struct data_dirs {
	char dirs[DATA_DIRS_MAX][256];
	int count;
	int limit;
};

static void add_data_dir(struct data_dirs *d, const char *home, const char *dir)
{
	char path[256];
	int has_home = !strncmp(dir, "$HOME", 5) && (dir[5] == '/' || !dir[5]);
	snprintf(path, sizeof path, "%s%s", has_home ? home : "", dir + (has_home ? 5 : 0));
	if (*path != '/' || d->count >= d->limit || (has_home && !*home))
		return;
	for (int i = 0; i < d->count; i++)
		if (!strcmp(d->dirs[i], path))
			return;
	snprintf(d->dirs[d->count++], sizeof d->dirs[0], "%s", path);
}

static void add_dir_list(struct data_dirs *d, const char *home, const char *list)
{
	char dir[256];
	for (const char *p = list; *p;) {
		size_t len = strcspn(p, ":");
		snprintf(dir, sizeof dir, "%.*s", (int)len, p);
		p += len + (p[len] == ':');
		add_data_dir(d, home, dir);
	}
}

static void find_data_dirs(const struct app_places *p, struct data_dirs *d)
{
	static char environment[8192];
	char data_home[256], data_dirs[1024];
	const char *home = p->home ? p->home : "";
	*d = (struct data_dirs){ .limit = DATA_DIRS_MAX - FLATPAK_DIRS };
	read_place(p, "/etc/environment", environment, sizeof environment);
	find_environment(environment, "XDG_DATA_HOME", data_home, sizeof data_home);
	find_environment(environment, "XDG_DATA_DIRS", data_dirs, sizeof data_dirs);
	add_data_dir(d, home, *data_home ? data_home : "$HOME/.local/share");
	add_dir_list(d, home, *data_dirs ? data_dirs : "/usr/local/share:/usr/share");
	d->limit = DATA_DIRS_MAX;
	add_data_dir(d, home, "/var/lib/flatpak/exports/share");
	add_data_dir(d, home, "/var/lib/flatpak-user/exports/share");
}

/* The XDG config folders, best first: XDG_CONFIG_HOME (~/.config), then XDG_CONFIG_DIRS (/etc/xdg), both from the
 * container's /etc/environment when it sets them, as the data folders above. */
static void find_config_dirs(const struct app_places *p, struct data_dirs *d)
{
	static char environment[8192];
	char config_home[256], config_dirs[1024];
	const char *home = p->home ? p->home : "";
	*d = (struct data_dirs){ .limit = DATA_DIRS_MAX };
	read_place(p, "/etc/environment", environment, sizeof environment);
	find_environment(environment, "XDG_CONFIG_HOME", config_home, sizeof config_home);
	find_environment(environment, "XDG_CONFIG_DIRS", config_dirs, sizeof config_dirs);
	add_data_dir(d, home, *config_home ? config_home : "$HOME/.config");
	add_dir_list(d, home, *config_dirs ? config_dirs : "/etc/xdg");
}

/* Where an entry comes from: what removes it (README, "Uninstalling"). */
static const char *find_source(const struct app_places *p, const char *dir)
{
	size_t n = p->home ? strlen(p->home) : 0;
	if (n && !strncmp(dir, p->home, n) && dir[n] == '/')
		return "user";
	if (strstr(dir, "/flatpak-user/exports/"))
		return "flatpak-user";
	return strstr(dir, "/flatpak/exports/") ? "flatpak" : "system";
}

/* ---- icons ------------------------------------------------------------------------------ */

static const struct {
	const char *ext;
	const char *format;
} FORMATS[] = { { ".png", "png" }, { ".svg", "svg" }, { ".xpm", "xpm" } };

static const char *find_format(const char *path)
{
	size_t len = strlen(path);
	for (size_t i = 0; i < sizeof FORMATS / sizeof *FORMATS; i++) {
		size_t n = strlen(FORMATS[i].ext);
		if (len > n && !strcmp(path + len - n, FORMATS[i].ext))
			return FORMATS[i].format;
	}
	return NULL;
}

/* Where an icon name is looked for, best first: big PNGs, SVG, small PNGs, then pixmaps; each in every
 * data folder (the distro's share, the user's, what Flatpak exports from its apps). */
static const char *const ICON_PLACES[] = {
	"icons/hicolor/512x512/apps/%s.png", "icons/hicolor/256x256/apps/%s.png", "icons/hicolor/192x192/apps/%s.png",
	"icons/hicolor/128x128/apps/%s.png", "icons/hicolor/96x96/apps/%s.png",   "icons/hicolor/scalable/apps/%s.svg",
	"icons/hicolor/72x72/apps/%s.png",   "icons/hicolor/64x64/apps/%s.png",   "icons/hicolor/48x48/apps/%s.png",
	"icons/hicolor/32x32/apps/%s.png",   "icons/hicolor/24x24/apps/%s.png",   "icons/hicolor/16x16/apps/%s.png",
	"pixmaps/%s.png",		     "pixmaps/%s.svg",			  "pixmaps/%s.xpm",
};

static void set_icon(struct desktop_app *app, const char *path)
{
	snprintf(app->icon_path, sizeof app->icon_path, "%.511s", path);
	app->icon_format = find_format(path);
}

static int is_flatpak_source(const char *source)
{
	return !strncmp(source, "flatpak", 7);
}

static void find_app_icon(const struct app_places *p, const struct data_dirs *d, struct desktop_app *app)
{
	char name[256], path[1024], place[128];
	app->icon_path[0] = 0;
	app->icon_format = NULL;
	if (app->icon[0] == '/') {
		if (find_format(app->icon) && !normalize_rel(app->icon, name, sizeof name) && is_regular_place(p, app->icon, 0)) {
			snprintf(path, sizeof path, "/%s", name);
			set_icon(app, path);
		}
		return;
	}
	snprintf(name, sizeof name, "%s", app->icon);
	if (find_format(name))
		name[strlen(name) - 4] = 0;
	if (!*name || strchr(name, '/'))
		return;
	/* A Flatpak app and a distro package of the same program can share an icon name: the first pass looks only
	 * where the entry itself comes from (Flatpak's exports, or the other folders), the second anywhere. */
	for (int pass = 0; pass < 2; pass++)
		for (size_t i = 0; i < sizeof ICON_PLACES / sizeof *ICON_PLACES; i++)
			for (int r = 0; r < d->count; r++) {
				if (pass == 0 && is_flatpak_source(find_source(p, d->dirs[r])) != is_flatpak_source(app->source))
					continue;
				snprintf(place, sizeof place, "%s/%s", "%s", ICON_PLACES[i]);
				snprintf(path, sizeof path, place, d->dirs[r], name);
				if (is_regular_place(p, path, 0)) {
					set_icon(app, path);
					return;
				}
			}
}

int open_icon_in(const struct app_places *p, const char *path, const char **format, int *size)
{
	struct stat st;
	*format = find_format(path);
	if (!*format)
		return -1;
	int fd = open_place(p, path, O_RDONLY | O_NONBLOCK);
	if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= ICON_MAX_BYTES) {
		*size = (int)st.st_size;
		return fd;
	}
	if (fd >= 0)
		close(fd);
	return -1;
}

int open_icon(int root_fd, const char *path, const char **format, int *size)
{
	struct app_places p = { root_fd, -1, "" };
	return open_icon_in(&p, path, format, size);
}

/* ---- listing ---------------------------------------------------------------------------- */

/* Every file of an id seen so far takes a place in the list; is_shadow marks the ones that are not
 * listed (Hidden, another desktop's, no application) but still hide the same id further on. */
struct app_list {
	struct desktop_app *apps;
	char (*shadows)[128]; /* ids of files that hide later ones without being listed */
	int count, shadow_count, cap;
};

static int has_id(const struct app_list *l, const char *id)
{
	for (int i = 0; i < l->count; i++)
		if (!strcmp(l->apps[i].id, id))
			return 1;
	for (int i = 0; i < l->shadow_count; i++)
		if (!strcmp(l->shadows[i], id))
			return 1;
	return 0;
}

/* Room for one more file of either kind: an app or a shadow (a folder of other desktops' entries, as /etc/xdg/autostart
 * of a GNOME distro, can have more shadows than apps). */
static int grow(struct app_list *l)
{
	if (l->count < l->cap && l->shadow_count < l->cap)
		return 0;
	int cap = l->cap ? l->cap * 2 : 64;
	struct desktop_app *apps = cap <= APPS_MAX ? realloc(l->apps, (size_t)cap * sizeof *apps) : NULL;
	char(*shadows)[128] = apps ? realloc(l->shadows, (size_t)cap * sizeof *shadows) : NULL;
	if (apps)
		l->apps = apps;
	if (!shadows)
		return -1;
	l->shadows = shadows;
	l->cap = cap;
	return 0;
}

static int is_desktop_file(const char *name, size_t cap)
{
	size_t len = strlen(name);
	return len > 8 && len - 8 < cap && !strcmp(name + len - 8, ".desktop");
}

struct dir_scan {
	const struct app_places *places;
	const char *locale;
	const char *dir; /* the data folder's applications/ (or the config folder's autostart/), inside the container */
	const char *source;
	int (*parse)(const char *text, const char *locale, struct desktop_app *app); /* -1: the file only hides its id */
};

static void add_file(const struct dir_scan *s, struct app_list *l, const char *file_name)
{
	static char text[ENTRY_MAX];
	char id[128], path[1024];
	snprintf(id, sizeof id, "%.*s", (int)(strlen(file_name) - 8), file_name);
	snprintf(path, sizeof path, "%s/%s", s->dir, file_name);
	if (has_id(l, id) || grow(l) || read_place(s->places, path, text, sizeof text))
		return;
	struct desktop_app *app = &l->apps[l->count];
	int is_listed = !s->parse(text, s->locale, app);
	if (!is_listed) {
		snprintf(l->shadows[l->shadow_count++], sizeof *l->shadows, "%s", id);
		return;
	}
	snprintf(app->id, sizeof app->id, "%s", id);
	snprintf(app->file, sizeof app->file, "%.511s", path);
	app->source = s->source;
	l->count++;
}

static void add_dir_apps(const struct dir_scan *s, struct app_list *l)
{
	int fd = open_place(s->places, s->dir, O_RDONLY | O_DIRECTORY);
	DIR *d = fd >= 0 ? fdopendir(fd) : NULL;
	if (!d) {
		if (fd >= 0)
			close(fd);
		return;
	}
	for (struct dirent *e; (e = readdir(d));)
		if (is_desktop_file(e->d_name, 128))
			add_file(s, l, e->d_name);
	closedir(d);
}

static int compare_ids(const void *a, const void *b)
{
	return strcmp(((const struct desktop_app *)a)->id, ((const struct desktop_app *)b)->id);
}

/* Kept: an argv, the program TryExec names, and a launcher entry unless with_hidden. */
static int is_kept(const struct app_places *p, struct desktop_app *app, int with_hidden)
{
	return (with_hidden || !app->no_display) && !split_exec(app->exec, &app->argv) && has_program(p, app->try_exec);
}

int list_apps_in(const struct app_places *p, const char *locale, int with_hidden, struct desktop_app **apps)
{
	struct app_list l = { 0 };
	struct data_dirs d;
	char dir[512];
	find_data_dirs(p, &d);
	for (int i = 0; i < d.count; i++) {
		snprintf(dir, sizeof dir, "%s/applications", d.dirs[i]);
		struct dir_scan s = { p, locale, dir, find_source(p, d.dirs[i]), parse_desktop_file };
		add_dir_apps(&s, &l);
	}
	free(l.shadows);
	qsort(l.apps, (size_t)l.count, sizeof *l.apps, compare_ids);
	int kept = 0;
	for (int i = 0; i < l.count; i++) {
		if (!is_kept(p, &l.apps[i], with_hidden))
			continue;
		find_app_icon(p, &d, &l.apps[i]);
		if (kept != i)
			l.apps[kept] = l.apps[i];
		split_exec(l.apps[kept].exec, &l.apps[kept].argv); /* argv points into the moved copy */
		kept++;
	}
	*apps = l.apps ? l.apps : calloc(1, sizeof **apps);
	return *apps ? kept : -1;
}

/* Run with the session: an argv, the program TryExec names, and no terminal (a session has none to open). */
static int is_autostart_kept(const struct app_places *p, struct desktop_app *app)
{
	return !app->terminal && !split_exec(app->exec, &app->argv) && has_program(p, app->try_exec);
}

int list_autostart_in(const struct app_places *p, struct desktop_app **apps)
{
	struct app_list l = { 0 };
	struct data_dirs d;
	char dir[512];
	find_config_dirs(p, &d);
	for (int i = 0; i < d.count; i++) {
		snprintf(dir, sizeof dir, "%s/autostart", d.dirs[i]);
		struct dir_scan s = { p, NULL, dir, find_source(p, d.dirs[i]), parse_autostart_file };
		add_dir_apps(&s, &l);
	}
	free(l.shadows);
	qsort(l.apps, (size_t)l.count, sizeof *l.apps, compare_ids);
	int kept = 0;
	for (int i = 0; i < l.count; i++) {
		if (!is_autostart_kept(p, &l.apps[i]))
			continue;
		if (kept != i)
			l.apps[kept] = l.apps[i];
		split_exec(l.apps[kept].exec, &l.apps[kept].argv); /* argv points into the moved copy */
		kept++;
	}
	*apps = l.apps ? l.apps : calloc(1, sizeof **apps);
	return *apps ? kept : -1;
}

int list_app_dirs(const struct app_places *p, char dirs[][APP_DIR_MAX], int cap)
{
	struct data_dirs d;
	int count = 0;
	find_data_dirs(p, &d);
	for (int i = 0; i < d.count && count < cap; i++)
		snprintf(dirs[count++], APP_DIR_MAX, "%s/applications", d.dirs[i]);
	return count;
}

int open_app_place(const struct app_places *p, const char *path, int flags)
{
	return open_place(p, path, flags);
}

int list_apps(int root_fd, const char *locale, struct desktop_app **apps)
{
	struct app_places p = { root_fd, -1, "" };
	return list_apps_in(&p, locale, 0, apps);
}
