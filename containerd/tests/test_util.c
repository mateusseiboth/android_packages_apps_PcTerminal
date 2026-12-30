/* File helpers of util.c that need a real folder (here below a temporary one). */
#define _GNU_SOURCE
#include <fcntl.h>
#include <grp.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "util.h"

static char root[64];

static gid_t find_other_group(void)
{
	gid_t groups[64];
	int n = getgroups(64, groups);
	for (int i = 0; i < n; i++)
		if (groups[i] != getgid())
			return groups[i];
	return getgid();
}

static gid_t read_gid(const char *rel)
{
	char path[256];
	struct stat st;
	snprintf(path, sizeof path, "%s/%s", root, rel);
	return lstat(path, &st) ? (gid_t)-1 : st.st_gid;
}

/* #735: parts of /var/lib/flatpak-user owned by root made the user's flatpak fail with "Permission denied". The
 * walk gives every entry to the user, links themselves and not what they point at, and leaves alone what already
 * is the user's. */
static void gives_a_tree_to_its_owner(void)
{
	char cmd[512];
	gid_t other = find_other_group();
	if (other == getgid()) {
		printf("skip gives_a_tree_to_its_owner: no second group to give\n");
		return;
	}
	snprintf(root, sizeof root, "/tmp/pcutil-XXXXXX");
	CHECK(mkdtemp(root) != NULL);
	snprintf(cmd, sizeof cmd,
		 "cd %s && mkdir -p tree/repo/tmp/cache/summaries && touch tree/repo/tmp/cache/summaries/flathub.idx outside && "
		 "ln -s ../outside tree/link",
		 root);
	CHECK(!system(cmd));
	int dir = open(root, O_PATH | O_DIRECTORY | O_CLOEXEC);
	CHECK(chown_tree_at(dir, "tree", getuid(), other) == 7);
	const char *mine[] = { "tree", "tree/repo", "tree/repo/tmp/cache", "tree/repo/tmp/cache/summaries/flathub.idx", "tree/link" };
	for (size_t i = 0; i < sizeof mine / sizeof *mine; i++)
		CHECK(read_gid(mine[i]) == other);
	CHECK(read_gid("outside") == getgid()); /* the link was not followed */
	CHECK(chown_tree_at(dir, "tree", getuid(), other) == 0); /* already right: nothing changes */
	CHECK(chown_tree_at(dir, "missing", getuid(), other) == 0);
	close(dir);
	snprintf(cmd, sizeof cmd, "rm -rf %s", root);
	CHECK(!system(cmd));
}

/* An entry it may not give away fails the walk, which still goes on with the rest. */
static void reports_what_it_could_not_give(void)
{
	char cmd[512];
	if (!getuid())
		return;
	snprintf(root, sizeof root, "/tmp/pcutil-XXXXXX");
	CHECK(mkdtemp(root) != NULL);
	snprintf(cmd, sizeof cmd, "mkdir -p %s/tree/sub", root);
	CHECK(!system(cmd));
	int dir = open(root, O_PATH | O_DIRECTORY | O_CLOEXEC);
	CHECK(chown_tree_at(dir, "tree", 0, 0) == -1);
	close(dir);
	snprintf(cmd, sizeof cmd, "rm -rf %s", root);
	CHECK(!system(cmd));
}

int main(void)
{
	RUN(gives_a_tree_to_its_owner);
	RUN(reports_what_it_could_not_give);
	return CHECK_DONE();
}
