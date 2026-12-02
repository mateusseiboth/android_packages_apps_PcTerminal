/*
 * Files the container's init writes inside the container at every start, after pivot_root (root is "")
 * or below a folder in the host tests: the person's account and sudo rule, /etc/hosts, /etc/hostname,
 * /etc/resolv.conf, /run/user/<uid>, and /tmp/.X11-unix without the last run's display :0. The home gets
 * ~/.config/user-dirs.dirs (write_user_dirs) once the home is there.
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
