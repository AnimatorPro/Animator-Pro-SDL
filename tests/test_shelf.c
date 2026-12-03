/* test_shelf.c - the Media Shelf, driven headless.
 *
 * The harness first: the folder tree of real flics and cels
 * (shelf_fixture.h), scripted mouse and keys (script_input.h) and
 * whole-screen goldens at 320x200 and 640x400 (shelf_golden.h).
 */

#define INPUT_INTERNALS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "input.h"
#include "jfile.h"
#include "jimk.h"
#include "picfile.h"
#include "unchunk.h"
#include "wndo.h"

#include "golden_frame.h"
#include "script_input.h"
#include "shelf_fixture.h"
#include "shelf_golden.h"
#include "undo_fixture.h"

#ifdef _MSC_VER
#define setenv(name, value, overwrite) _putenv_s(name, value)
#define unsetenv(name) _putenv_s(name, "")
#endif

static void test_setup(void)
{
}

static void test_teardown(void)
{
	remove_driver();
	shelf_fixture_remove();
	shelf_golden_set_dir(NULL);
	undo_fixture_set_screen_size(0, 0);
	undo_fixture_cleanup();
}

static bool file_exists(const char* path)
{
	FILE* fp = fopen(path, "rb");

	if (fp == NULL) {
		return false;
	}
	fclose(fp);
	return true;
}

static bool has_name(char** names, int n, const char* name)
{
	int i;

	for (i = 0; i < n; i++) {
		if (strcmp(names[i], name) == 0) {
			return true;
		}
	}
	return false;
}

/*--------------------------------------------------------------*/
/* The folder tree.                                             */
/*--------------------------------------------------------------*/

MU_TEST(fixture_tree_has_long_utf8_and_hidden_names)
{
	char** names;
	char root[PATH_MAX];
	int n, i, count;
	const Shelf_fixture_file* files = shelf_fixture_files(&count);
	bool long_name = false;

	mu_check(undo_fixture_init(1) >= Success);
	mu_check(shelf_fixture_make() >= Success);
	snprintf(root, sizeof(root), "%s", shelf_fixture_root());
	mu_check(pj_folder_exists(root));

	n = undo_fixture_dir_names(root, &names);
	mu_check(n > 0);
	mu_check(has_name(names, n, "caf\xC3\xA9_\xC3\xA9.flc"));
	mu_check(has_name(names, n, "\xE6\x97\xA5\xE6\x9C\xAC.cel"));
	mu_check(has_name(names, n, ".hidden.flc"));
	mu_check(has_name(names, n, "notes.txt"));
	mu_check(has_name(names, n, "wide strip [1].flc"));
	mu_check(has_name(names, n, "sub"));
	for (i = 0; i < n; i++) {
		long_name |= strlen(names[i]) > 40;
	}
	mu_check(long_name);
	undo_fixture_free_names(names, n);

	/* The deep folder: more than 66 characters below the root alone. */
	mu_check(strlen(SHELF_FIXTURE_LONG_DIR) > 66);
	mu_check(pj_folder_exists(shelf_fixture_path(SHELF_FIXTURE_LONG_DIR)));
	mu_check(file_exists(shelf_fixture_path(SHELF_FIXTURE_LONG_DIR "/deep.flc")));

	/* Every listed file is on disk. */
	for (i = 0; i < count; i++) {
		mu_check(file_exists(shelf_fixture_path(files[i].name)));
	}

	shelf_fixture_remove();
	mu_check(!pj_folder_exists(root));
	mu_check(shelf_fixture_root()[0] == '\0');
}

/* The Animator Pro cel chunk of the flic at path, if it has one. */
static bool read_celdata(const char* path, Celdata* cd)
{
	Flifile flif;
	Chunkparse_data pd;
	bool found = false;

	if (pj_fli_open((char*)path, &flif, XREADONLY) < Success) {
		return false;
	}
	init_chunkparse(&pd, flif.xf, FCID_PREFIX, sizeof(Fli_head), 0, 0);
	while (get_next_chunk(&pd)) {
		if (pd.type == FP_CELDATA && pd.fchunk.size == sizeof(Celdata)) {
			found = read_parsed_chunk(&pd, cd, -1) >= Success;
			break;
		}
	}
	pj_fli_close(&flif);
	return found;
}

MU_TEST(fixture_flics_and_cels_read_back)
{
	int i, count, j;
	const Shelf_fixture_file* files = shelf_fixture_files(&count);
	bool has_320 = false, has_640 = false, has_odd = false, has_pro_cel = false,
		 has_pic_cel = false;

	mu_check(undo_fixture_init(1) >= Success);
	mu_check(shelf_fixture_make() >= Success);

	for (i = 0; i < count; i++) {
		const Shelf_fixture_file* f = &files[i];
		const char* path;
		char p[PATH_MAX * 2];

		if (f->frames == 0) {
			continue;
		}
		snprintf(p, sizeof(p), "%s", shelf_fixture_path(f->name));
		path = p;
		has_320 |= f->width == 320 && f->height == 200;
		has_640 |= f->width == 640 && f->height == 400;
		has_odd |= f->width * 10 != f->height * 16;

		if (f->is_pic) {
			XFILE* xf = NULL;
			Pic_header pic;

			has_pic_cel = true;
			mu_check(pj_fli_open(p, &(Flifile){0}, XREADONLY) < Success);
			mu_check(xffopen(path, &xf, XREADONLY) >= Success);
			if (xf == NULL) {
				continue;
			}
			mu_check(pj_read_pichead(xf, &pic) >= Success);
			mu_check(pic.width == f->width);
			mu_check(pic.height == f->height);
			xffclose(&xf);
		} else {
			Flifile flif;
			unsigned long sums[8];
			int frames;

			mu_check(pj_fli_open(p, &flif, XREADONLY) >= Success);
			mu_check(flif.hdr.width == f->width);
			mu_check(flif.hdr.height == f->height);
			mu_check(flif.hdr.frame_count == f->frames);
			pj_fli_close(&flif);

			frames = undo_fixture_flic_frames(path, sums, 8);
			mu_check(frames == f->frames);
			for (j = 1; j < frames && j < 8; j++) {
				mu_check(sums[j] != sums[j - 1]); /* the frames move */
			}
			if (f->is_cel) {
				Celdata cd;

				has_pro_cel = true;
				mu_check(read_celdata(path, &cd));
				mu_check(cd.cent.x == f->width / 2);
				mu_check(cd.cent.y == f->height / 2);
			}
		}
	}
	mu_check(has_320);
	mu_check(has_640);
	mu_check(has_odd);
	mu_check(has_pro_cel);
	mu_check(has_pic_cel);
}

/*--------------------------------------------------------------*/
/* Scripted input.                                              */
/*--------------------------------------------------------------*/

MU_TEST(scripted_keys_reach_the_input_loop)
{
	static const Input_step steps[] = {
		{5, 5, 0, NULL, 0},
		{6, 5, 0, NULL, 'q'},
		{6, 5, 0, NULL, 0},
		{7, 5, 0, NULL, 0},
		{7, 5, 0, NULL, 0x4800}, /* up arrow: scan code, no ASCII */
	};
	bool (*hot)(Global_icb*);

	mu_check(undo_fixture_init(1) >= Success);
	hot = icb.do_hot_key;
	icb.do_hot_key = NULL;
	install_driver(5, 5, steps, (int)(sizeof(steps) / sizeof(steps[0])));

	check_input(ANY_INPUT);
	mu_check(icb.inkey == 0);
	mu_check((icb.state & KEYHIT) == 0);

	check_input(ANY_INPUT);
	mu_check(icb.inkey == 'q');
	mu_check((icb.state & KEYHIT) != 0);
	mu_check(JSTHIT(KEYHIT));

	check_input(ANY_INPUT); /* a key is typed once */
	mu_check(icb.inkey == 0);
	mu_check((icb.state & KEYHIT) == 0);

	/* wait_input returns on the typed step, past a mouse move. */
	wait_input(KEYHIT);
	mu_check(icb.inkey == 0x4800);
	mu_check(script_steps_left() == 0);

	remove_driver();
	icb.do_hot_key = hot;
}

/*--------------------------------------------------------------*/
/* Goldens.                                                     */
/*--------------------------------------------------------------*/

static bool actual_written(const char* name, GoldenFrame* got)
{
	char path[1200];

	snprintf(path, sizeof(path), "%s/%s.actual.png", shelf_golden_dir(), name);
	if (!file_exists(path)) {
		return false;
	}
	snprintf(path, sizeof(path), "%s/%s.actual.gfr", shelf_golden_dir(), name);
	return golden_read(got, path) == 0;
}

/* At w x h: the screen captured at that size round-trips through a scratch
 * golden, a changed pixel fails and leaves the actual image beside it, and
 * the stored golden in tests/golden/shelf matches. */
static void round_trip_at(int w, int h)
{
	GoldenFrame f, got;
	char name[64];
	const char* update = getenv("GOLDEN_UPDATE");
	bool updating = update != NULL && strcmp(update, "1") == 0;

	undo_fixture_set_screen_size(w, h);
	mu_check(undo_fixture_init_size(1, w, h) >= Success);
	mu_check(vb.screen->wndo.width == w && vb.screen->wndo.height == h);
	undo_fixture_draw_pattern(3);

	memset(&f, 0, sizeof(f));
	memset(&got, 0, sizeof(got));
	mu_check(golden_capture_screen(&f) == 0);
	mu_check(f.width == w && f.height == h);

	snprintf(name, sizeof(name), "harness_%dx%d", w, h);
	shelf_golden_set_dir(undo_fixture_dir());
	setenv("GOLDEN_UPDATE", "1", 1);
	mu_check(shelf_golden_compare(&f, name) == 0);
	unsetenv("GOLDEN_UPDATE");
	mu_check(shelf_golden_compare(&f, name) == 0);
	mu_check(shelf_golden_check_screen(name) == 0);
	mu_check(!actual_written(name, &got));

	f.rgb[((h / 2) * w + w / 3) * 3] ^= 0xFF;
	mu_check(shelf_golden_compare(&f, name) != 0);
	mu_check(actual_written(name, &got));
	mu_check(got.width == w && got.height == h);
	mu_check(got.rgb != NULL && memcmp(got.rgb, f.rgb, (size_t)w * h * 3) == 0);
	golden_frame_free(&got);

	/* Passing again clears the actual image away. */
	f.rgb[((h / 2) * w + w / 3) * 3] ^= 0xFF;
	mu_check(shelf_golden_compare(&f, name) == 0);
	mu_check(!actual_written(name, &got));
	golden_frame_free(&f);

	/* The stored golden of the same screen. */
	if (updating) {
		setenv("GOLDEN_UPDATE", "1", 1);
	}
	shelf_golden_set_dir(NULL);
	mu_check(shelf_golden_check_screen(name) == 0);
}

MU_TEST(golden_helper_round_trips_at_320x200_and_640x400)
{
	round_trip_at(320, 200);
	round_trip_at(640, 400);
	undo_fixture_set_screen_size(0, 0);
	mu_check(undo_fixture_init(1) >= Success);
	mu_check(vb.screen->wndo.width == 320 && vb.screen->wndo.height == 200);
}

MU_TEST_SUITE(shelf_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(fixture_tree_has_long_utf8_and_hidden_names);
	MU_RUN_TEST(fixture_flics_and_cels_read_back);
	MU_RUN_TEST(scripted_keys_reach_the_input_loop);
	MU_RUN_TEST(golden_helper_round_trips_at_320x200_and_640x400);
}

int main(void)
{
	MU_RUN_SUITE(shelf_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
