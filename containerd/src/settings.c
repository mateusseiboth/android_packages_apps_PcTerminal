#define _GNU_SOURCE
#include "settings.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "container_files.h"
#include "inroot.h"
#include "util.h"

#define CURSOR_SIZE_MIN 8
#define CURSOR_SIZE_MAX 256
#define TEXT_SCALE_MIN 50
#define TEXT_SCALE_MAX 300
#define SETTINGS_TEXT_MAX 4096
#define ARCHIVE_STRINGS_MAX (1 << 20)
#define ZONE_DATA_MAX (1 << 20)

void init_settings(struct pc_settings *s) { *s = (struct pc_settings){ .dark = -1, .clock_24h = -1, .animations = -1 }; }

/* ---- what a request may carry ----------------------------------------------------------- */

static int is_in(char c, const char *set) { return c && strchr(set, c); }

static int is_run_of(const char *s, size_t len, const char *set)
{
	for (size_t i = 0; i < len; i++)
		if (!is_in(s[i], set))
			return 0;
	return 1;
}

#define LOWER "abcdefghijklmnopqrstuvwxyz"
#define UPPER "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define DIGITS "0123456789"
#define HEX DIGITS "abcdefABCDEF"

/* "pt", "pt_BR", "es_419": a language of 2 or 3 letters, then a territory of 2 letters or 3 digits. */
static int is_locale(const char *s)
{
	size_t lang = strspn(s, LOWER), len = strlen(s);
	if (lang < 2 || lang > 3)
		return 0;
	if (len == lang)
		return 1;
	const char *territory = s + lang + 1;
	size_t rest = len - lang - 1;
	return s[lang] == '_' && rest >= 2 && rest <= 3 && (rest == 2 ? is_run_of(territory, 2, UPPER) : is_run_of(territory, 3, DIGITS));
}

/* An Olson id, a path below the zoneinfo folder: no "..", no leading or doubled slash. */
static int is_zone(const char *s)
{
	size_t len = strlen(s);
	return len && len < sizeof ((struct pc_settings *)0)->time_zone && is_run_of(s, len, LOWER UPPER DIGITS "/_+-") &&
	       s[0] != '/' && s[len - 1] != '/' && !strstr(s, "//") && !strstr(s, "..") && s[0] != '-';
}

static int is_color(const char *s) { return s[0] == '#' && strlen(s) == 7 && is_run_of(s + 1, 6, HEX); }

static int copy_checked(char *out, size_t cap, const char *value, int (*is_valid)(const char *))
{
	if (!value || !is_valid(value) || strlen(value) >= cap)
		return -1;
	snprintf(out, cap, "%s", value);
	return 0;
}

static int merge_string(const struct json *j, const char *key, char *out, size_t cap, int (*is_valid)(const char *))
{
	return json_find(j, key) ? copy_checked(out, cap, json_string(j, key), is_valid) : 0;
}

static int merge_flag(const struct json *j, const char *key, int *out)
{
	const struct json *m = json_find(j, key);
	if (!m)
		return 0;
	if (m->type != JSON_BOOL)
		return -1;
	*out = m->boolean;
	return 0;
}

static int merge_dark(const struct json *j, struct pc_settings *s) { return merge_flag(j, "dark", &s->dark); }

static int merge_text_scale(const struct json *j, struct pc_settings *s)
{
	long long scale = 0;
	if (!json_find(j, "text_scale"))
		return 0;
	if (json_int(j, "text_scale", &scale) || scale < TEXT_SCALE_MIN || scale > TEXT_SCALE_MAX)
		return -1;
	s->text_scale = (int)scale;
	return 0;
}

static int merge_cursor_size(const struct json *j, struct pc_settings *s)
{
	long long size = 0;
	if (!json_find(j, "cursor_size"))
		return 0;
	if (json_int(j, "cursor_size", &size) || size < CURSOR_SIZE_MIN || size > CURSOR_SIZE_MAX)
		return -1;
	s->cursor_size = (int)size;
	return 0;
}

int merge_settings(struct pc_settings *s, const struct json *j)
{
	if (!j || j->type != JSON_OBJECT)
		return -1;
	return merge_string(j, "locale", s->locale, sizeof s->locale, is_locale) |
	       merge_string(j, "time_zone", s->time_zone, sizeof s->time_zone, is_zone) |
	       merge_string(j, "accent", s->accent, sizeof s->accent, is_color) | merge_dark(j, s) | merge_cursor_size(j, s) |
	       merge_text_scale(j, s) | merge_flag(j, "clock_24h", &s->clock_24h) | merge_flag(j, "animations", &s->animations);
}

/* ---- the file ---------------------------------------------------------------------------- */

void read_settings(const char *path, struct pc_settings *s)
{
	static char text[SETTINGS_TEXT_MAX];
	init_settings(s);
	if (read_text_file(path, text, sizeof text))
		return;
	struct json *j = json_parse(text);
	struct pc_settings read = *s;
	if (!merge_settings(&read, j))
		*s = read;
	json_free(j);
}

static void write_known_string(struct jw *w, const char *key, const char *value)
{
	if (*value)
		jw_key_string(w, key, value);
}

int save_settings(const char *path, const struct pc_settings *s)
{
	struct jw w;
	jw_init(&w);
	jw_begin_object(&w);
	write_known_string(&w, "locale", s->locale);
	write_known_string(&w, "time_zone", s->time_zone);
	write_known_string(&w, "accent", s->accent);
	if (s->dark >= 0)
		jw_key_bool(&w, "dark", s->dark);
	if (s->cursor_size)
		jw_key_int(&w, "cursor_size", s->cursor_size);
	if (s->text_scale)
		jw_key_int(&w, "text_scale", s->text_scale);
	if (s->clock_24h >= 0)
		jw_key_bool(&w, "clock_24h", s->clock_24h);
	if (s->animations >= 0)
		jw_key_bool(&w, "animations", s->animations);
	jw_end_object(&w);
	int failed = save_text_file(path, jw_line(&w), 0600);
	jw_free(&w);
	return failed;
}

/* ---- the accent ------------------------------------------------------------------------- */

/* libadwaita's accent colors (GNOME 47); slate is the one for a color with little saturation. */
static const struct {
	const char *name;
	unsigned rgb;
} ACCENTS[] = {
	{ "blue", 0x3584e4 }, { "teal", 0x2190a4 }, { "green", 0x3a944a }, { "yellow", 0xc88800 },
	{ "orange", 0xed5b00 }, { "red", 0xe62d42 }, { "pink", 0xd56199 }, { "purple", 0x9141ac },
};
#define GRAY_ACCENT "slate"

struct hsv {
	int hue;    /* degrees */
	int chroma; /* max - min of the channels */
	int value;  /* max of the channels */
};

static int max3(int a, int b, int c) { return a > b ? (a > c ? a : c) : (b > c ? b : c); }
static int min3(int a, int b, int c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); }

static struct hsv find_hsv(unsigned rgb)
{
	int r = (int)(rgb >> 16 & 255), g = (int)(rgb >> 8 & 255), b = (int)(rgb & 255);
	int max = max3(r, g, b), c = max - min3(r, g, b);
	int sixths = !c ? 0 : max == r ? 60 * (g - b) / c : max == g ? 60 * (b - r) / c + 120 : 60 * (r - g) / c + 240;
	return (struct hsv){ (sixths + 360) % 360, c, max };
}

static int find_hue_distance(int a, int b)
{
	int d = abs(a - b);
	return d > 180 ? 360 - d : d;
}

const char *find_accent_name(const char *hex)
{
	if (!hex || !is_color(hex))
		return NULL;
	struct hsv color = find_hsv((unsigned)strtoul(hex + 1, NULL, 16));
	/* Saturation under a fifth: a gray, whatever its hue. */
	if (color.chroma * 5 < color.value || !color.value)
		return GRAY_ACCENT;
	size_t best = 0;
	for (size_t i = 1; i < sizeof ACCENTS / sizeof *ACCENTS; i++)
		if (find_hue_distance(find_hsv(ACCENTS[i].rgb).hue, color.hue) < find_hue_distance(find_hsv(ACCENTS[best].rgb).hue, color.hue))
			best = i;
	return ACCENTS[best].name;
}

/* ---- the language ----------------------------------------------------------------------- */

static int is_in_root(int root, const char *rel, int is_dir)
{
	struct stat st;
	int fd = open_in_root(root, rel, O_PATH, 0);
	int found = fd >= 0 && !fstat(fd, &st) && (is_dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode));
	if (fd >= 0)
		close(fd);
	return found;
}

/* glibc's locale-archive header (locale/locarchive.h): native byte order. */
struct archive_head {
	uint32_t magic, serial, namehash_offset, namehash_used, namehash_size, string_offset, string_used, string_size;
};
#define ARCHIVE_MAGIC 0xde020109u

/* The archive's string table holds the names of its locales and aliases ("pt_BR.utf8"). */
static int is_in_archive(int root, const char *name)
{
	struct archive_head h;
	int fd = open_in_root(root, "usr/lib/locale/locale-archive", O_RDONLY, 0), found = 0;
	if (fd < 0)
		return 0;
	char *strings = pread(fd, &h, sizeof h, 0) == (ssize_t)sizeof h && h.magic == ARCHIVE_MAGIC && h.string_used < ARCHIVE_STRINGS_MAX
				? calloc(1, h.string_used + 1)
				: NULL;
	if (strings && pread(fd, strings, h.string_used, h.string_offset) == (ssize_t)h.string_used)
		for (const char *p = strings; !found && p < strings + h.string_used; p += strlen(p) + 1)
			found = !strcmp(p, name);
	free(strings);
	close(fd);
	return found;
}

/* musl has no locale files: any name works for its UTF-8. */
static int is_musl(int root) { return is_in_root(root, "lib/ld-musl-x86_64.so.1", 0); }

int has_locale(int root, const char *locale)
{
	char name[48], rel[96];
	if (!*locale)
		return 0;
	snprintf(name, sizeof name, "%s.utf8", locale);
	snprintf(rel, sizeof rel, "usr/lib/locale/%s/LC_CTYPE", name);
	return is_musl(root) || is_in_root(root, rel, 0) || is_in_archive(root, name);
}

int has_locale_source(int root, const char *locale)
{
	char rel[96];
	snprintf(rel, sizeof rel, "usr/share/i18n/locales/%s", locale);
	return *locale && is_in_root(root, rel, 0) &&
	       (is_in_root(root, "usr/share/i18n/charmaps/UTF-8.gz", 0) || is_in_root(root, "usr/share/i18n/charmaps/UTF-8", 0));
}

void build_lang(int root, const struct pc_settings *s, char *out, size_t cap)
{
	snprintf(out, cap, "%s.UTF-8", has_locale(root, s->locale) ? s->locale : "C");
}

/* ---- the time zone ---------------------------------------------------------------------- */

/* bionic's tzdata (bionic/libc/tzcode/bionic.cpp): a header, an index of names, then TZif files; big endian. */
struct tzdata_head {
	char version[12]; /* "tzdata2025b" */
	int32_t index_offset, data_offset, final_offset;
};
struct tzdata_entry {
	char name[40];
	int32_t start, length, unused;
};

static char *read_at(int fd, size_t len, off_t at)
{
	char *out = len ? malloc(len) : NULL;
	if (out && pread(fd, out, len, at) == (ssize_t)len)
		return out;
	free(out);
	return NULL;
}

static char *find_zone_in(int fd, const struct tzdata_head *h, const char *zone, size_t *len)
{
	uint32_t index = ntohl((uint32_t)h->index_offset), data = ntohl((uint32_t)h->data_offset);
	size_t size = data > index ? data - index : 0;
	struct tzdata_entry *entries = size % sizeof *entries ? NULL : (struct tzdata_entry *)read_at(fd, size, index);
	char *out = NULL;
	for (size_t i = 0; entries && !out && i < size / sizeof *entries; i++) {
		uint32_t length = ntohl((uint32_t)entries[i].length);
		if (strncmp(entries[i].name, zone, sizeof entries[i].name) || length > ZONE_DATA_MAX)
			continue;
		out = read_at(fd, length, (off_t)data + ntohl((uint32_t)entries[i].start));
		*len = length;
	}
	free(entries);
	return out;
}

char *read_zone_data(const char *tzdata, const char *zone, size_t *len)
{
	struct tzdata_head h;
	int fd = tzdata && *zone ? open(tzdata, O_RDONLY | O_CLOEXEC) : -1;
	char *out = NULL;
	if (fd < 0)
		return NULL;
	if (pread(fd, &h, sizeof h, 0) == (ssize_t)sizeof h && !strncmp(h.version, "tzdata", 6) && !h.version[11])
		out = find_zone_in(fd, &h, zone, len);
	close(fd);
	return out;
}

/* ---- dark mode, accent, pointer --------------------------------------------------------- */

struct script {
	char *out;
	size_t cap, used;
};

static void add_line(struct script *s, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void add_line(struct script *s, const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	int n = s->used < s->cap ? vsnprintf(s->out + s->used, s->cap - s->used, format, ap) : 0;
	va_end(ap);
	s->used += n > 0 ? (size_t)n : 0;
}

/* What the script did, with the errors of gsettings and dconf, goes to a log in the container, at most two files of
 * 32 KB. */
static void add_log(struct script *w)
{
	add_line(w, "f=/var/tmp/pc-appearance.log\n");
	add_line(w, "[ \"$(wc -c 2>/dev/null <\"$f\" || echo 0)\" -lt 32768 ] || mv -f \"$f\" \"$f.old\"\n");
	add_line(w, ": >>\"$f\" 2>/dev/null && exec >>\"$f\" 2>&1\n");
	add_line(w, "echo \"== $(date)\"\n");
}

/* Every value the script sets is also written to a keyfile (kf), in GVariant text (strings keep their quotes), which
 * add_dconf_check compiles into the person's dconf when gsettings could not reach it. r reads a value the person has
 * from dconf itself: GSettings answers its default when it runs without dconf. Without the dconf command the keyfile
 * is /dev/null. */
static void add_keyfile(struct script *w)
{
	add_line(w, "u=${XDG_CONFIG_HOME:-$HOME/.config}/dconf; kf=/dev/null; v=\n");
	add_line(w, "command -v dconf >/dev/null && mkdir -p \"$u/user.d\" && kf=$u/user.d/50-pc-appearance && : >\"$kf\"\n");
	add_line(w, "r() { { [ -f \"$kf\" ] && dconf read \"/org/gnome/desktop/$1/$2\"; } || "
		    "gsettings get \"org.gnome.desktop.$(echo \"$1\" | tr / .)\" \"$2\"; }\n");
}

/* GTK 3 in a Flatpak asks the settings portal for org.gnome.* only; pc-portal answers org.freedesktop.appearance, so
 * GTK falls back to GSettings with the runtime's schema, whose default is GNOME's lone close button (the container's
 * schema override does not reach it). An app with dconf access (Chrome: GSETTINGS_BACKEND=dconf and the home's
 * ~/.config/dconf) reads the person's dconf, so the layout goes there as a value. Replaced only when it is ours,
 * GNOME's default or not set: gsettings cannot tell a value equal to the default from none. dconf's own command
 * stands in when the container has no schema for it. */
static void add_button_layout(struct script *w)
{
	add_line(w, "l=\"'%s'\"; o=$(r wm/preferences button-layout); echo \"button-layout: ${o:-not set}\"\n", BUTTON_LAYOUT);
	add_line(w, "case \"$o\" in\n"
		    "\"$l\"|\"'appmenu:close'\"|\"\") gsettings set org.gnome.desktop.wm.preferences button-layout \"$l\" || "
		    "dconf write /org/gnome/desktop/wm/preferences/button-layout \"$l\"\n"
		    "printf '[org/gnome/desktop/wm/preferences]\\nbutton-layout=%%s\\n' \"$l\" >>\"$kf\"; v=$l ;;\nesac\n");
}

/* gsettings exits 0 when the value does not land: GLib's memory backend when dconf's GSettings module is missing,
 * or no dconf-service on the session bus. dconf reads the database file itself, without the bus, so the layout is
 * read back and, when it is missing, the database is compiled from the keyfiles: the person's current values
 * (dumped from the user database only, not the distro's defaults) and, later in the folder so they win, ours. A
 * database that cannot be dumped is left as it is; one that does not exist yet is made from ours alone. */
static void add_dconf_check(struct script *w)
{
	add_line(w, "c() { echo \"button-layout did not reach dconf, compiling $u/user\"\n"
		    "echo user-db:user >\"$u/pc-user.profile\"\n"
		    "DCONF_PROFILE=\"$u/pc-user.profile\" dconf dump / >\"$u/user.d/00-dump\" || "
		    "{ rm -f \"$u/user.d/00-dump\"; [ ! -e \"$u/user\" ] || { echo \"dconf dump failed, $u/user kept\"; return; }; }\n"
		    "dconf compile \"$u/user\" \"$u/user.d\" && echo compiled; }\n");
	add_line(w, "[ -f \"$kf\" ] && [ -n \"$v\" ] && "
		    "[ \"$(dconf read /org/gnome/desktop/wm/preferences/button-layout)\" != \"$v\" ] && c\n");
}

/* GTK 4 and libadwaita read color-scheme and accent-color, GTK 3 the theme's name (only Adwaita is swapped: a
 * theme the person chose stays), and GTK on Wayland the cursor size. Without dconf GSettings keeps nothing, and
 * the script changes nothing. The values come checked from merge_settings. */
int build_appearance_script(const struct pc_settings *s, unsigned uid, char *out, size_t cap)
{
	struct script w = { out, cap, 0 };
	const char *accent = find_accent_name(s->accent);
	*out = 0;
	add_log(&w);
	add_line(&w, "b=/run/user/%u/bus; i=0\n", uid);
	add_line(&w, "while [ ! -S \"$b\" ] && [ \"$i\" -lt 50 ]; do sleep 0.1 2>/dev/null || sleep 1; i=$((i+1)); done\n");
	add_keyfile(&w);
	add_button_layout(&w);
	add_line(&w, "printf '[org/gnome/desktop/interface]\\n' >>\"$kf\"\n");
	add_line(&w, "s() { gsettings set org.gnome.desktop.interface \"$@\"; echo \"$1=$2\" >>\"$kf\"; }\n");
	if (s->dark >= 0) {
		add_line(&w, "s color-scheme \"'%s'\"\n", s->dark ? "prefer-dark" : "default");
		add_line(&w, "case \"$(r interface gtk-theme)\" in\n"
			     "\"'Adwaita'\"|\"'Adwaita-dark'\"|\"\") s gtk-theme \"'%s'\" ;;\nesac\n",
			 s->dark ? "Adwaita-dark" : "Adwaita");
	}
	if (accent)
		add_line(&w, "s accent-color \"'%s'\"\n", accent);
	if (s->cursor_size)
		add_line(&w, "s cursor-size %d\n", s->cursor_size);
	if (s->text_scale)
		add_line(&w, "s text-scaling-factor %d.%02d\n", s->text_scale / 100, s->text_scale % 100);
	if (s->clock_24h >= 0)
		add_line(&w, "s clock-format \"'%s'\"\n", s->clock_24h ? "24h" : "12h");
	/* Qt and KDE apps read their animation speed from kdeglobals, which kwriteconfig keeps as it is otherwise. */
	if (s->animations >= 0)
		add_line(&w, "s enable-animations %s\n"
			     "for k in kwriteconfig6 kwriteconfig5; do command -v $k >/dev/null 2>&1 && "
			     "$k --file kdeglobals --group KDE --key AnimationDurationFactor %s && break; done\n",
			 s->animations ? "true" : "false", s->animations ? "1" : "0");
	add_dconf_check(&w);
	add_line(&w, "exit 0\n");
	return w.used < cap ? 1 : 0;
}
