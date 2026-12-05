/* test_undo_fixture.c - the headless fixture boots and round-trips frames. */

#include "minunit.h"

#include "undo_fixture.h"
#include "input.h"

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

/* A test whose start was skipped still runs its teardown, which gives
 * back the error-box screen it never took: that must leave the screen
 * alone (it set it to NULL, and the fixture's shutdown then crashed in
 * cleanup_wait_wndo).  This file's shutdown runs after it. */
MU_TEST(teardown_without_its_start_leaves_the_input_screen)
{
	void* screen;

	mu_check(undo_fixture_init(NFRAMES) >= 0);
	screen = icb.input_screen;
	mu_check(screen != NULL);
	undo_fixture_cleanup();
	/* the next test's start never runs; its teardown does */
	undo_fixture_errors_to_stderr(false, NULL);
	mu_check(icb.input_screen == screen);
}

/* Errors to stderr nest: the screen comes back with the outer undo. */
MU_TEST(errors_to_stderr_nests)
{
	void* screen;
	void *outer, *inner;

	mu_check(undo_fixture_init(NFRAMES) >= 0);
	screen = icb.input_screen;
	outer = undo_fixture_errors_to_stderr(true, NULL);
	inner = undo_fixture_errors_to_stderr(true, NULL);
	mu_check(icb.input_screen == NULL);
	undo_fixture_errors_to_stderr(false, inner);
	mu_check(icb.input_screen == NULL);
	undo_fixture_errors_to_stderr(false, outer);
	mu_check(icb.input_screen == screen);
}

MU_TEST_SUITE(undo_fixture_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(fixture_boots_headless_with_temp_flic);
	MU_RUN_TEST(fixture_seek_and_checksum_round_trip);
	MU_RUN_TEST(fixture_prefs_dir_outlives_each_test);
	MU_RUN_TEST(errors_to_stderr_nests);
	MU_RUN_TEST(teardown_without_its_start_leaves_the_input_screen);
}

int main(void)
{
	MU_RUN_SUITE(undo_fixture_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
