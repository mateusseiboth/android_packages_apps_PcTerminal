/*
 * The apps of a container: Desktop Entry files in the XDG data folders of its user (the home's
 * ~/.local/share, the rootfs' usr/{local/,}share, Flatpak's exports), their command lines, actions and
 * icon files, and the entries of its XDG config folders that start with the session (autostart/). Every file
 * is read through inroot.h.
 */
#pragma once
#include <limits.h>

#define APP_ARGS_MAX 64
#define APP_ACTIONS_MAX 8

struct app_argv {
	int argc;
	char *argv[APP_ARGS_MAX + 1]; /* point into buf */
	char buf[2048];
};

/* A [Desktop Action <id>] group named in Actions=: a jump list entry. */
struct desktop_action {
	char id[64];
	char name[128];
	char exec[1024];
	char icon[128];
};

struct desktop_app {
	char id[128];
	char name[256];
	char exec[1024];
	char icon[256];
	char categories[512];
	int terminal;
	struct app_argv argv;
	char icon_path[512];     /* inside the container; "" when none */
	const char *icon_format; /* "png", "svg", "xpm" or NULL */
	/* Protocol version 2 ("apps" with "version":2). Lists keep the file's ';' separators. */
	char keywords[512];
	char mime_types[8192];
	char startup_wm_class[128];
	char path[256];     /* Path=: the working folder, "" for the home */
	char file[512];     /* the desktop file, inside the container */
	char flatpak[128];  /* X-Flatpak: the app id of a Flatpak app, "" otherwise */
	char try_exec[256]; /* TryExec: listing skips the app when this program is missing */
	const char *source; /* "user", "system", "flatpak" or "flatpak-user" */
	int no_display;     /* NoDisplay=true: opens files but has no launcher entry */
	int action_count;
	struct desktop_action actions[APP_ACTIONS_MAX];
};

/* Where the files of a container are: its rootfs and, when known, its user's home (Android's storage,
 * mounted on /home/<user> while it runs). Paths inside the container under home are read from home_fd. */
struct app_places {
	int root_fd;
	int home_fd;      /* -1 when unknown */
	const char *home; /* "/home/<user>", or "" */
};

/* Exec split by the Desktop Entry quoting rules, without field codes; -1 when empty or malformed. */
int split_exec(const char *exec, struct app_argv *a);
/* The same words with the field codes kept as they are (%f %F %u %U %i %c %k, inside a word too) and a
 * literal percent sign as %%: the template a client fills with files (DesktopExec in PcWayland). */
int split_exec_template(const char *exec, struct app_argv *a);
/* The [Desktop Entry] group of a shown application (no NoDisplay/Hidden, has Exec); -1 otherwise.
 * locale (may be NULL) picks Name[ll_CC], then Name[ll]. argv and the icon are not filled. */
int parse_desktop_entry(const char *text, const char *locale, struct desktop_app *app);
/* The same, also for NoDisplay=true entries (no_display set); -1 for Hidden, OnlyShowIn of another
 * desktop and entries that are no application. Fills the version 2 fields but file and source. */
int parse_desktop_file(const char *text, const char *locale, struct desktop_app *app);
/* Every shown app sorted by id, with argv and icon filled, in a malloc'd array; the count. */
int list_apps(int root_fd, const char *locale, struct desktop_app **apps);
/* The same over every XDG data folder of places (README, "Launcher entries"); with_hidden keeps the
 * NoDisplay=true apps. An id found first hides the same id further on, whatever its file says. */
int list_apps_in(const struct app_places *places, const char *locale, int with_hidden, struct desktop_app **apps);
/* The XDG Autostart entries of places (README, "Autostart"): the autostart/ folders of XDG_CONFIG_HOME (~/.config),
 * then XDG_CONFIG_DIRS (/etc/xdg). The first file of a name wins, so the user's copy replaces or (Hidden=true,
 * X-GNOME-Autostart-enabled=false) turns off a system one. OnlyShowIn/NotShowIn, TryExec and Terminal=true (no
 * terminal to open) leave entries out. name, exec, argv, path, try_exec, id, file and source are filled; a malloc'd
 * array sorted by id; the count, -1 when out of memory. */
int list_autostart_in(const struct app_places *places, struct desktop_app **apps);
/* Opens an icon file by its path inside the container (.png, .svg, .xpm, at most 4 MiB). */
int open_icon(int root_fd, const char *path, const char **format, int *size);
int open_icon_in(const struct app_places *places, const char *path, const char **format, int *size);
