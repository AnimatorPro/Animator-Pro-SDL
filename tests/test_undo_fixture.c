/* test_undo_fixture.c - the headless fixture boots and round-trips frames. */

#include "minunit.h"

#include "undo_fixture.h"

#include <stdio.h>
#include <string.h>

#include "pj_sdl/pj_sdl.h"

#define NFRAMES 5

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_fixture_cleanup();
}

MU_TEST(fixture_boots_headless_with_temp_flic)
{
	mu_check(undo_fixture_init(NFRAMES) >= 0);
	mu_check(undo_fixture_frame_count() == NFRAMES);
	mu_check(undo_fixture_frame() == 0);
}

MU_TEST(fixture_seek_and_checksum_round_trip)
{
	unsigned long sum, blank;

	mu_check(undo_fixture_init(NFRAMES) >= 0);
	blank = undo_fixture_checksum();

	undo_fixture_seek(2);
	mu_check(undo_fixture_frame() == 2);
	undo_fixture_draw_pattern(3);
	sum = undo_fixture_checksum();
	mu_check(sum != blank);

	undo_fixture_seek(4);
	mu_check(undo_fixture_frame() == 4);
	mu_check(undo_fixture_checksum() != sum);

	undo_fixture_seek(2);
	mu_check(undo_fixture_frame() == 2);
	mu_check(undo_fixture_checksum() == sum);
}

/* The preferences directory, where the $ GlobalVars file is written at
 * program end, is cached on first use: it must outlive each test's own
 * directory, which cleanup deletes. */
MU_TEST(fixture_prefs_dir_outlives_each_test)
{
	char path[1024];
	FILE* f;

	mu_check(undo_fixture_init(NFRAMES) >= 0);
	undo_fixture_cleanup();
	mu_check(undo_fixture_init(NFRAMES) >= 0);

	mu_check(strcmp(pj_sdl_preferences_path(), undo_fixture_dir()) != 0);
	snprintf(path, sizeof(path), "%s/prefs_probe", pj_sdl_preferences_path());
	f = fopen(path, "wb");
	mu_check(f != NULL);
	if (f != NULL) {
		fclose(f);
		remove(path);
	}
}

MU_TEST_SUITE(undo_fixture_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(fixture_boots_headless_with_temp_flic);
	MU_RUN_TEST(fixture_seek_and_checksum_round_trip);
	MU_RUN_TEST(fixture_prefs_dir_outlives_each_test);
}

int main(void)
{
	MU_RUN_SUITE(undo_fixture_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
