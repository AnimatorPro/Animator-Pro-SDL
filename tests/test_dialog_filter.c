/**
 * test_dialog_filter.c - Minunit tests for DOS suffix list -> native dialog
 * filter translation (src/pj_sdl/dialog_filter.c).
 */

#include "minunit.h"

#include <string.h>

#include "errcodes.h"
#include "pj_dialog.h"

static char out[64];

static void test_setup(void)
{
	memset(out, 0, sizeof(out));
}

static void test_teardown(void) {}

MU_TEST(suffi_single_suffix_lowercases)
{
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".MSK", out, sizeof(out)));
	mu_assert_string_eq("msk", out);
}

MU_TEST(suffi_list_joins_with_semicolons)
{
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".SET;.FLC", out, sizeof(out)));
	mu_assert_string_eq("set;flc", out);

	/* duplicates are dropped, case-insensitively */
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".POC;.H;.poc", out, sizeof(out)));
	mu_assert_string_eq("poc;h", out);
}

MU_TEST(suffi_flq_wildcard_expands_to_fli_and_flc)
{
	mu_assert_int_eq(Success,
					 pj_dialog_suffi_to_patterns(".FL?;.CEL;.GIF", out, sizeof(out)));
	mu_assert_string_eq("fli;flc;cel;gif", out);

	/* an explicit .FLC after .FL? is not repeated */
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".FLC;.FL?", out, sizeof(out)));
	mu_assert_string_eq("flc;fli", out);
}

MU_TEST(suffi_star_empty_and_null_mean_all_files)
{
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".*", out, sizeof(out)));
	mu_assert_string_eq("*", out);
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns("", out, sizeof(out)));
	mu_assert_string_eq("*", out);
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(NULL, out, sizeof(out)));
	mu_assert_string_eq("*", out);
}

MU_TEST(suffi_other_question_mark_falls_back_to_all_files)
{
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".PI?", out, sizeof(out)));
	mu_assert_string_eq("*", out);
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".CEL;.T?T", out, sizeof(out)));
	mu_assert_string_eq("*", out);
}

MU_TEST(suffi_small_buffer_errors_without_overflow)
{
	char small[8];
	memset(small, 'X', sizeof(small));

	/* "fli;flc;cel" needs 12 bytes; only 4 are offered */
	mu_check(pj_dialog_suffi_to_patterns(".FL?;.CEL", small, 4) < Success);
	mu_assert_int_eq('\0', small[0]);
	for (size_t i = 4; i < sizeof(small); i++) {
		mu_assert_int_eq('X', small[i]);
	}

	/* exact fit succeeds */
	mu_assert_int_eq(Success, pj_dialog_suffi_to_patterns(".MSK", small, 4));
	mu_assert_string_eq("msk", small);

	/* "*" needs 2 bytes */
	mu_check(pj_dialog_suffi_to_patterns(".*", small, 1) < Success);
	mu_check(pj_dialog_suffi_to_patterns(".MSK", small, 0) < Success);
}

MU_TEST(first_suffix_skips_wildcards)
{
	mu_assert_int_eq(Success, pj_dialog_first_suffix(".FL?;.CEL", out, sizeof(out)));
	mu_assert_string_eq(".fli", out);
	mu_assert_int_eq(Success, pj_dialog_first_suffix(".*;.CEL", out, sizeof(out)));
	mu_assert_string_eq(".cel", out);
	mu_assert_int_eq(Success, pj_dialog_first_suffix(".PI?;.GIF", out, sizeof(out)));
	mu_assert_string_eq(".gif", out);
	mu_assert_int_eq(Err_not_found, pj_dialog_first_suffix(".*", out, sizeof(out)));
	mu_assert_int_eq(Err_not_found, pj_dialog_first_suffix(NULL, out, sizeof(out)));
	mu_check(pj_dialog_first_suffix(".MSK", out, 4) < Success);
}

MU_TEST(filter_name_lists_uppercase_suffixes)
{
	mu_assert_int_eq(Success, pj_dialog_filter_name(".MSK", out, sizeof(out)));
	mu_assert_string_eq("MSK files", out);
	mu_assert_int_eq(Success, pj_dialog_filter_name(".SET;.FLC", out, sizeof(out)));
	mu_assert_string_eq("SET/FLC files", out);
	mu_assert_int_eq(Success, pj_dialog_filter_name(".*", out, sizeof(out)));
	mu_assert_string_eq("All files", out);
	mu_check(pj_dialog_filter_name(".MSK", out, 9) < Success);
}

MU_TEST_SUITE(dialog_filter_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);

	MU_RUN_TEST(suffi_single_suffix_lowercases);
	MU_RUN_TEST(suffi_list_joins_with_semicolons);
	MU_RUN_TEST(suffi_flq_wildcard_expands_to_fli_and_flc);
	MU_RUN_TEST(suffi_star_empty_and_null_mean_all_files);
	MU_RUN_TEST(suffi_other_question_mark_falls_back_to_all_files);
	MU_RUN_TEST(suffi_small_buffer_errors_without_overflow);
	MU_RUN_TEST(first_suffix_skips_wildcards);
	MU_RUN_TEST(filter_name_lists_uppercase_suffixes);
}

int main(int argc, char* argv[])
{
	(void)argc;
	(void)argv;
	MU_RUN_SUITE(dialog_filter_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
