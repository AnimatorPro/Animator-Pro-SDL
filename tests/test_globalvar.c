/* test_globalvar.c - where the Poco GlobalVar store keeps its files.
 *
 * Permanent ('$') variables live in aaperm.glv in the preferences directory
 * (VPAINT_PREFS_DIR, the fixture's private directory), temporary ones in
 * "=:aatemp.glv" in the temp directory.  Nothing may land in the working
 * directory or in resource_dir; an aaperm.glv left in resource_dir by an older
 * build is read once, when the preferences copy does not exist yet. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#ifdef _MSC_VER
#include <direct.h>
#define chdir _chdir
#define getcwd _getcwd
#else
#include <unistd.h>
#endif

#include "aaconfig.h"
#include "errcodes.h"
#include "filepath.h"
#include "jfile.h"
#include "jimk.h"
#include "pj_sdl/pj_sdl.h"
#include "pocolib.h"
#include "resource.h"
#include "undo_fixture.h"

#define VALUE_SIZE 1600

static char saved_resource_dir[PATH_SIZE];
static char saved_cwd[PATH_SIZE];
static char work_dir[PATH_SIZE];
static char legacy_dir[PATH_SIZE];
static bool suite_ready;

/* The library's cleanup routine writes the store out and drops it from
 * memory, which is what happens when a Poco program ends. */
static Errcode end_program(void)
{
	Errcode (*dump)(void) = (Errcode (*)(void))po_globalv_lib.cleanup;
	return dump();
}

static Errcode gv_set(const char* name, const char* value)
{
	return po_libglobalv.plGlobalVarSet((char*)name, (char*)value);
}

static Errcode gv_get(const char* name, char* value)
{
	value[0] = '\0';
	return po_libglobalv.plGlobalVarGet((char*)name, value);
}

static void prefs_file(char* buf)
{
	snprintf(buf, PATH_SIZE, "%s%s%s", pj_sdl_preferences_path(), DIR_DELIM_STR, "aaperm.glv");
}

static void temp_file(char* buf)
{
	get_full_path("=:aatemp.glv", buf);
}

static void legacy_file(char* buf)
{
	snprintf(buf, PATH_SIZE, "%s%s%s", legacy_dir, DIR_DELIM_STR, "aaperm.glv");
}

/* Write name/value pairs in the store's on-disk format (NUL-terminated
 * strings, alternating name and value). */
static bool write_glv(const char* path, const char* name, const char* value)
{
	FILE* f = fopen(path, "wb");

	if (f == NULL) {
		return false;
	}
	fwrite(name, 1, strlen(name) + 1, f);
	fwrite(value, 1, strlen(value) + 1, f);
	return fclose(f) == 0;
}

static int count_entries(const char* dir)
{
	char** names = NULL;
	int n = undo_fixture_dir_names(dir, &names);

	if (n > 0) {
		undo_fixture_free_names(names, n);
	}
	return n;
}

static void remove_store_files(void)
{
	char path[PATH_SIZE];

	prefs_file(path);
	pj_delete(path);
	temp_file(path);
	pj_delete(path);
	legacy_file(path);
	pj_delete(path);
}

static void test_setup(void)
{
	end_program();
	remove_store_files();
}

static void test_teardown(void)
{
	end_program();
	remove_store_files();
}

/* Boot the core once: the preferences path is cached on first use, so every
 * test shares the first fixture directory as its preferences directory.  The
 * working directory moves to an empty scratch directory and resource_dir to
 * another, so a file written to either is visible. */
static bool suite_begin(void)
{
	const char* dir;

	if (undo_fixture_init(2) < Success) {
		return false;
	}
	dir = undo_fixture_dir();
	snprintf(work_dir, sizeof(work_dir), "%s%sglv_cwd", dir, DIR_DELIM_STR);
	snprintf(legacy_dir, sizeof(legacy_dir), "%s%sglv_resource", dir, DIR_DELIM_STR);
	if (pj_make_dir(work_dir) < Success || pj_make_dir(legacy_dir) < Success) {
		return false;
	}
	if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL || chdir(work_dir) != 0) {
		return false;
	}
	snprintf(saved_resource_dir, sizeof(saved_resource_dir), "%s", resource_dir);
	snprintf(resource_dir, PATH_SIZE, "%s%s", legacy_dir, DIR_DELIM_STR);
	return true;
}

static void suite_end(void)
{
	snprintf(resource_dir, PATH_SIZE, "%s", saved_resource_dir);
	if (saved_cwd[0] != '\0') {
		chdir(saved_cwd);
	}
	undo_fixture_shutdown();
}

MU_TEST(globalvar_permanent_value_survives_a_simulated_restart)
{
	char value[VALUE_SIZE];

	mu_check(suite_ready);
	mu_assert_int_eq(Success, gv_set("$objpaint.obj", "/models/teapot.obj"));
	mu_assert_int_eq(Success, end_program());

	mu_assert_int_eq(Success, gv_get("$objpaint.obj", value));
	mu_check(strcmp(value, "/models/teapot.obj") == 0);
}

MU_TEST(globalvar_files_are_written_under_the_prefs_dir)
{
	char path[PATH_SIZE];

	mu_check(suite_ready);
	mu_assert_int_eq(Success, gv_set("$perm", "p"));
	mu_assert_int_eq(Success, gv_set("temp", "t"));
	mu_assert_int_eq(Success, end_program());

	prefs_file(path);
	mu_check(pj_exists(path));
	temp_file(path);
	mu_check(pj_exists(path));
	mu_check(strncmp(path, vconfg.temp_path, strlen(vconfg.temp_path)) == 0);

	mu_assert_int_eq(0, count_entries(work_dir));
	mu_assert_int_eq(0, count_entries(legacy_dir));
}

MU_TEST(globalvar_reads_legacy_resource_dir_file_once_as_fallback)
{
	char path[PATH_SIZE];
	char value[VALUE_SIZE];

	mu_check(suite_ready);
	legacy_file(path);
	mu_check(write_glv(path, "$old", "from-resource-dir"));

	/* No preferences copy yet: the legacy file is read. */
	mu_assert_int_eq(Success, gv_get("$old", value));
	mu_check(strcmp(value, "from-resource-dir") == 0);
	mu_assert_int_eq(Success, end_program());

	/* The value now lives in the preferences directory. */
	prefs_file(path);
	mu_check(pj_exists(path));

	/* Later changes to the legacy file are ignored, and it is left alone. */
	legacy_file(path);
	mu_check(write_glv(path, "$old", "changed-later"));
	mu_assert_int_eq(Success, gv_get("$old", value));
	mu_check(strcmp(value, "from-resource-dir") == 0);
	mu_assert_int_eq(Success, end_program());
	mu_check(pj_exists(path));
}

MU_TEST(globalvar_temp_values_do_not_survive_but_permanent_do)
{
	char value[VALUE_SIZE];

	mu_check(suite_ready);
	mu_assert_int_eq(Success, gv_set("$keep", "kept"));
	mu_assert_int_eq(Success, gv_set("scratch", "gone"));
	mu_assert_int_eq(Success, end_program());

	/* Within the session the temporary value is still there. */
	mu_assert_int_eq(Success, gv_get("scratch", value));
	mu_check(strcmp(value, "gone") == 0);
	mu_assert_int_eq(Success, end_program());

	/* A restart starts with an empty temp directory. */
	pj_delete("=:aatemp.glv");

	mu_assert_int_eq(Err_not_found, gv_get("scratch", value));
	mu_assert_int_eq(Success, gv_get("$keep", value));
	mu_check(strcmp(value, "kept") == 0);
}

MU_TEST(globalvar_dump_returns_success_when_nothing_fails)
{
	char value[VALUE_SIZE];

	mu_check(suite_ready);
	mu_assert_int_eq(Success, gv_set("$a", "1"));
	mu_assert_int_eq(Success, gv_set("b", "2"));
	mu_assert_int_eq(Success, po_libglobalv.plGlobalVarFlush());
	mu_assert_int_eq(Success, gv_set("$a", "3"));
	mu_assert_int_eq(Success, end_program());

	/* Unchanged store: loaded, then dumped without writing. */
	mu_assert_int_eq(Success, gv_get("$a", value));
	mu_assert_int_eq(Success, end_program());

	/* Nothing loaded at all. */
	mu_assert_int_eq(Success, end_program());
}

MU_TEST(globalvar_store_compacts_itself_after_the_change_limit)
{
	char path[PATH_SIZE];
	char value[VALUE_SIZE];
	int i;

	mu_check(suite_ready);
	/* Below the limit the store is only in memory until the program ends. */
	for (i = 0; i < 10; i++) {
		mu_assert_int_eq(Success, gv_set("$count", "low"));
	}
	prefs_file(path);
	mu_check(!pj_exists(path));

	/* Past CHANGE_COUNT_LIMIT (50) changes the store dumps and reloads
	 * itself, which writes the files mid-program. */
	for (i = 0; i < 60; i++) {
		snprintf(value, sizeof(value), "%d", i);
		mu_assert_int_eq(Success, gv_set("$count", value));
	}
	mu_check(pj_exists(path));
	mu_assert_int_eq(Success, gv_get("$count", value));
	mu_check(strcmp(value, "59") == 0);
}

MU_TEST(globalvar_temp_file_is_deleted_with_the_session_temp_files)
{
	char want[PATH_SIZE];
	char path[PATH_SIZE];
	char** name;
	bool listed = false;

	mu_check(suite_ready);
	temp_file(want);
	for (name = state_temp_files; *name != NULL; name++) {
		get_full_path(*name, path);
		if (strcmp(path, want) == 0) {
			listed = true;
		}
	}
	mu_check(listed);
}

MU_TEST_SUITE(globalvar_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(globalvar_permanent_value_survives_a_simulated_restart);
	MU_RUN_TEST(globalvar_files_are_written_under_the_prefs_dir);
	MU_RUN_TEST(globalvar_reads_legacy_resource_dir_file_once_as_fallback);
	MU_RUN_TEST(globalvar_temp_values_do_not_survive_but_permanent_do);
	MU_RUN_TEST(globalvar_dump_returns_success_when_nothing_fails);
	MU_RUN_TEST(globalvar_store_compacts_itself_after_the_change_limit);
	MU_RUN_TEST(globalvar_temp_file_is_deleted_with_the_session_temp_files);
}

int main(void)
{
	suite_ready = suite_begin();
	MU_RUN_SUITE(globalvar_suite);
	suite_end();
	MU_REPORT();
	return MU_EXIT_CODE;
}
