/*
 * Files the container's init writes inside the container at every start, after pivot_root (root is "")
 * or below a folder in the host tests: the person's account, sudo rule and polkit rule for Flatpak, /etc/hosts, /etc/hostname,
 * /etc/resolv.conf, /run/user/<uid>, and /tmp/.X11-unix without the last run's display :0. The home gets
 * ~/.config/user-dirs.dirs (write_user_dirs) and the window buttons of GTK apps (write_button_layout) once the
 * home is there.
 */
#pragma once

struct container_files {
	const char *root;   /* "" inside the container */
	const char *name;   /* host name */
	const char *user;
	const char *resolv; /* text, or NULL to leave resolv.conf as it is */
};

/* -1 when the account files could not be written; the rest is best effort. */
int write_container_files(const struct container_files *f);

/* ~/.config/user-dirs.dirs pointing the XDG folders at Android's (Download, Movies...), unless it exists. */
void write_user_dirs(const struct container_files *f);

/* An own home (README, "Own home") that is still empty gets a copy of /etc/skel (.bashrc, .profile), made as the
 * container's user: the folder starts as a distro's useful home, and one the person filled is left alone. */
void seed_home(const struct container_files *f);

/* GTK apps get minimize, maximize and close in their title bars (appmenu:minimize,maximize,close): the
 * settings.ini of GTK 3 and 4 in the home, and the GSettings default when the GNOME schema is installed. What the
 * person already set is kept. */
void write_button_layout(const struct container_files *f);
