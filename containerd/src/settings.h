/*
 * Android's settings the containers follow (README, "Android's settings"): the language, the time zone, dark
 * mode, the accent color, the pointer size, the font size, the 12 or 24 hour clock and animations. The compositor sends them with "settings" (PROTOCOL.md) at login
 * and on every change; the daemon keeps them in <data_root>/<user>/settings.json, applies them to every running
 * container at once and to the others when they start. Everything here needs no machine but the rootfs.
 */
#pragma once
#include <stddef.h>

#include "json.h"

#define SETTINGS_FILE "settings.json"

struct pc_settings {
	char locale[24];    /* "pt_BR": language and territory as glibc names them; "" not known */
	char time_zone[64]; /* "America/Cuiaba"; "" not known */
	int dark;           /* -1 not known, 0 light, 1 dark */
	char accent[8];     /* "#rrggbb", Android's accent (Monet's system_accent1_500); "" not known */
	int cursor_size;    /* the pointer's size in px at scale 1; 0 not known */
	int text_scale;     /* Android's font size in percent (fontScale 1.15 is 115); 0 not known */
	int clock_24h;      /* -1 not known, 0 12-hour, 1 24-hour */
	int animations;     /* -1 not known, 0 off (Remove animations, or animator scale 0), 1 on */
};

void init_settings(struct pc_settings *s);
/* Takes the members j has over s; -1 (s may be half changed) when one is not valid. */
int merge_settings(struct pc_settings *s, const struct json *j);
/* A missing or broken file leaves s as init_settings made it. */
void read_settings(const char *path, struct pc_settings *s);
int save_settings(const char *path, const struct pc_settings *s);

/* The GNOME accent-color ("blue", "slate"...) nearest to "#rrggbb"; NULL when hex is not a color. */
const char *find_accent_name(const char *hex);

/* Whether the container's libc has "<locale>.UTF-8": musl takes any; glibc's langpack folder or its archive. */
int has_locale(int root, const char *locale);
/* Whether glibc's sources for it are there (localedef can make it). */
int has_locale_source(int root, const char *locale);
/* LANG for the container: "<locale>.UTF-8" when it has the locale, else "C.UTF-8". */
void build_lang(int root, const struct pc_settings *s, char *out, size_t cap);

/* The TZif data of zone from Android's tzdata file (bionic's format); malloc'd, NULL when missing. */
char *read_zone_data(const char *tzdata, const char *zone, size_t *len);

/* The shell script (run as the container's user) that puts dark mode, the accent, the pointer size, the text scale,
 * the clock format and animations in GSettings (and animations in KDE's kdeglobals), and the window buttons in
 * dconf for Flatpak apps; 0 when it did not fit in cap. */
int build_appearance_script(const struct pc_settings *s, unsigned uid, char *out, size_t cap);
