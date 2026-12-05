/**
 * test_trash.c - Minunit tests for pj_trash_file (src/pj_sdl).
 *
 * The files are made in a fresh temporary folder and moved to the real
 * system Trash (macOS) or to a freedesktop trash under a temporary
 * XDG_DATA_HOME (Linux).  Whatever lands in the Trash is removed again.
 */

#if !defined(_WIN32) && !defined(__APPLE__)
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "errcodes.h"
#include "pj_sdl.h"

#include "minunit.h"

static char tmp_dir[1024];

static void test_setup(void)
{
	const char* base = getenv("TMPDIR");
	if (base == NULL || base[0] == '\0') {
		base = "/tmp";
	}
	snprintf(tmp_dir, sizeof(tmp_dir), "%s/pj_trash_test_XXXXXX", base);
	if (mkdtemp(tmp_dir) == NULL) {
		tmp_dir[0] = '\0';
		return;
	}

#if !defined(__APPLE__)
	/* Keep the user's own trash out of it: the freedesktop trash goes in
	 * the temporary folder, on the same filesystem as the test files. */
	char xdg[1100];
	snprintf(xdg, sizeof(xdg), "%s/xdg", tmp_dir);
	mkdir(xdg, 0700);
	setenv("XDG_DATA_HOME", xdg, 1);
#endif
}

static void test_teardown(void)
{
	if (tmp_dir[0] != '\0') {
		char cmd[1200];
		snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp_dir);
		if (system(cmd) != 0) {
			fprintf(stderr, "could not remove %s\n", tmp_dir);
		}
	}
}

static int make_file(const char* path)
{
	FILE* f = fopen(path, "wb");
	if (f == NULL) {
		return 0;
	}
	fputs("trash me\n", f);
	return fclose(f) == 0;
}

static int exists(const char* path)
{
	struct stat st;
	return lstat(path, &st) == 0;
}

static const char* base_name(const char* path)
{
	const char* slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

/* The Trash may rename on a clash ("name 2.ext"), so only the start of the
 * name is compared. */
static int name_starts_like(const char* trashed, const char* stem)
{
	return strncmp(base_name(trashed), stem, strlen(stem)) == 0;
}

#if !defined(__APPLE__)
static int info_file_has(const char* trashed, const char* needle)
{
	char info[2048];
	/* <trash>/files/<name> -> <trash>/info/<name>.trashinfo */
	const char* files = strstr(trashed, "/files/");
	if (files == NULL) {
		return 0;
	}
	snprintf(info, sizeof(info), "%.*s/info/%s.trashinfo", (int)(files - trashed), trashed,
			 files + 7);
	FILE* f = fopen(info, "rb");
	if (f == NULL) {
		return 0;
	}
	char buf[4096];
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	return strstr(buf, "[Trash Info]\n") == buf && strstr(buf, needle) != NULL
		   && strstr(buf, "\nDeletionDate=") != NULL;
}
#endif

static void remove_trashed(const char* trashed)
{
	if (trashed[0] != '\0') {
		unlink(trashed);
	}
}

MU_TEST(trash_moves_file_out_of_its_folder)
{
	mu_check(tmp_dir[0] != '\0');

	char path[1200];
	snprintf(path, sizeof(path), "%s/pj_trash_test.flc", tmp_dir);
	mu_check(make_file(path));

	char trashed[2048];
	Errcode err = pj_trash_file_to(path, trashed, sizeof(trashed));
	/* Check everything before cleaning up, and clean up before asserting,
	 * so a failure does not leave test files in the user's Trash. */
	int gone	   = !exists(path);
	int arrived	   = trashed[0] != '\0' && exists(trashed);
	int named_like = name_starts_like(trashed, "pj_trash_test");
#if !defined(__APPLE__)
	int has_info = info_file_has(trashed, "/pj_trash_test.flc\n");
#else
	int has_info = 1;
#endif
	remove_trashed(trashed);

	mu_assert_int_eq(Success, err);
	mu_check(gone);
	mu_check(arrived);
	mu_check(named_like);
	mu_check(has_info);

#if !defined(__APPLE__)
	/* The plain entry point does the same (only where the trash is the
	 * temporary one, as it cannot say where the file went). */
	mu_check(make_file(path));
	mu_assert_int_eq(Success, pj_trash_file(path));
	mu_check(!exists(path));
#endif
}

MU_TEST(trash_of_missing_file_fails_cleanly)
{
	mu_check(tmp_dir[0] != '\0');

	char path[1200];
	snprintf(path, sizeof(path), "%s/not_here.flc", tmp_dir);

	char trashed[2048] = "unchanged";
	mu_assert_int_eq(Err_no_file, pj_trash_file_to(path, trashed, sizeof(trashed)));
	mu_check(trashed[0] == '\0');
	mu_assert_int_eq(Err_no_file, pj_trash_file(path));
	mu_assert_int_eq(Err_no_file, pj_trash_file(""));
	mu_assert_int_eq(Err_no_file, pj_trash_file(NULL));

	/* Not to be confused with "no trash here". */
	mu_check(Err_no_trash != Err_no_file);
}

MU_TEST(trash_handles_utf8_names)
{
	mu_check(tmp_dir[0] != '\0');

	/* "héllo wörld ✓ ファイル.flc" */
	const char* name = "h\xC3\xA9llo w\xC3\xB6rld \xE2\x9C\x93 \xE3\x83\x95\xE3\x82\xA1\xE3\x82\xA4"
					   "\xE3\x83\xAB.flc";
	char path[1200];
	snprintf(path, sizeof(path), "%s/%s", tmp_dir, name);
	mu_check(make_file(path));

	char trashed[2048];
	Errcode err	   = pj_trash_file_to(path, trashed, sizeof(trashed));
	int gone	   = !exists(path);
	int arrived	   = trashed[0] != '\0' && exists(trashed);
	int named_like = name_starts_like(trashed, "h\xC3\xA9llo w\xC3\xB6rld");
#if !defined(__APPLE__)
	/* Path= is percent-encoded UTF-8. */
	int has_info = info_file_has(trashed, "/h%C3%A9llo%20w%C3%B6rld%20%E2%9C%93%20%E3%83%95");
#else
	int has_info = 1;
#endif
	remove_trashed(trashed);

	mu_assert_int_eq(Success, err);
	mu_check(gone);
	mu_check(arrived);
	mu_check(named_like);
	mu_check(has_info);
}

#if !defined(__APPLE__)
MU_TEST(trash_gives_duplicates_unique_names)
{
	char path[1200];
	snprintf(path, sizeof(path), "%s/twice.flc", tmp_dir);

	char first[2048];
	char second[2048];
	mu_check(make_file(path));
	mu_assert_int_eq(Success, pj_trash_file_to(path, first, sizeof(first)));
	mu_check(make_file(path));
	mu_assert_int_eq(Success, pj_trash_file_to(path, second, sizeof(second)));
	mu_check(strcmp(first, second) != 0);
	mu_check(exists(first));
	mu_check(exists(second));
	mu_check(strcmp(base_name(second), "twice.2.flc") == 0);
	mu_check(info_file_has(second, "/twice.flc\n"));
}
#endif

MU_TEST_SUITE(trash_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);

	MU_RUN_TEST(trash_moves_file_out_of_its_folder);
	MU_RUN_TEST(trash_of_missing_file_fails_cleanly);
	MU_RUN_TEST(trash_handles_utf8_names);
#if !defined(__APPLE__)
	MU_RUN_TEST(trash_gives_duplicates_unique_names);
#endif
}

int main(int argc, char* argv[])
{
	(void)argc;
	(void)argv;

	MU_RUN_SUITE(trash_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
