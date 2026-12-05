/* test_shelf_recents.c - flic and cel loads and saves fill the Media Shelf's
 * recent list.
 *
 * The undo fixture's temp path is its per-test directory, and files there
 * are temp files the recents leave out, so the user's files go in a
 * directory of their own.  The store file is in the fixture's preferences
 * directory.
 */

#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#include <direct.h>
#define getcwd _getcwd
#define chdir _chdir
#else
#include <unistd.h>
#endif

#include "errcodes.h"
#include "flicel.h"
#include "inks.h"
#include "jfile.h"
#include "jimk.h"
#include "rcel.h"
#include "shelf_store.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#ifdef SHELF_RECENTS_POCO
#include "qpoco.h"
#endif

#define NFRAMES 3

extern Errcode save_fli(char* name);
extern Errcode sv_fli(char* name);

static void* quiet_token;
static char user_dir[PATH_SIZE];
static Shelf_store* st;

/* A sibling of the fixture's directory, so outside the temp path. */
static void make_user_dir(void)
{
	snprintf(user_dir, sizeof(user_dir), "%s_user", undo_fixture_dir());
	if (pj_make_dir(user_dir) < Success) {
		user_dir[0] = '\0';
	}
}

/* <user_dir>/name in a static buffer. */
static char* user_file(const char* name)
{
	static char path[2][PATH_SIZE];
	static int which;

	which ^= 1;
	snprintf(path[which], PATH_SIZE, "%s/%s", user_dir, name);
	return path[which];
}

static void test_setup(void)
{
	st = calloc(1, sizeof(*st));
	undo_fixture_init(NFRAMES);
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	if (vl.ink == NULL) {
		attatch_inks();
	}
	undo_init();
	make_user_dir();
	pj_delete(shelf_store_path());
}

static void test_teardown(void)
{
	static const char* names[] = {"a.flc", "b.flc", "c.cel", "p.flc", "missing.flc"};
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		pj_delete(user_file(names[i]));
	}
#ifdef _MSC_VER
	_rmdir(user_dir);
#else
	rmdir(user_dir);
#endif
	pj_delete(shelf_store_path());
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	free_the_cel();
	undo_cleanup();
	undo_fixture_cleanup();
	free(st);
	st = NULL;
}

/* The recents as the store file holds them now. */
static int recents(void)
{
	shelf_store_clear(st);
	if (shelf_store_load(st, NULL) < Success) {
		return -1;
	}
	return st->recent_count;
}

/* A small cel made from a ramcel, as Cel > Get would. */
static int make_cel(void)
{
	Rcel* rc = NULL;
	int x, y;

	if (valloc_ramcel(&rc, 12, 9) < 0) {
		return 0;
	}
	pj_cmap_copy(vb.pencel->cmap, rc->cmap);
	for (y = 0; y < 9; y++) {
		for (x = 0; x < 12; x++) {
			pj_put_dot(rc, (Pixel)(40 + ((x + y) & 3)), x, y);
		}
	}
	free_the_cel();
	if (make1_flicel(cel_name, cel_fli_name, &thecel, rc) < 0) {
		return 0;
	}
	return thecel != NULL;
}

MU_TEST(loading_a_flic_records_it)
{
	char* path = user_file("a.flc");

	mu_check(user_dir[0] != '\0');
	/* sv_fli writes the file without recording it. */
	mu_check(sv_fli(path) >= Success);
	mu_check(recents() == 0);

	mu_check(resize_load_fli(path) >= Success);
	mu_check(recents() == 1);
	mu_check(strcmp(st->recent[0], path) == 0);
}

MU_TEST(saving_a_flic_records_it)
{
	char* a = user_file("a.flc");
	char* b = user_file("b.flc");

	mu_check(save_fli(a) >= Success);
	mu_check(save_fli(b) >= Success);
	mu_check(recents() == 2);
	mu_check(strcmp(st->recent[0], b) == 0);
	mu_check(strcmp(st->recent[1], a) == 0);
}

MU_TEST(saving_a_cel_records_it)
{
	char* path = user_file("c.cel");

	mu_check(make_cel());
	mu_check(save_the_cel(path) >= Success);
	mu_check(recents() == 1);
	mu_check(strcmp(st->recent[0], path) == 0);

	/* Loading it again moves it to the top without a second entry. */
	mu_check(save_fli(user_file("a.flc")) >= Success);
	mu_check(load_the_cel(path) >= Success);
	mu_check(recents() == 2);
	mu_check(strcmp(st->recent[0], path) == 0);
}

MU_TEST(poco_saveflic_records_it)
{
#ifdef SHELF_RECENTS_POCO
	char script[PATH_SIZE];
	char text[2 * PATH_SIZE];
	char* path = user_file("p.flc");
	FILE* f;

	snprintf(script, sizeof(script), "%s/save.poc", undo_fixture_dir());
	snprintf(text, sizeof(text),
			 "void main(void)\n"
			 "{\n"
			 "if (SaveFlic(\"%s\") < 0) exit(-1);\n"
			 "}\n",
			 path);
	f = fopen(script, "w");
	mu_check(f != NULL);
	fputs(text, f);
	fclose(f);
	mu_check(qrun_pocofile(script, false) >= Success);
	mu_check(recents() == 1);
	mu_check(strcmp(st->recent[0], path) == 0);
#endif
}

MU_TEST(failed_load_records_nothing)
{
	char* path = user_file("missing.flc");

	mu_check(resize_load_fli(path) < Success);
	mu_check(recents() == 0);

	/* A file that is not a flic or cel. */
	FILE* f = fopen(path, "wb");
	mu_check(f != NULL);
	fputs("not a flic", f);
	fclose(f);
	mu_check(resize_load_fli(path) < Success);
	mu_check(make_cel());
	mu_check(load_the_cel(path) < Success);
	mu_check(recents() == 0);
}

MU_TEST(temp_files_are_never_recorded)
{
	char in_temp[PATH_SIZE];
	char in_undo[PATH_SIZE];

	snprintf(in_temp, sizeof(in_temp), "%s/work.flc", undo_fixture_dir());
	snprintf(in_undo, sizeof(in_undo), "%s/undo/f0001.flc", undo_fixture_dir());

	mu_check(shelf_store_is_temp_file(tflxname));
	mu_check(shelf_store_is_temp_file(cel_name));
	mu_check(shelf_store_is_temp_file(in_temp));
	mu_check(shelf_store_is_temp_file(in_undo));
	mu_check(shelf_store_is_temp_file(undo_fixture_dir()));
	mu_check(!shelf_store_is_temp_file(user_file("a.flc")));

	/* A sibling whose name only starts like the temp directory is not in it. */
	snprintf(in_undo, sizeof(in_undo), "%sX/a.flc", undo_fixture_dir());
	mu_check(!shelf_store_is_temp_file(in_undo));

	/* Saving into the temp directory, and the app's own temp names. */
	mu_check(save_fli(in_temp) >= Success);
	mu_check(save_fli("=:AATEMPX.FLC") >= Success);
	mu_check(resize_load_fli(in_temp) >= Success);
	mu_check(shelf_store_note_file(tflxname) >= Success);
	mu_check(recents() == 0);
	pj_delete(in_temp);
	pj_delete("=:AATEMPX.FLC");
}

MU_TEST(relative_paths_are_recorded_whole)
{
	char cwd[PATH_SIZE];
	char* path = user_file("a.flc");

	mu_check(getcwd(cwd, sizeof(cwd)) != NULL);
	mu_check(save_fli(path) >= Success);
	mu_check(chdir(user_dir) == 0);
	pj_delete(shelf_store_path());
	mu_check(resize_load_fli("a.flc") >= Success);
	mu_check(chdir(cwd) == 0);
	mu_check(recents() == 1);
	/* The temp directory's name may be reached through a link (macOS /var
	 * and /private/var), so compare the tail. */
	mu_check(strlen(st->recent[0]) >= strlen("/a.flc"));
	mu_check(strcmp(st->recent[0] + strlen(st->recent[0]) - strlen("/a.flc"), "/a.flc") == 0);
	mu_check(st->recent[0][0] == '/' || st->recent[0][1] == ':');
}

MU_TEST_SUITE(shelf_recents_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(loading_a_flic_records_it);
	MU_RUN_TEST(saving_a_flic_records_it);
	MU_RUN_TEST(saving_a_cel_records_it);
	MU_RUN_TEST(poco_saveflic_records_it);
	MU_RUN_TEST(failed_load_records_nothing);
	MU_RUN_TEST(temp_files_are_never_recorded);
	MU_RUN_TEST(relative_paths_are_recorded_whole);
}

int main(void)
{
	MU_RUN_SUITE(shelf_recents_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
