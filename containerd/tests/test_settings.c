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
	CHECK(strstr(script, "l=\"" LAYOUT "\"\n") != NULL);
	CHECK(strstr(script, "gsettings get org.gnome.desktop.wm.preferences button-layout") != NULL);
	CHECK(strstr(script, "gsettings set org.gnome.desktop.wm.preferences button-layout \"$l\"") != NULL);
	CHECK(strstr(script, "dconf write /org/gnome/desktop/wm/preferences/button-layout \"$l\"") != NULL);
	/* only GNOME's default, ours or nothing is replaced: a layout the person chose stays */
	CHECK(strstr(script, "\"$l\"|\"'appmenu:close'\"|\"\")") != NULL);
	CHECK(strstr(script, "color-scheme") == NULL); /* nothing known: nothing else is set */
}

static void keeps_the_android_settings(void)
{
	static char script[8192];
	struct pc_settings s;
	init_settings(&s);
	s.dark = 1;
	s.cursor_size = 48;
	CHECK(build_appearance_script(&s, 1000, script, sizeof script) == 1);
	CHECK(strstr(script, "s color-scheme 'prefer-dark'\n") != NULL);
	CHECK(strstr(script, "s cursor-size 48\n") != NULL);
	CHECK(strstr(script, "button-layout") != NULL);
	CHECK(build_appearance_script(&s, 1000, script, 64) == 0); /* cut short */
}

int main(void)
{
	RUN(puts_the_button_layout_in_dconf);
	RUN(keeps_the_android_settings);
	return CHECK_DONE();
}
