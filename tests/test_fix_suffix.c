/**
 * test_fix_suffix.c - Minunit tests for fix_suffix() and pj_inc_filename()
 *
 * fix_suffix() (src/fileio/fpsuffix.c) returns the suffix of a path's last
 * name and leaves it whole.  pj_inc_filename() (src/fileio/fpincnam.c) bumps
 * the number at the end of a file name and must carry the whole suffix over.
 */

#include "minunit.h"

#include <limits.h>
#include <string.h>

#include "filepath.h"

MU_TEST(fix_suffix_keeps_long_suffix)
{
	char path[PATH_SIZE] = "/pics/frames/clip.longsuffix";
	char* sfix = fix_suffix(path);

	mu_assert_string_eq(".longsuffix", sfix);
	mu_assert_string_eq("/pics/frames/clip.longsuffix", path);
}

MU_TEST(fix_suffix_keeps_short_suffix)
{
	char path[PATH_SIZE] = "c:\\pics\\snap.gif";

	mu_assert_string_eq(".gif", fix_suffix(path));
	mu_assert_string_eq("c:\\pics\\snap.gif", path);
}

MU_TEST(fix_suffix_no_suffix_points_at_terminator)
{
	/* hotkey.c appends ".GIF" at the returned pointer when it is empty */
	char path[PATH_SIZE] = "/pics.dir/snapshot";
	char* sfix = fix_suffix(path);

	mu_assert(*sfix == '\0', "no suffix should give the terminator");
	mu_assert(sfix == path + strlen(path), "pointer should be at the end");
}

MU_TEST(fix_suffix_first_dot_starts_suffix)
{
	char path[PATH_SIZE] = "/x/archive.tar.gz";

	mu_assert_string_eq(".tar.gz", fix_suffix(path));
}

MU_TEST(incremented_name_keeps_long_suffix)
{
	char path[PATH_SIZE] = "/pics/clip07.longsuffix";
	int number = pj_inc_filename(path);

	mu_assert_int_eq(8, number);
	mu_assert_string_eq("/pics/clip08.longsuffix", path);
}

MU_TEST(incremented_name_keeps_four_letter_suffix)
{
	char path[PATH_SIZE] = "shot09.jpeg";

	mu_assert_int_eq(10, pj_inc_filename(path));
	mu_assert_string_eq("shot10.jpeg", path);
}

MU_TEST(incremented_name_adds_two_digits)
{
	char path[PATH_SIZE] = "pic.gif";

	mu_assert_int_eq(1, pj_inc_filename(path));
	mu_assert_string_eq("pic01.gif", path);
}

MU_TEST(incremented_name_without_suffix)
{
	char path[PATH_SIZE] = "dir/frame99";

	mu_assert_int_eq(100, pj_inc_filename(path));
	mu_assert_string_eq("dir/frame100", path);
}

MU_TEST(incremented_name_stays_inside_name)
{
	/* Twelve digits: the number is cut to fit, never written before name */
	char path[PATH_SIZE] = "d/123456789012.gif";

	pj_inc_filename(path);
	mu_assert(strncmp(path, "d/", 2) == 0, "directory must be untouched");
	mu_assert(strstr(path, ".gif") != NULL, "suffix must survive");
}

MU_TEST_SUITE(fix_suffix_suite)
{
	MU_RUN_TEST(fix_suffix_keeps_long_suffix);
	MU_RUN_TEST(fix_suffix_keeps_short_suffix);
	MU_RUN_TEST(fix_suffix_no_suffix_points_at_terminator);
	MU_RUN_TEST(fix_suffix_first_dot_starts_suffix);
	MU_RUN_TEST(incremented_name_keeps_long_suffix);
	MU_RUN_TEST(incremented_name_keeps_four_letter_suffix);
	MU_RUN_TEST(incremented_name_adds_two_digits);
	MU_RUN_TEST(incremented_name_without_suffix);
	MU_RUN_TEST(incremented_name_stays_inside_name);
}

int main(int argc, char* argv[])
{
	(void)argc;
	(void)argv;

	MU_RUN_SUITE(fix_suffix_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
