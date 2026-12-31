/* The base packages' script and the stamp of their list (basepkgs.h, #735). */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>

#include "basepkgs.h"
#include "check.h"

#define SCRIPT_CAP 16384

static const char *build_stamp(const char *distro)
{
	static char stamps[2][BASE_STAMP_MAX];
	static int next;
	char *out = stamps[next++ % 2];
	CHECK(!build_base_stamp(find_base_profile(distro), out, BASE_STAMP_MAX));
	return out;
}

/* One stamp per list: the same family shares it, another family has its own. */
static void stamps_each_package_list(void)
{
	CHECK(strlen(build_stamp("debian")) > 0);
	CHECK_STR(build_stamp("debian"), build_stamp("ubuntu"));
	CHECK(strcmp(build_stamp("debian"), build_stamp("fedora")) != 0);
	CHECK(strcmp(build_stamp("archlinux"), build_stamp("alpine")) != 0);
	char small[4];
	CHECK(build_base_stamp(find_base_profile("debian"), small, sizeof small) != 0);
}

/* base-packages.done of a run with today's list; an empty one (written before the stamp) or another list's is old. */
static void tells_whether_the_recorded_list_is_current(void)
{
	const struct base_profile *p = find_base_profile("debian");
	char text[BASE_STAMP_MAX + 2];
	snprintf(text, sizeof text, "%s\n", build_stamp("debian"));
	CHECK(is_base_stamp_current(p, text));
	CHECK(is_base_stamp_current(p, build_stamp("debian")));
	CHECK(!is_base_stamp_current(p, ""));
	CHECK(!is_base_stamp_current(p, build_stamp("fedora")));
	snprintf(text, sizeof text, "%sx", build_stamp("debian"));
	CHECK(!is_base_stamp_current(p, text));
}

/* The run records the stamp, and installs only what the container lacks: each family asks its own package
 * database, and nothing at all is refreshed or installed when every package is there. */
static void installs_only_missing_packages_and_records_the_stamp(void)
{
	static const struct {
		const char *distro, *check;
	} FAMILIES[] = {
		{ "debian", "dpkg-query" }, { "fedora", "rpm -q --whatprovides" }, { "archlinux", "pacman -T" },
		{ "alpine", "apk info -e" }, { "opensuse", "rpm -q --whatprovides" }, { "voidlinux", "xbps-query" },
	};
	char script[SCRIPT_CAP], done[256];
	for (size_t i = 0; i < sizeof FAMILIES / sizeof *FAMILIES; i++) {
		CHECK(!build_base_script(find_base_profile(FAMILIES[i].distro), 0, script, sizeof script));
		snprintf(done, sizeof done, "echo %s > /" BASE_DONE "\n", build_stamp(FAMILIES[i].distro));
		CHECK(strstr(script, done) != NULL);
		CHECK(strstr(script, FAMILIES[i].check) != NULL);
		CHECK(strstr(script, "[ -z \"$core$optional\" ] ||") != NULL);
	}
	CHECK(!build_base_script(find_base_profile("debian"), 0, script, sizeof script));
	CHECK(strstr(script, "apt-get install -y --no-install-recommends --no-remove -o Dpkg::Options::=--force-confold $core") != NULL);
	CHECK(strstr(script, "pipewire pipewire-pulse wireplumber") != NULL);
}

/* The screen reader (#34): Orca, eSpeak NG and speech-dispatcher under each family's own names, queued behind the
 * base packages on their lock, with a stamp of its own list. A distribution without a profile gets no script. */
static void installs_the_screen_reader_with_each_familys_names(void)
{
	static const struct {
		const char *distro, *name;
	} FAMILIES[] = {
		{ "debian", "speech-dispatcher-espeak-ng" },       { "fedora", "python3-speechd" },
		{ "archlinux", "python-setproctitle" },            { "alpine", "py3-setproctitle" },
		{ "opensuse", "speech-dispatcher-module-espeak" }, { "voidlinux", "python3-setproctitle" },
	};
	char script[SCRIPT_CAP], stamp[BASE_STAMP_MAX], done[256];
	for (size_t i = 0; i < sizeof FAMILIES / sizeof *FAMILIES; i++) {
		const struct base_profile *p = find_base_profile(FAMILIES[i].distro);
		CHECK(!build_screen_reader_script(p, script, sizeof script));
		CHECK(strstr(script, "core=$(missing orca espeak-ng speech-dispatcher)") != NULL);
		CHECK(strstr(script, FAMILIES[i].name) != NULL);
		CHECK(strstr(script, "exec 9>/run/pc-base-packages.lock\n") != NULL);
		CHECK(strstr(script, "exec >/" SCREEN_READER_LOG " 2>&1\n") != NULL);
		CHECK(!build_screen_reader_stamp(p, stamp, sizeof stamp));
		snprintf(done, sizeof done, "echo %s > /" SCREEN_READER_DONE "\n", stamp);
		CHECK(strstr(script, done) != NULL);
		CHECK(strcmp(stamp, build_stamp(FAMILIES[i].distro)) != 0);
		CHECK(is_screen_reader_stamp_current(p, stamp));
		CHECK(!is_screen_reader_stamp_current(p, build_stamp(FAMILIES[i].distro)));
		CHECK(!is_screen_reader_stamp_current(p, ""));
	}
	CHECK(build_screen_reader_script(NULL, script, sizeof script) != 0);
}

int main(void)
{
	RUN(stamps_each_package_list);
	RUN(tells_whether_the_recorded_list_is_current);
	RUN(installs_only_missing_packages_and_records_the_stamp);
	RUN(installs_the_screen_reader_with_each_familys_names);
	return CHECK_DONE();
}
