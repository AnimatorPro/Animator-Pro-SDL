/**
 * test_script_fnsplit.c - Animator's script fnsplit against standalone Poco's
 *
 * Animator's fnsplit binding (po_libdos, src/pocodos.c) and standalone Poco's
 * (poco_path_legacy_bindings, poco/src/path_operations.c) are both called on
 * the same paths.  They must fill the same DOS-sized buffers with the same
 * text and give the same result.  Animator reports errors with its own
 * Errcode values, so a failure is compared by meaning: each Poco code must
 * come back as the Animator code of the same name.
 */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "errcodes.h"
#include "filepath.h"
#include "pocolib.h"

/* Poco's standalone fnsplit/fnmerge table; private to poco/src. */
extern const Lib_proto poco_path_legacy_bindings[2];

/* main.c's command-line script name; the Poco bindings reference it. */
char* cl_poco_name;

typedef int (*FnsplitFunc)(char* path, char* device, char* dir, char* file, char* suffix);

#define GUARD 0x5A
#define GUARD_SIZE 8

typedef struct SplitBufs {
	char dev[3];
	char dev_guard[GUARD_SIZE];
	char dir[67];
	char dir_guard[GUARD_SIZE];
	char file[9];
	char file_guard[GUARD_SIZE];
	char suff[5];
	char suff_guard[GUARD_SIZE];
} SplitBufs;

typedef struct SplitResult {
	SplitBufs bufs;
	int result;
} SplitResult;

/* Poco's standalone Errcode values (poco/src/poco_errcodes.h). */
static Errcode animator_code_for(int poco_code)
{
	switch (poco_code) {
	case 0:
		return Success;
	case -2:
		return Err_null_ref;
	case -4:
		return Err_buf_too_small;
	case -102:
		return Err_no_device;
	case -143:
		return Err_dir_too_long;
	default:
		return 1; /* no Animator code: never matches */
	}
}

static void reset(SplitBufs* bufs)
{
	memset(bufs, GUARD, sizeof(*bufs));
	strcpy(bufs->dev, "u");
	strcpy(bufs->dir, "unset");
	strcpy(bufs->file, "unset");
	strcpy(bufs->suff, "u");
}

static int guards_ok(const SplitBufs* bufs)
{
	const char* guards[] = {bufs->dev_guard, bufs->dir_guard, bufs->file_guard,
							bufs->suff_guard};
	size_t g;
	int i;

	for (g = 0; g < sizeof(guards) / sizeof(guards[0]); ++g) {
		for (i = 0; i < GUARD_SIZE; ++i) {
			if (guards[g][i] != GUARD) {
				return 0;
			}
		}
	}
	return 1;
}

static void run(FnsplitFunc split, const char* path, SplitResult* out)
{
	static char path_copy[PATH_SIZE + 16];

	snprintf(path_copy, sizeof(path_copy), "%s", path);
	reset(&out->bufs);
	out->result = split(path_copy, out->bufs.dev, out->bufs.dir, out->bufs.file, out->bufs.suff);
}

static FnsplitFunc standalone_fnsplit(void)
{
	return (FnsplitFunc)poco_path_legacy_bindings[0].func;
}

static FnsplitFunc animator_fnsplit(void)
{
	return (FnsplitFunc)po_libdos.plfnsplit;
}

/* Returns NULL when the two agree, else a description of the difference. */
static const char* compare(const char* path)
{
	static char why[256];
	SplitResult standalone;
	SplitResult animator;

	run(standalone_fnsplit(), path, &standalone);
	run(animator_fnsplit(), path, &animator);

	if (!guards_ok(&animator.bufs)) {
		snprintf(why, sizeof(why), "%s: Animator wrote past a buffer", path);
		return why;
	}
	if (animator.result != animator_code_for(standalone.result)) {
		snprintf(why, sizeof(why), "%s: Animator result %d, standalone %d", path,
				 animator.result, standalone.result);
		return why;
	}
	if (strcmp(animator.bufs.dev, standalone.bufs.dev) != 0 ||
		strcmp(animator.bufs.dir, standalone.bufs.dir) != 0 ||
		strcmp(animator.bufs.file, standalone.bufs.file) != 0 ||
		strcmp(animator.bufs.suff, standalone.bufs.suff) != 0) {
		snprintf(why, sizeof(why), "%s: Animator [%s|%s|%s|%s], standalone [%s|%s|%s|%s]", path,
				 animator.bufs.dev, animator.bufs.dir, animator.bufs.file, animator.bufs.suff,
				 standalone.bufs.dev, standalone.bufs.dir, standalone.bufs.file,
				 standalone.bufs.suff);
		return why;
	}
	return NULL;
}

static void make_folder_path(char* path, size_t size, int folder_len, const char* name)
{
	int i;

	/* folder_len counts both slashes */
	path[0] = '/';
	for (i = 1; i < folder_len - 1; ++i) {
		path[i] = 'f';
	}
	path[folder_len - 1] = '/';
	snprintf(path + folder_len, size - (size_t)folder_len, "%s", name);
}

static void test_setup(void)
{
}

static void test_teardown(void)
{
}

MU_TEST(standalone_binding_is_fnsplit)
{
	mu_check(strstr(poco_path_legacy_bindings[0].proto, "fnsplit(") != NULL);
}

MU_TEST(animator_fnsplit_matches_standalone_poco)
{
	static const char* paths[] = {
		"/usr/local/bin/foo.txt",
		"bar.gif",
		"bar.baz.txt",
		"/shows/bar.baz.txt",
		"C:\\ANI\\DUCKY.FLI",
		"c:relative.poc",
		"/shows/background_image.jpeg",
		"/shows/.hidden",
		"/shows/noext",
		"/shows/",
		"name.",
		"9:bad.poc",
		"",
	};
	char path[PATH_SIZE];
	const char* why;
	size_t i;
	int folder_lens[] = {66, 67, 100};

	for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
		why = compare(paths[i]);
		mu_assert(why == NULL, why);
	}
	for (i = 0; i < sizeof(folder_lens) / sizeof(folder_lens[0]); ++i) {
		make_folder_path(path, sizeof(path), folder_lens[i], "bar.baz.txt");
		why = compare(path);
		mu_assert(why == NULL, why);
	}

	/* a path too long for PATH_SIZE */
	{
		static char too_long[PATH_SIZE + 8];
		memset(too_long, 'a', sizeof(too_long) - 1);
		too_long[sizeof(too_long) - 1] = '\0';
		why = compare(too_long);
		mu_assert(why == NULL, why);
	}
}

MU_TEST(animator_fnsplit_known_outputs)
{
	SplitResult r;
	char path[PATH_SIZE];

	run(animator_fnsplit(), "/shows/bar.baz.txt", &r);
	mu_assert_int_eq(Success, r.result);
	mu_assert_string_eq("/shows/", r.bufs.dir);
	mu_assert_string_eq("bar", r.bufs.file);
	mu_assert_string_eq(".baz", r.bufs.suff);

	make_folder_path(path, sizeof(path), 100, "bar.baz.txt");
	run(animator_fnsplit(), path, &r);
	mu_assert_int_eq(Err_buf_too_small, r.result);
	mu_assert_string_eq("unset", r.bufs.dir);
	mu_check(guards_ok(&r.bufs));
}

MU_TEST_SUITE(script_fnsplit_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);

	MU_RUN_TEST(standalone_binding_is_fnsplit);
	MU_RUN_TEST(animator_fnsplit_matches_standalone_poco);
	MU_RUN_TEST(animator_fnsplit_known_outputs);
}

int main(int argc, char* argv[])
{
	(void)argc;
	(void)argv;

	MU_RUN_SUITE(script_fnsplit_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
