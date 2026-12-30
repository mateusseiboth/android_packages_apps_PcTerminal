/* The GSettings script of Android's settings (README, "Android's settings"). */
#include "check.h"
#include "settings.h"

#define LAYOUT "'appmenu:minimize,maximize,close'"

/* Flatpak apps with dconf access (Chrome) read the person's dconf, not the container's schema default: the layout
 * goes there as a value, even before Android sent any setting. */
static void puts_the_button_layout_in_dconf(void)
{
	static char script[8192];
	struct pc_settings s;
	init_settings(&s);
	CHECK(build_appearance_script(&s, 1000, script, sizeof script) == 1);
	CHECK(strstr(script, "b=/run/user/1000/bus") != NULL);
	CHECK(strstr(script, "l=\"" LAYOUT "\"; o=$(r wm/preferences button-layout)") != NULL);
	CHECK(strstr(script, "gsettings get \"org.gnome.desktop.$(echo \"$1\" | tr / .)\" \"$2\"") != NULL);
	CHECK(strstr(script, "gsettings set org.gnome.desktop.wm.preferences button-layout \"$l\"") != NULL);
	CHECK(strstr(script, "dconf write /org/gnome/desktop/wm/preferences/button-layout \"$l\"") != NULL);
	/* only GNOME's default, ours or nothing is replaced: a layout the person chose stays */
	CHECK(strstr(script, "\"$l\"|\"'appmenu:close'\"|\"\")") != NULL);
	CHECK(strstr(script, "color-scheme") == NULL); /* nothing known: nothing else is set */
}

/* What the script did goes to a small log in the container, as gsettings and dconf print their errors there. */
static void logs_to_var_tmp(void)
{
	static char script[8192];
	struct pc_settings s;
	init_settings(&s);
	CHECK(build_appearance_script(&s, 1000, script, sizeof script) == 1);
	CHECK(strstr(script, "f=/var/tmp/pc-appearance.log\n") != NULL);
	CHECK(strstr(script, "-lt 32768 ] || mv -f \"$f\" \"$f.old\"") != NULL); /* kept small */
	CHECK(strstr(script, ": >>\"$f\" 2>/dev/null && exec >>\"$f\" 2>&1\n") != NULL);
	CHECK(strstr(script, "gsettings set org.gnome.desktop.interface \"$@\"; ") != NULL); /* errors not dropped */
}

/* gsettings exits 0 when the value does not land (GLib's memory backend, no dconf-service on the bus): the script
 * reads it back with dconf and, when it is missing, compiles the person's dconf without the bus. */
static void compiles_dconf_when_the_value_does_not_land(void)
{
	static char script[8192];
	struct pc_settings s;
	init_settings(&s);
	s.dark = 1;
	s.cursor_size = 48;
	CHECK(build_appearance_script(&s, 1000, script, sizeof script) == 1);
	/* every value the script sets also goes to a keyfile, so a compiled database has them all */
	CHECK(strstr(script, "kf=$u/user.d/50-pc-appearance") != NULL);
	CHECK(strstr(script, "printf '[org/gnome/desktop/wm/preferences]\\nbutton-layout=%s\\n' \"$l\" >>\"$kf\"") != NULL);
	CHECK(strstr(script, "printf '[org/gnome/desktop/interface]\\n' >>\"$kf\"\n") != NULL);
	CHECK(strstr(script, "echo \"$1=$2\" >>\"$kf\"") != NULL);
	/* the person's own values are read from dconf, so a theme or layout they chose stays */
	CHECK(strstr(script, "dconf read \"/org/gnome/desktop/$1/$2\"") != NULL);
	CHECK(strstr(script, "\"'Adwaita'\"|\"'Adwaita-dark'\"|\"\") s gtk-theme \"'Adwaita-dark'\"") != NULL);
	/* checked only when the layout was written and dconf is there */
	CHECK(strstr(script, "[ -f \"$kf\" ] && [ -n \"$v\" ] && "
			     "[ \"$(dconf read /org/gnome/desktop/wm/preferences/button-layout)\" != \"$v\" ] && c\n") != NULL);
	/* the person's database is kept: dumped first (only the user database), compiled over only when readable */
	CHECK(strstr(script, "echo user-db:user >\"$u/pc-user.profile\"") != NULL);
	CHECK(strstr(script, "DCONF_PROFILE=\"$u/pc-user.profile\" dconf dump / >\"$u/user.d/00-dump\"") != NULL);
	CHECK(strstr(script, "[ ! -e \"$u/user\" ] || { echo") != NULL);
	CHECK(strstr(script, "dconf compile \"$u/user\" \"$u/user.d\"") != NULL);
	CHECK(strstr(script, "&& c\n") < strstr(script, "exit 0\n"));
}

static void keeps_the_android_settings(void)
{
	static char script[8192];
	struct pc_settings s;
	init_settings(&s);
	s.dark = 1;
	s.cursor_size = 48;
	CHECK(build_appearance_script(&s, 1000, script, sizeof script) == 1);
	CHECK(strstr(script, "s color-scheme \"'prefer-dark'\"\n") != NULL);
	CHECK(strstr(script, "s cursor-size 48\n") != NULL);
	CHECK(strstr(script, "button-layout") != NULL);
	CHECK(build_appearance_script(&s, 1000, script, 64) == 0); /* cut short */
}

int main(void)
{
	RUN(puts_the_button_layout_in_dconf);
	RUN(keeps_the_android_settings);
	RUN(logs_to_var_tmp);
	RUN(compiles_dconf_when_the_value_does_not_land);
	return CHECK_DONE();
}
