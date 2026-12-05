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
#include <time.h>
#ifdef _MSC_VER
#include <sys/utime.h>
#else
#include <utime.h>
#endif

#include "minunit.h"

#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "flx.h"
#include "inks.h"
#include "input.h"
#include "jfile.h"
#include "jimk.h"
#include "picfile.h"
#include "present.h"
#include "rastcurs.h"
#include "browse.h"
#include "rcel.h"
#include "shelf_screen.h"
#include "shelf_store.h"
#include "shelf_thumb.h"
#include "tagrast.h"
#include "unchunk.h"
#include "vsetfile.h"
#include "wndo.h"

#include "golden_frame.h"
#include "script_input.h"
#include "shelf_fixture.h"
#include "shelf_golden.h"
#include "shelf_play.h"
#include "undo_fixture.h"

#ifdef _MSC_VER
#define setenv(name, value, overwrite) _putenv_s(name, value)
#define unsetenv(name) _putenv_s(name, "")
#define tzset _tzset
#define utime _utime
#define utimbuf _utimbuf
#endif

/* The preview's clock at the start of every test: stopped, so a preview
 * moves only when a test moves the clock. */
#define START_MILLIS 1000

static void test_setup(void)
{
	shelf_screen_set_millis(true, START_MILLIS);
}

static void test_teardown(void)
{
	remove_driver();
	shelf_set_user_folder_fn(NULL);
	shelf_screen_set_trash_fn(NULL);
	shelf_screen_set_open_url_fn(NULL);
	shelf_fixture_remove();
	shelf_golden_set_dir(NULL);
	shelf_screen_set_clock(0);
	shelf_screen_set_millis(false, 0);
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

/*--------------------------------------------------------------*/
/* The shelf screen.                                            */
/*--------------------------------------------------------------*/

/* 2026-12-04 09:41 and 12:00 UTC. */
#define FIXED_MTIME 1796377260
#define FIXED_NOW 1796385600

#define LONG_FLIC "a flic whose name is well over forty characters long.flc"

MU_TEST(detail_lines_show_frames_size_and_time)
{
	Shelf_entry e;
	char l1[128], l2[128], buf[64];

	setenv("TZ", "UTC", 1);
	tzset();
	memset(&e, 0, sizeof(e));
	e.frames = 24;
	e.width = 640;
	e.height = 400;
	e.speed_ms = 70;
	e.size = 1258291; /* 1.2MB */
	e.mtime = FIXED_MTIME;
	shelf_detail_lines(&e, FIXED_NOW, l1, l2, sizeof(l1));
	mu_assert_string_eq("24 FRAMES  640X400  70MS", l1);
	mu_assert_string_eq("1.2MB  MODIFIED TODAY 09:41", l2);

	e.frames = 1;
	e.speed_ms = 0;
	e.size = 700;
	e.mtime = 1796320920; /* the day before, 18:02 */
	shelf_detail_lines(&e, FIXED_NOW, l1, l2, sizeof(l1));
	mu_assert_string_eq("1 FRAME  640X400", l1);
	mu_assert_string_eq("700B  MODIFIED YESTERDAY 18:02", l2);

	e.unreadable = true;
	e.mtime = 1793692800; /* 3 Nov 2026 */
	e.size = 12 * 1024;
	shelf_detail_lines(&e, FIXED_NOW, l1, l2, sizeof(l1));
	mu_assert_string_eq("CAN'T READ", l1);
	mu_assert_string_eq("12KB  MODIFIED 3 NOV 2026", l2);

	e.is_folder = true;
	shelf_detail_lines(&e, FIXED_NOW, l1, l2, sizeof(l1));
	mu_assert_string_eq("FOLDER", l1);
	mu_assert_string_eq("MODIFIED 3 NOV 2026", l2);

	shelf_format_size(buf, sizeof(buf), (int64_t)3 * 1024 * 1024 * 1024 + 400 * 1024 * 1024);
	mu_assert_string_eq("3.4GB", buf);

	/* Names as the ASCII menu font can draw them. */
	shelf_display_text(buf, sizeof(buf), "caf\xC3\xA9_\xC3\x89 \xE6\x97\xA5\xE6\x9C\xAC.cel");
	mu_assert_string_eq("cafe_E ??.cel", buf);
	unsetenv("TZ");
	tzset();
}

/* What a probe saw while the shelf was open. */
static struct {
	int runs;
	int golden; /* shelf_golden_check_screen result */
	const char* golden_name;
	GoldenFrame frame;
	uint32_t table[PJ_PRESENT_TABLE_SIZE];
	bool chose; /* shelf_open wrote a path */
	int decodes; /* shelf_thumb_decodes() */
} seen;

/* The screen is captured with the mouse cursor hidden, so a capture that
 * needs the mouse over something (a hovered PLACES row) does not depend on
 * the cursor's shape; the hover itself stays drawn. */
static void probe_shelf(void)
{
	bool was_on;

	seen.runs++;
	seen.decodes = shelf_thumb_decodes();
	memcpy(seen.table, pj_present_table(), sizeof(seen.table));
	was_on = hide_mouse();
	golden_frame_free(&seen.frame);
	memset(&seen.frame, 0, sizeof(seen.frame));
	golden_capture_screen(&seen.frame);
	if (seen.golden_name != NULL) {
		seen.golden = shelf_golden_check_screen(seen.golden_name);
	}
	if (was_on) {
		show_mouse();
	}
}

/* Open the shelf at folder with the mouse parked at x,y, look at it once,
 * then press Escape.  Returns shelf_open's result. */
static Errcode open_look_escape(const char* folder, int x, int y, const char* golden_name)
{
	static const Input_step base_steps[] = {
		{0, 0, 0, NULL, 0},
		{0, 0, 0, NULL, 0},
		{0, 0, 0, probe_shelf, 0},
		{0, 0, 0, NULL, ESCKEY},
	};
	Input_step steps[4];
	char chosen[PATH_SIZE];
	Errcode err;
	int i;

	golden_frame_free(&seen.frame);
	memset(&seen, 0, sizeof(seen));
	seen.golden = -1;
	seen.golden_name = golden_name;
	for (i = 0; i < 4; i++) {
		steps[i] = base_steps[i];
		steps[i].x = (SHORT)x;
		steps[i].y = (SHORT)y;
	}
	chosen[0] = '\0';
	install_driver((SHORT)x, (SHORT)y, steps, 4);
	err = shelf_open(folder, SHELF_KIND_FLIC, chosen, sizeof(chosen));
	remove_driver();
	seen.chose = chosen[0] != '\0';
	return err;
}

/* The fixture tree with fixed times, so the strip reads the same in every
 * run. */
static void make_fixed_tree(void)
{
	struct utimbuf t;

	mu_check(shelf_fixture_make() >= Success);
	setenv("TZ", "UTC", 1);
	tzset();
	shelf_screen_set_clock(FIXED_NOW);
	t.actime = FIXED_MTIME;
	t.modtime = FIXED_MTIME;
	mu_check(utime(shelf_fixture_path(LONG_FLIC), &t) == 0);
}

static void unfix_time(void)
{
	unsetenv("TZ");
	tzset();
	shelf_screen_set_clock(0);
}

static bool rgb_is(const GoldenFrame* f, int x, int y, const Rgb3* c)
{
	const unsigned char* p = f->rgb + ((size_t)y * f->width + x) * 3;

	return p[0] == c->r && p[1] == c->g && p[2] == c->b;
}

/* A menu colour as presented. */
static Rgb3 mc_rgb(int which)
{
	uint32_t c = pj_present_table()[256 + FIRST_MUCOLOR + which];
	Rgb3 rgb;

	rgb.r = (UBYTE)(c >> 16);
	rgb.g = (UBYTE)(c >> 8);
	rgb.b = (UBYTE)c;
	return rgb;
}

/* Layout facts at scale s (1 at 320x200, 2 at 640x400). */
static void check_layout(const GoldenFrame* f, int s)
{
	Rgb3 bar = mc_rgb(MC_WHITE), dark = mc_rgb(MC_GREY), black = mc_rgb(MC_BLACK),
		 red = mc_rgb(MC_RED);

	mu_check(f->width == 320 * s && f->height == 200 * s);
	/* top bar, its bottom line, the grid, the strip */
	mu_check(rgb_is(f, 1 * s, 0, &bar));
	mu_check(rgb_is(f, 100 * s, 13 * s, &dark));
	mu_check(rgb_is(f, 1 * s, 20 * s, &black));
	mu_check(rgb_is(f, 1 * s, 152 * s, &dark));
	mu_check(rgb_is(f, 1 * s, 160 * s, &bar));
	/* first tile (a folder): its frame; the first file is selected, red */
	mu_check(rgb_is(f, 2 * s + 20, 16 * s, &dark));
	mu_check(rgb_is(f, (2 + 2 * 62) * s + 20, 16 * s, &red));
	/* the scroll bar column */
	mu_check(rgb_is(f, 312 * s, 80 * s, &bar));
}

MU_TEST(shelf_draws_mockup_layout_320x200)
{
	mu_check(undo_fixture_init(1) >= Success);
	make_fixed_tree();
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 319, 199, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	check_layout(&seen.frame, 1);
	golden_frame_free(&seen.frame);
	unfix_time();
}

MU_TEST(shelf_scales_to_640x400)
{
	undo_fixture_set_screen_size(640, 400);
	mu_check(undo_fixture_init_size(1, 640, 400) >= Success);
	mu_check(vb.screen->wndo.width == 640);
	make_fixed_tree();
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 639, 399, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	check_layout(&seen.frame, 2);
	golden_frame_free(&seen.frame);
	unfix_time();
}

/* The mockup's grid: the fixture tree with its first flic selected, the
 * preview's clock stopped. */
MU_TEST(golden_grid_320x200)
{
	mu_check(undo_fixture_init(1) >= Success);
	make_fixed_tree();
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 319, 199, "grid_320x200"));
	mu_assert_int_eq(1, seen.runs);
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
	unfix_time();
}

MU_TEST(golden_grid_640x400)
{
	undo_fixture_set_screen_size(640, 400);
	mu_check(undo_fixture_init_size(1, 640, 400) >= Success);
	make_fixed_tree();
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 639, 399, "grid_640x400"));
	mu_assert_int_eq(1, seen.runs);
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
	unfix_time();
}

/* Between one tile's label and the next, and right of the strip's name,
 * only background shows. */
static void check_names_inside(const GoldenFrame* f, int s)
{
	Rgb3 black = mc_rgb(MC_BLACK), bar = mc_rgb(MC_WHITE);
	int col, row, x, y;

	for (row = 0; row < 3; row++) {
		for (col = 0; col < 5; col++) {
			int tx = 2 + col * 62, ty = 16 + row * 45;

			for (y = (ty + 38) * s; y < (ty + 45) * s; y++) {
				for (x = (tx + 59) * s; x < (tx + 61) * s; x++) {
					mu_check(rgb_is(f, x, y, &black));
				}
			}
		}
	}
	for (y = 156 * s; y < 178 * s; y++) {
		for (x = 318 * s; x < 320 * s; x++) {
			mu_check(rgb_is(f, x, y, &bar));
		}
	}
}

MU_TEST(long_names_stay_inside_their_tiles)
{
	static const char* names[] = {
		"WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW.flc",
		"MMMMMMMMM.flc",
		"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x81\xAE\xE9\x95\xB7\xE3\x81\x84\xE5\x90"
		"\x8D\xE5\x89\x8D\xE3\x81\xA7\xE3\x81\x99.flc",
	};
	static const char* olds[] = {"small.flc", "big.flc", "wide strip [1].flc"};
	char path[PATH_SIZE];
	int i, s;

	for (s = 1; s <= 2; s++) {
		undo_fixture_set_screen_size(320 * s, 200 * s);
		mu_check(undo_fixture_init_size(1, 320 * s, 200 * s) >= Success);
		mu_check(shelf_fixture_make() >= Success);
		/* The first file, selected, is the fixture's long flic: its whole
		 * name is in the strip. */
		for (i = 0; i < 3; i++) {
			snprintf(path, sizeof(path), "%s", shelf_fixture_path(olds[i]));
			mu_check(rename(path, shelf_fixture_path(names[i])) == 0);
		}
		mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 0, 0, NULL));
		mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
		check_names_inside(&seen.frame, s);
		golden_frame_free(&seen.frame);
		shelf_fixture_remove();
		undo_fixture_cleanup();
	}
}

MU_TEST(opening_and_closing_leaves_palette_and_picture)
{
	Rgb3 ctab[COLORS];
	uint32_t before[PJ_PRESENT_TABLE_SIZE], base[256];
	unsigned long sum;
	int i, wrong = 0;

	mu_check(undo_fixture_init(1) >= Success);
	mu_check(shelf_fixture_make() >= Success);
	undo_fixture_draw_pattern(5);
	for (i = 0; i < COLORS; i++) { /* a palette unlike the cube */
		vb.pencel->cmap->ctab[i].r = (UBYTE)(255 - i);
		vb.pencel->cmap->ctab[i].g = (UBYTE)(i * 7);
		vb.pencel->cmap->ctab[i].b = (UBYTE)(i * 13);
	}
	see_cmap();
	memcpy(ctab, vb.pencel->cmap->ctab, sizeof(ctab));
	sum = undo_fixture_checksum();
	memcpy(before, pj_present_table(), sizeof(before));

	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 0, 0, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	golden_frame_free(&seen.frame);

	/* While open: the picture half of the table is the palette; the UI
	 * half holds the cube and the shelf colours, then the menu colours. */
	mu_check(memcmp(seen.table, before, 256 * sizeof(uint32_t)) == 0);
	shelf_ui_base(base);
	for (i = 0; i < CURS_CCOLOR; i++) {
		wrong += (seen.table[256 + i] & 0xFFFFFFu) != base[i];
	}
	mu_assert_int_eq(0, wrong);
	mu_check(base[43] == 0x2A2A2Au); /* r 1, g 1, b 1 of the cube */
	mu_check(memcmp(&seen.table[256 + FIRST_MUCOLOR], &before[256 + FIRST_MUCOLOR],
					NUM_MUCOLORS * sizeof(uint32_t)) == 0);

	/* After: palette, picture and both tables as they were. */
	mu_check(memcmp(ctab, vb.pencel->cmap->ctab, sizeof(ctab)) == 0);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(memcmp(pj_present_table(), before, sizeof(before)) == 0);
}

MU_TEST(unreadable_folder_shows_message_not_crash)
{
	char missing[PATH_SIZE];
	Rgb3 red;
	int x, y, reds = 0;

	mu_check(undo_fixture_init(1) >= Success);
	mu_check(shelf_fixture_make() >= Success);
	snprintf(missing, sizeof(missing), "%s", shelf_fixture_path("no such folder"));
	mu_assert_int_eq(Err_abort, open_look_escape(missing, 0, 0, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	red = mc_rgb(MC_RED);
	for (y = 14; y < 152; y++) {
		for (x = 0; x < 312; x++) {
			reds += rgb_is(&seen.frame, x, y, &red);
		}
	}
	mu_check(reds > 20); /* "CAN'T READ THIS FOLDER." */
	golden_frame_free(&seen.frame);

	/* A file is not a folder either. */
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_path("small.flc"), 0, 0, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	golden_frame_free(&seen.frame);
}

/*--------------------------------------------------------------*/
/* Thumbnails.                                                  */
/*--------------------------------------------------------------*/

/* Where the mouse waits, off the screen, so no cursor shows. */
#define PARK 3000

/* A new empty folder media/name under the fixture's folder, its path in a
 * static buffer. */
static const char* new_folder(const char* name)
{
	static char dir[PATH_SIZE];

	/* under a folder named the same in every run, which the top bar shows */
	snprintf(dir, sizeof(dir), "%s/" SHELF_FIXTURE_PARENT, undo_fixture_dir());
	if (!pj_folder_exists(dir)) {
		pj_make_dir(dir);
	}
	snprintf(dir, sizeof(dir), "%s/" SHELF_FIXTURE_PARENT "/%s", undo_fixture_dir(), name);
	if (pj_make_dir(dir) < Success) {
		fprintf(stderr, "cannot make %s\n", dir);
	}
	return dir;
}

/* Write f into folder as name, last modified at FIXED_MTIME. */
static void write_file(const char* folder, const char* name, int w, int h, int frames, bool cel,
					   bool pic, int seed)
{
	Shelf_fixture_file f;
	char path[PATH_SIZE];
	struct utimbuf t;

	memset(&f, 0, sizeof(f));
	f.name = name;
	f.width = w;
	f.height = h;
	f.frames = frames;
	f.is_cel = cel;
	f.is_pic = pic;
	snprintf(path, sizeof(path), "%s/%s", folder, name);
	mu_check(shelf_fixture_write(path, &f, seed) >= Success);
	t.actime = FIXED_MTIME;
	t.modtime = FIXED_MTIME;
	mu_check(utime(path, &t) == 0);
}

static void fix_clock(void)
{
	setenv("TZ", "UTC", 1);
	tzset();
	shelf_screen_set_clock(FIXED_NOW);
}

/* Open the shelf at folder and play steps, their positions screen
 * coordinates, then press Escape. */
static Errcode open_with_steps(const char* folder, const Input_step* steps, int n)
{
	Input_step all[16];
	char chosen[PATH_SIZE];
	Errcode err;
	int i;

	if (n < 1 || n >= 16) {
		return Err_bad_input;
	}
	for (i = 0; i < n; i++) {
		all[i] = steps[i];
		all[i].x = (SHORT)(steps[i].x - PENWNDO->x);
		all[i].y = (SHORT)(steps[i].y - PENWNDO->y);
	}
	all[n] = steps[n - 1];
	all[n].buttons = 0;
	all[n].probe = NULL;
	all[n].key = ESCKEY;
	chosen[0] = '\0';
	install_driver(all[0].x, all[0].y, all, n + 1);
	err = shelf_open(folder, SHELF_KIND_FLIC, chosen, sizeof(chosen));
	remove_driver();
	return err;
}

static Raster* screen_rast(void)
{
	return (Raster*)vb.screen->viscel;
}

static UBYTE index_at(int x, int y)
{
	return screen_rast()->hw.bm.bp[0][(size_t)y * screen_rast()->hw.bm.bpr + x];
}

static UBYTE class_at(int x, int y)
{
	return pj_tagrast_class_plane(screen_rast())[(size_t)y * screen_rast()->hw.bm.bpr + x];
}

/* What the thumbnail probes saw: per tile of the first row, the box of
 * stamp pixels (indices below the shelf colours) and the stamp pixels not
 * drawn as UI pixels. */
#define PROBED_TILES 3
static struct {
	Rectangle stamp[PROBED_TILES];
	int top_left[PROBED_TILES], bottom_right[PROBED_TILES]; /* stamp corner indices */
	long not_ui;
	int decodes[4];
	bool cached[4][25];
	GoldenFrame frames[4];
	int probes;
	const char* golden_name;
	int golden;
	char paths[25][PATH_SIZE];
} th;

/* The screen rectangle inside tile slot's frame at scale s. */
static void tile_inner(int slot, int s, Rectangle* r)
{
	r->x = (SHORT)((2 + slot * 62 + 1) * s);
	r->y = (SHORT)((16 + 1) * s);
	r->width = (SHORT)(56 * s);
	r->height = (SHORT)(35 * s);
}

static void free_probe_frames(void)
{
	int i;

	for (i = 0; i < 4; i++) {
		golden_frame_free(&th.frames[i]);
	}
}

static void probe_stamps(void)
{
	int s = vb.screen->wndo.width / 320, slot, x, y;

	for (slot = 0; slot < PROBED_TILES; slot++) {
		Rectangle in;
		int x0 = 10000, y0 = 10000, x1 = -1, y1 = -1;

		tile_inner(slot, s, &in);
		for (y = in.y; y < in.y + in.height; y++) {
			for (x = in.x; x < in.x + in.width; x++) {
				if (index_at(x, y) < SHELF_C_TILE ||
					index_at(x, y) == SHELF_C_CHECK_DARK ||
					index_at(x, y) == SHELF_C_CHECK_LIGHT) {
					th.not_ui += class_at(x, y) != PJ_CLASS_UI;
					x0 = x < x0 ? x : x0;
					y0 = y < y0 ? y : y0;
					x1 = x > x1 ? x : x1;
					y1 = y > y1 ? y : y1;
				}
			}
		}
		th.stamp[slot].x = (SHORT)x0;
		th.stamp[slot].y = (SHORT)y0;
		th.stamp[slot].width = (SHORT)(x1 - x0 + 1);
		th.stamp[slot].height = (SHORT)(y1 - y0 + 1);
		th.top_left[slot] = x1 >= 0 ? index_at(x0, y0) : -1;
		th.bottom_right[slot] = x1 >= 0 ? index_at(x1, y1) : -1;
	}
	/* the preview box, too */
	for (y = 156 * s; y < 196 * s; y++) {
		for (x = 4 * s; x < 68 * s; x++) {
			if (index_at(x, y) < SHELF_C_TILE) {
				th.not_ui += class_at(x, y) != PJ_CLASS_UI;
			}
		}
	}
	th.golden = th.golden_name != NULL ? shelf_golden_check_screen(th.golden_name) : 0;
	golden_frame_free(&th.frames[0]);
	golden_capture_screen(&th.frames[0]);
	th.probes++;
}

/* The 6x6x6 cube index of the first frame's pixel x,y of the flic at path. */
static int frame_cube_index(const char* path, int x, int y)
{
	Flifile flif;
	Rcel* cel = NULL;
	UBYTE xlat[COLORS];
	int ix = -1;

	memset(&flif, 0, sizeof(flif));
	if (pj_fli_open((char*)path, &flif, XREADONLY) < Success) {
		return -1;
	}
	if (valloc_ramcel(&cel, flif.hdr.width, flif.hdr.height) >= Success &&
		pj_fli_read_first(NULL, &flif, cel, true) >= Success) {
		pj_make_pstamp_xlat(cel->cmap->ctab, xlat, COLORS);
		ix = xlat[pj_get_dot(cel, x, y)];
	}
	pj_rcel_free(cel);
	pj_fli_close(&flif);
	return ix;
}

static void aspect_at(int s)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_stamps, 0},
	};
	static const struct {
		const char* name;
		int w, h;
	} flics[] = {{"a 4x3.flc", 160, 120}, {"b 16x9.flc", 192, 108}};
	char golden[32], path[PATH_SIZE];
	const char* dir;
	int i;

	undo_fixture_set_screen_size(320 * s, 200 * s);
	mu_check(undo_fixture_init_size(1, 320 * s, 200 * s) >= Success);
	fix_clock();
	dir = new_folder("aspect");
	write_file(dir, flics[0].name, flics[0].w, flics[0].h, 2, false, false, 3);
	write_file(dir, flics[1].name, flics[1].w, flics[1].h, 2, false, false, 5);
	write_file(dir, "c clear.cel", 48, 32, 1, true, false, 0); /* clear top left */

	memset(&th, 0, sizeof(th));
	snprintf(golden, sizeof(golden), "thumbs_%dx%d", 320 * s, 200 * s);
	th.golden_name = golden;
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, 3));
	mu_assert_int_eq(1, th.probes);
	mu_assert_int_eq(0, th.golden);

	for (i = 0; i < 2; i++) {
		Rectangle in, *got = &th.stamp[i];
		SHORT w, h;
		int ix;

		tile_inner(i, s, &in);
		pj_get_stampsize(in.width, in.height, (SHORT)flics[i].w, (SHORT)flics[i].h, &w, &h);
		/* the whole frame, shrunk to fill the box one way, at its aspect */
		mu_assert_int_eq(w, got->width);
		mu_assert_int_eq(h, got->height);
		mu_check(w == in.width || h == in.height);
		mu_check(abs(got->width * flics[i].h - got->height * flics[i].w) <=
				 flics[i].w + flics[i].h);
		mu_assert_int_eq(in.x + (in.width - w) / 2, got->x);
		mu_assert_int_eq(in.y + (in.height - h) / 2, got->y);
		/* its corners are the frame's corners */
		snprintf(path, sizeof(path), "%s/%s", dir, flics[i].name);
		ix = frame_cube_index(path, 0, 0);
		mu_check(ix >= 0);
		mu_assert_int_eq(ix, th.top_left[i]);
		ix = frame_cube_index(path, flics[i].w - 1, flics[i].h - 1);
		mu_assert_int_eq(ix, th.bottom_right[i]);
	}
	/* the cel's clear corner is the checkerboard */
	mu_assert_int_eq(SHELF_C_CHECK_DARK, th.top_left[2]);
	free_probe_frames();
	unfix_time();
}

MU_TEST(thumbnail_shows_whole_frame_at_its_aspect)
{
	aspect_at(1);
	undo_fixture_cleanup();
	aspect_at(2);
}

MU_TEST(thumbnail_pixels_are_ui_class)
{
	aspect_at(1);
	mu_assert_int_eq(0, th.not_ui);
	mu_check(th.stamp[0].width > 10 && th.stamp[1].width > 10);
}

/* The many folder: 25 flics, five rows of five. */
static const char* make_many(void)
{
	const char* dir = new_folder("many");
	char name[32];
	int i;

	for (i = 0; i < 25; i++) {
		snprintf(name, sizeof(name), "f%02d.flc", i + 1);
		write_file(dir, name, 32, 20, 1, false, false, i);
		snprintf(th.paths[i], sizeof(th.paths[i]), "%s/%s", dir, name);
	}
	return dir;
}

static void probe_cache(void)
{
	int i, n = th.probes;

	if (n >= 4) {
		return;
	}
	th.decodes[n] = shelf_thumb_decodes();
	for (i = 0; i < 25; i++) {
		th.cached[n][i] = shelf_thumb_cached(th.paths[i]);
	}
	golden_capture_screen(&th.frames[n]);
	th.probes++;
}

/* Down and up arrows of the scroll bar, at 320x200. */
#define SCROLL_DOWN_X 315
#define SCROLL_DOWN_Y 147
#define SCROLL_UP_X 315
#define SCROLL_UP_Y 18

MU_TEST(only_visible_tiles_are_decoded)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_cache, 0},
	};
	const char* dir;
	int i;

	mu_check(undo_fixture_init(1) >= Success);
	memset(&th, 0, sizeof(th));
	dir = make_many();
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, 3));
	mu_assert_int_eq(1, th.probes);
	/* the fifteen tiles shown, and the selected first file's preview */
	mu_assert_int_eq(16, th.decodes[0]);
	for (i = 0; i < 25; i++) {
		mu_check(th.cached[0][i] == (i < 15));
	}
	/* closing frees the cache */
	mu_assert_int_eq(0, shelf_thumb_count());
	mu_assert_int_eq(0, shelf_thumb_decodes());
	free_probe_frames();
}

MU_TEST(cached_stamp_reused_after_scroll)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_cache, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, 0, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, MBPEN, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_cache, 0},
		{SCROLL_UP_X, SCROLL_UP_Y, 0, NULL, 0},
		{SCROLL_UP_X, SCROLL_UP_Y, MBPEN, NULL, 0},
		{SCROLL_UP_X, SCROLL_UP_Y, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_cache, 0},
	};
	const char* dir;
	int i;

	mu_check(undo_fixture_init(1) >= Success);
	memset(&th, 0, sizeof(th));
	dir = make_many();
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, (int)(sizeof(steps) / sizeof(steps[0]))));
	mu_assert_int_eq(3, th.probes);
	/* one row down: only the row that came into view is read */
	mu_assert_int_eq(16, th.decodes[0]);
	mu_assert_int_eq(21, th.decodes[1]);
	for (i = 0; i < 25; i++) {
		mu_check(th.cached[1][i] == (i < 20));
	}
	mu_check(th.frames[1].rgb != NULL && th.frames[0].rgb != NULL &&
			 memcmp(th.frames[0].rgb, th.frames[1].rgb, 320 * 200 * 3) != 0);
	/* and back up: the first rows come from the cache, unchanged */
	mu_assert_int_eq(21, th.decodes[2]);
	mu_check(th.frames[2].rgb != NULL &&
			 memcmp(th.frames[0].rgb, th.frames[2].rgb, 320 * 200 * 3) == 0);
	mu_assert_int_eq(0, shelf_thumb_count());
	free_probe_frames();
}

MU_TEST(unreadable_file_shows_cant_read)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_stamps, 0},
	};
	char path[PATH_SIZE];
	const char* dir;
	FILE* fp;
	char* data;
	long size;
	struct utimbuf t;
	Rgb3 red;
	int slot, x, y, reds;

	mu_check(undo_fixture_init(1) >= Success);
	fix_clock();
	dir = new_folder("broken");
	write_file(dir, "a good.flc", 64, 48, 2, false, false, 2);
	write_file(dir, "b garbage.flc", 0, 0, 0, false, false, 0); /* text */
	/* a whole header and part of its first frame */
	write_file(dir, "c cut.flc", 64, 48, 2, false, false, 4);
	snprintf(path, sizeof(path), "%s/c cut.flc", dir);
	fp = fopen(path, "rb");
	mu_check(fp != NULL);
	data = malloc(4096);
	size = (long)fread(data, 1, 4096, fp);
	fclose(fp);
	mu_check(size > 200);
	fp = fopen(path, "wb");
	mu_check(fp != NULL && fwrite(data, 1, 160, fp) == 160);
	fclose(fp);
	free(data);
	t.actime = FIXED_MTIME;
	t.modtime = FIXED_MTIME;
	mu_check(utime(path, &t) == 0);

	memset(&th, 0, sizeof(th));
	th.golden_name = "cant_read_320x200";
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, 3));
	mu_assert_int_eq(1, th.probes);
	mu_assert_int_eq(0, th.golden);

	/* red text in the two bad files' boxes, none in the good one's but
	 * the play marker it shows as the selection (8x7 at its bottom left) */
	red = mc_rgb(MC_RED);
	{
		const GoldenFrame* f = &th.frames[0];

		mu_check(f->rgb != NULL);
		for (slot = 0; slot < 3; slot++) {
			Rectangle in;

			tile_inner(slot, 1, &in);
			reds = 0;
			for (y = in.y; y < in.y + in.height; y++) {
				for (x = in.x; x < in.x + in.width; x++) {
					if (slot == 0 && x >= in.x + 1 && x < in.x + 9 && y >= in.y + 27 &&
						y < in.y + 34) {
						continue;
					}
					reds += rgb_is(f, x, y, &red);
				}
			}
			if (slot == 0) {
				mu_assert_int_eq(0, reds);
			} else {
				mu_check(reds > 20);
			}
		}
	}
	free_probe_frames();
	unfix_time();
}

MU_TEST(palette_unchanged_after_thumbnails)
{
	Rgb3 ctab[COLORS];
	uint32_t before[PJ_PRESENT_TABLE_SIZE];
	unsigned long sum;
	int i;

	mu_check(undo_fixture_init(1) >= Success);
	mu_check(shelf_fixture_make() >= Success);
	undo_fixture_draw_pattern(7);
	for (i = 0; i < COLORS; i++) { /* a palette unlike the cube */
		vb.pencel->cmap->ctab[i].r = (UBYTE)(i * 11);
		vb.pencel->cmap->ctab[i].g = (UBYTE)(255 - i);
		vb.pencel->cmap->ctab[i].b = (UBYTE)(i * 3);
	}
	see_cmap();
	memcpy(ctab, vb.pencel->cmap->ctab, sizeof(ctab));
	sum = undo_fixture_checksum();
	memcpy(before, pj_present_table(), sizeof(before));

	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 0, 0, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_check(seen.decodes >= 6); /* the thumbnails were made */
	mu_check(memcmp(seen.table, before, 256 * sizeof(uint32_t)) == 0);
	golden_frame_free(&seen.frame);

	mu_check(memcmp(ctab, vb.pencel->cmap->ctab, sizeof(ctab)) == 0);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(memcmp(pj_present_table(), before, sizeof(before)) == 0);
}

MU_TEST(cel_clear_pixels_show_checkerboard)
{
	static const char* names[] = {"pro.cel", "old.cel"};
	const char* dir;
	char path[PATH_SIZE];
	Rcel* stamp;
	const Rcel* thumb;
	int i;

	mu_check(undo_fixture_init(1) >= Success);
	dir = new_folder("cels");
	write_file(dir, names[0], 48, 32, 2, true, false, 0);
	write_file(dir, names[1], 48, 32, 1, true, true, 0);
	for (i = 0; i < 2; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		mu_check(make_postage_stamp(path, 48, 32, true, &stamp) >= Success);
		mu_check(stamp != NULL && stamp->width == 48 && stamp->height == 32);
		mu_assert_int_eq(PSTAMP_CLEAR, pj_get_dot(stamp, 0, 0));
		mu_assert_int_eq(PSTAMP_CLEAR, pj_get_dot(stamp, 7, 7));
		mu_check(pj_get_dot(stamp, 8, 0) < 216);
		mu_check(pj_get_dot(stamp, 47, 31) < 216);
		pj_rcel_free(stamp);

		/* as a flic, colour 0 is a colour */
		mu_check(make_postage_stamp(path, 48, 32, false, &stamp) >= Success);
		mu_check(pj_get_dot(stamp, 0, 0) < 216);
		pj_rcel_free(stamp);

		thumb = shelf_thumb_get(path, FIXED_MTIME, 48, 32, true, 4, NULL);
		mu_check(thumb != NULL);
		mu_assert_int_eq(SHELF_C_CHECK_DARK, pj_get_dot((Rcel*)thumb, 0, 0));
		mu_assert_int_eq(SHELF_C_CHECK_LIGHT, pj_get_dot((Rcel*)thumb, 4, 0));
		mu_assert_int_eq(SHELF_C_CHECK_DARK, pj_get_dot((Rcel*)thumb, 4, 4));
	}
	shelf_thumb_free_all();
}

/*--------------------------------------------------------------*/
/* Selecting and loading.                                       */
/*--------------------------------------------------------------*/

/* Screen positions at 320x200: the middle of tile slot, CANCEL. */
#define TILE_MID_X(slot) (2 + ((slot) % 5) * 62 + 29)
#define TILE_MID_Y(slot) (16 + ((slot) / 5) * 45 + 18)
#define CANCEL_X 258
#define CANCEL_Y 192

static Input_step played[40];

/* Install steps, their positions screen coordinates, then an Escape when
 * escape is set.  Steps that load leave it out: a key during a load asks
 * whether to stop it. */
static void install_steps(const Input_step* steps, int n, bool escape)
{
	int i;

	for (i = 0; i < n && i < 38; i++) {
		played[i] = steps[i];
		played[i].x = (SHORT)(steps[i].x - PENWNDO->x);
		played[i].y = (SHORT)(steps[i].y - PENWNDO->y);
	}
	played[n] = played[n - 1];
	played[n].buttons = 0;
	played[n].probe = NULL;
	played[n].key = ESCKEY;
	install_driver(played[0].x, played[0].y, played, escape ? n + 1 : n);
}

/* Open the shelf at folder, play steps, and return what was chosen ("" for
 * nothing) in a static buffer. */
static const char* choose_with_steps(const char* folder, const Input_step* steps, int n,
									 Errcode* err)
{
	static char chosen[PATH_SIZE];

	chosen[0] = '\0';
	install_steps(steps, n, true);
	*err = shelf_open(folder, SHELF_KIND_FLIC, chosen, sizeof(chosen));
	remove_driver();
	return chosen;
}

/* A fixture with what loading needs: inks and a clean picture. */
static void load_fixture(void)
{
	mu_check(undo_fixture_init(1) >= Success);
	if (vl.ink == NULL) {
		attatch_inks();
	}
	dirty_file = 0;
}

static void set_stored(int ptype, const char* path, SHORT top)
{
	Vset_path p;

	memset(&p, 0, sizeof(p));
	p.scroller_top = top;
	snprintf(p.path, sizeof(p.path), "%s", path);
	mu_check(vset_set_pathinfo(ptype, &p) >= Success);
}

static void get_stored(int ptype, Vset_path* p)
{
	memset(p, 0, sizeof(*p));
	mu_check(vset_get_pathinfo(ptype, p) >= Success);
}

static void run_go_browse(const Input_step* steps, int n, bool escape)
{
	install_steps(steps, n, escape);
	go_browse();
	remove_driver();
}

/* Three 320x200 flics of 2, 3 and 4 frames, and a subfolder. */
static const char* make_abc(void)
{
	const char* dir = new_folder("abc");
	char sub[PATH_SIZE];

	write_file(dir, "a.flc", 320, 200, 2, false, false, 1);
	write_file(dir, "b.flc", 320, 200, 3, false, false, 2);
	write_file(dir, "c.flc", 320, 200, 4, false, false, 3);
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	pj_make_dir(sub);
	write_file(sub, "inside.flc", 320, 200, 5, false, false, 4);
	return dir;
}

static struct {
	int probes;
	UBYTE outline[2][4]; /* slot 1 and 2's top left outline pixel, per probe */
	UBYTE red;
} sel;

static void probe_outline(void)
{
	if (sel.probes < 4) {
		sel.red = (UBYTE)vb.screen->mc_colors[MC_RED];
		/* the outline's inner ring is the tile's frame */
		sel.outline[0][sel.probes] = index_at(2 + 62, 16);
		sel.outline[1][sel.probes] = index_at(2 + 124, 16);
		sel.probes++;
	}
}

MU_TEST(click_selects_and_double_click_loads_flic)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_outline, 0},
		{TILE_MID_X(2), TILE_MID_Y(2), 0, NULL, 0},
		{TILE_MID_X(2), TILE_MID_Y(2), MBPEN, NULL, 0},
		{TILE_MID_X(2), TILE_MID_Y(2), 0, NULL, 0},
		{PARK, PARK, 0, probe_outline, 0},
		{TILE_MID_X(3), TILE_MID_Y(3), 0, NULL, 0},
		{TILE_MID_X(3), TILE_MID_Y(3), MBPEN, NULL, 0},
		{TILE_MID_X(3), TILE_MID_Y(3), 0, NULL, 0},
		{TILE_MID_X(3), TILE_MID_Y(3), MBPEN, NULL, 0},
		{TILE_MID_X(3), TILE_MID_Y(3), 0, NULL, 0},
	};
	char want[PATH_SIZE];
	const char* dir;
	Vset_path p;

	load_fixture();
	dir = make_abc();
	snprintf(want, sizeof(want), "%s/a.flc", dir);
	set_stored(FLI_PATH, want, 0);
	memset(&sel, 0, sizeof(sel));
	run_go_browse(steps, (int)(sizeof(steps) / sizeof(steps[0])), false);

	/* sub/ is slot 0; a.flc (slot 1), the stored file, starts selected,
	 * and a click moves the outline to b.flc (slot 2) */
	mu_assert_int_eq(2, sel.probes);
	mu_assert_int_eq(sel.red, sel.outline[0][0]);
	mu_check(sel.outline[1][0] != sel.red);
	mu_check(sel.outline[0][1] != sel.red);
	mu_assert_int_eq(sel.red, sel.outline[1][1]);

	/* the double-click on c.flc loaded it and stored its path */
	snprintf(want, sizeof(want), "%s/c.flc", dir);
	get_stored(FLI_PATH, &p);
	mu_assert_string_eq(want, p.path);
	mu_assert_int_eq(4, flix.hdr.frame_count);
}

MU_TEST(keyboard_moves_selection_and_enter_loads)
{
	static const struct {
		USHORT keys[4];
		int want; /* f01 is 1 */
	} runs[] = {
		{{RARROW, RARROW, LARROW, '\r'}, 2},
		{{DARROW, RARROW, '\r', 0}, 7},
		{{DARROW, UARROW, RARROW, '\r'}, 2},
		{{PAGEDN, '\r', 0, 0}, 16},
		{{ENDKEY, '\r', 0, 0}, 25},
		{{ENDKEY, HOMEKEY, '\r', 0}, 1},
		{{PAGEDN, PAGEUP, RARROW, '\r'}, 2},
	};
	Input_step steps[6];
	char want[PATH_SIZE], sub[PATH_SIZE];
	const char* dir;
	const char* got;
	Errcode err;
	size_t r;
	int i, n;

	mu_check(undo_fixture_init(1) >= Success);
	memset(&th, 0, sizeof(th));
	dir = make_many();
	for (r = 0; r < sizeof(runs) / sizeof(runs[0]); r++) {
		memset(steps, 0, sizeof(steps));
		steps[0].x = steps[0].y = PARK;
		n = 1;
		for (i = 0; i < 4 && runs[r].keys[i] != 0; i++) {
			steps[n] = steps[0];
			steps[n].key = runs[r].keys[i];
			n++;
		}
		got = choose_with_steps(dir, steps, n, &err);
		mu_assert_int_eq(Success, err);
		snprintf(want, sizeof(want), "%s/f%02d.flc", dir, runs[r].want);
		mu_assert_string_eq(want, got);
	}

	/* Enter on a folder enters it; Enter again loads its first file */
	dir = make_abc();
	memset(steps, 0, sizeof(steps));
	for (i = 0; i < 3; i++) {
		steps[i].x = steps[i].y = PARK;
	}
	steps[1].key = HOMEKEY;
	steps[2].key = '\r';
	steps[3] = steps[0];
	steps[3].key = '\r';
	got = choose_with_steps(dir, steps, 4, &err);
	mu_assert_int_eq(Success, err);
	snprintf(sub, sizeof(sub), "%s/sub/inside.flc", dir);
	mu_assert_string_eq(sub, got);
}

MU_TEST(escape_and_cancel_load_nothing)
{
	const Input_step esc[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, RARROW},
	};
	const Input_step cancel[] = {
		{PARK, PARK, 0, NULL, RARROW},
		{CANCEL_X, CANCEL_Y, 0, NULL, 0},
		{CANCEL_X, CANCEL_Y, MBPEN, NULL, 0},
		{CANCEL_X, CANCEL_Y, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, '\r'},
	};
	char stored[PATH_SIZE];
	const char* dir;
	const char* got;
	Errcode err;
	Vset_path p;
	LONG frames;

	load_fixture();
	frames = flix.hdr.frame_count;
	dir = make_abc();
	snprintf(stored, sizeof(stored), "%s/a.flc", dir);
	set_stored(FLI_PATH, stored, 0);

	run_go_browse(esc, 2, true);
	get_stored(FLI_PATH, &p);
	mu_assert_string_eq(stored, p.path);
	mu_assert_int_eq(frames, flix.hdr.frame_count);

	/* CANCEL closes before the Enter after it is read */
	run_go_browse(cancel, 6, false);
	get_stored(FLI_PATH, &p);
	mu_assert_string_eq(stored, p.path);
	mu_assert_int_eq(frames, flix.hdr.frame_count);

	got = choose_with_steps(dir, cancel, 6, &err);
	mu_assert_int_eq(Err_abort, err);
	mu_assert_string_eq("", got);
}

MU_TEST(browse_cels_loads_a_cel)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, RARROW},
		{PARK, PARK, 0, NULL, '\r'},
	};
	char stored[PATH_SIZE], want[PATH_SIZE];
	const char* dir;
	Vset_path p;

	load_fixture();
	dir = new_folder("cels");
	write_file(dir, "one.cel", 40, 30, 2, true, false, 1);
	write_file(dir, "two.cel", 48, 32, 2, true, false, 2);
	write_file(dir, "zz.flc", 320, 200, 2, false, false, 3);
	snprintf(stored, sizeof(stored), "%s/one.cel", dir);
	set_stored(CEL_PATH, stored, 0);

	install_steps(steps, 3, false);
	mu_check(go_browse_cels() >= Success);
	remove_driver();

	snprintf(want, sizeof(want), "%s/two.cel", dir);
	get_stored(CEL_PATH, &p);
	mu_assert_string_eq(want, p.path);
	mu_check(thecel != NULL && thecel->rc != NULL);
	mu_assert_int_eq(48, thecel->rc->width);
	mu_assert_int_eq(32, thecel->rc->height);
	free_the_cel();
}

MU_TEST(reopening_returns_to_scroll_position)
{
	const Input_step down[] = {
		{PARK, PARK, 0, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, 0, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, MBPEN, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, 0, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, MBPEN, NULL, 0},
		{SCROLL_DOWN_X, SCROLL_DOWN_Y, 0, NULL, 0},
	};
	const Input_step look[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_cache, 0},
	};
	char stored[PATH_SIZE];
	const char* dir;
	Vset_path p;
	int i;

	load_fixture();
	memset(&th, 0, sizeof(th));
	dir = make_many();
	snprintf(stored, sizeof(stored), "%s/f01.flc", dir);
	set_stored(FLI_PATH, stored, 0);

	run_go_browse(down, 6, true);
	get_stored(FLI_PATH, &p);
	mu_assert_int_eq(2, p.scroller_top);
	mu_assert_string_eq(stored, p.path);

	run_go_browse(look, 3, true);
	mu_assert_int_eq(1, th.probes);
	/* rows 3 to 5 show; f01 is still selected, so its preview is read too */
	for (i = 0; i < 25; i++) {
		mu_check(th.cached[0][i] == (i >= 10 || i == 0));
	}
	get_stored(FLI_PATH, &p);
	mu_assert_int_eq(2, p.scroller_top);
	free_probe_frames();
}

/* The scroll bar's thumb, 25 entries in 5 rows: 320x200 y 24-93 at the top,
 * moving 24 pixels a row. */
#define THUMB_X 315
#define THUMB_Y 50

static int drag_thumb_to(int y)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{THUMB_X, THUMB_Y, 0, NULL, 0},
		{THUMB_X, THUMB_Y, MBPEN, NULL, 0},
		{THUMB_X, (SHORT)((THUMB_Y + y) / 2), MBPEN, NULL, 0},
		{THUMB_X, (SHORT)y, MBPEN, NULL, 0},
		{THUMB_X, (SHORT)y, 0, NULL, 0},
	};
	char stored[PATH_SIZE];
	const char* dir;
	Vset_path p;

	load_fixture();
	dir = make_many();
	snprintf(stored, sizeof(stored), "%s/f01.flc", dir);
	set_stored(FLI_PATH, stored, 0);
	run_go_browse(steps, 6, true);
	get_stored(FLI_PATH, &p);
	return p.scroller_top;
}

MU_TEST(mouse_wheel_scrolls_rows)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, (SHORT)WHEELDN},
		{PARK, PARK, 0, NULL, (SHORT)WHEELDN},
		{PARK, PARK, 0, NULL, (SHORT)WHEELDN},
		{PARK, PARK, 0, NULL, (SHORT)WHEELUP},
	};
	char stored[PATH_SIZE];
	const char* dir;
	Vset_path p;

	load_fixture();
	dir = make_many();
	snprintf(stored, sizeof(stored), "%s/f01.flc", dir);
	set_stored(FLI_PATH, stored, 0);
	/* down three ticks stops at the last row, up one comes back a row */
	run_go_browse(steps, 5, true);
	get_stored(FLI_PATH, &p);
	mu_assert_int_eq(1, p.scroller_top);
	/* the selection stays where it was */
	mu_assert_string_eq(stored, p.path);
}

MU_TEST(dragging_scroll_thumb_scrolls_rows)
{
	/* down a row, to the bottom, past the bottom, and not at all */
	mu_assert_int_eq(1, drag_thumb_to(THUMB_Y + 24));
	mu_assert_int_eq(2, drag_thumb_to(THUMB_Y + 48));
	mu_assert_int_eq(2, drag_thumb_to(190));
	mu_assert_int_eq(0, drag_thumb_to(THUMB_Y + 5));
}

/*--------------------------------------------------------------*/
/* PLACES and navigation.                                       */
/*--------------------------------------------------------------*/

/* Screen positions at 320x200: the top bar's buttons, a row of the PLACES
 * pull-down (rows are 9 high from y 16, separators 4), LOAD. */
#define BACK_X 8
#define UP_X 22
#define PLACES_BTN_X 51
#define BAR_Y 7
#define PARENT_BTN_X 80
#define LOAD_X 300
#define LOAD_Y 192
#define PLACE_X 60
#define PLACE_RECENT_Y 20
#define PLACE_DESKTOP_Y 38
/* with Home, Desktop and Documents and four path lines */
#define PLACE_PROJECTS_Y 69
#define PLACE_TOGGLE_NO_PINS_Y 100
/* with two path lines (home/projects) */
#define PLACE_PIN1_FROM_PROJECTS_Y 91
#define PLACE_TOGGLE_ONE_PIN_Y 122

static char user_dirs[SHELF_FOLDER_COUNT][PATH_SIZE];

static const char* fake_user_folder(Shelf_user_folder_kind kind)
{
	return (int)kind < SHELF_FOLDER_COUNT && user_dirs[kind][0] != '\0' ? user_dirs[kind] : NULL;
}

/* media/home with Desktop and Documents, as the user folders, and
 * projects/duck movie/flics holding two flics; returns flics. */
static const char* make_places_tree(void)
{
	static char flics[PATH_SIZE];
	const char* home = new_folder("home");
	char path[PATH_SIZE];

	snprintf(user_dirs[SHELF_FOLDER_HOME], PATH_SIZE, "%s", home);
	snprintf(user_dirs[SHELF_FOLDER_DESKTOP], PATH_SIZE, "%s/Desktop", home);
	snprintf(user_dirs[SHELF_FOLDER_DOCUMENTS], PATH_SIZE, "%s/Documents", home);
	pj_make_dir(user_dirs[SHELF_FOLDER_DESKTOP]);
	pj_make_dir(user_dirs[SHELF_FOLDER_DOCUMENTS]);
	snprintf(path, sizeof(path), "%s/projects", home);
	pj_make_dir(path);
	write_file(path, "project.flc", 320, 200, 2, false, false, 5);
	snprintf(path, sizeof(path), "%s/projects/duck movie", home);
	pj_make_dir(path);
	snprintf(flics, sizeof(flics), "%s/flics", path);
	pj_make_dir(flics);
	write_file(flics, "walk_cycle_v3.flc", 320, 200, 3, false, false, 1);
	write_file(flics, "title.flc", 320, 200, 2, false, false, 2);
	snprintf(path, sizeof(path), "%s/client acme", home);
	pj_make_dir(path);
	snprintf(path, sizeof(path), "%s/sprite library", home);
	pj_make_dir(path);
	shelf_set_user_folder_fn(fake_user_folder);
	return flics;
}

static void places_cleanup(void)
{
	shelf_set_user_folder_fn(NULL);
	memset(user_dirs, 0, sizeof(user_dirs));
	pj_delete(shelf_store_path());
}

/* What the navigation probes saw: the folder shown, "RECENT" for the
 * recent files, and in Recent the entries' names. */
static struct {
	int n;
	char folder[12][PATH_SIZE];
	int count;
	char names[4][SHELF_NAME_SIZE];
} nav;

static void probe_folder(void)
{
	const Shelf* shelf = shelf_screen_shelf();
	int i;

	if (shelf == NULL || nav.n >= 12) {
		return;
	}
	snprintf(nav.folder[nav.n++], PATH_SIZE, "%s",
			 shelf_screen_in_recent() ? "RECENT" : shelf->folder);
	nav.count = shelf->count;
	for (i = 0; i < 4; i++) {
		snprintf(nav.names[i], SHELF_NAME_SIZE, "%s", i < shelf->count ? shelf->entries[i].name : "");
	}
}

/* Open the shelf at folder and play steps (screen positions) then Escape;
 * returns what was chosen ("" for nothing). */
static const char* nav_with_steps(const char* folder, const Input_step* steps, int n)
{
	Errcode err;
	const char* got;

	memset(&nav, 0, sizeof(nav));
	got = choose_with_steps(folder, steps, n, &err);
	if (err != Success && err != Err_abort) {
		fprintf(stderr, "shelf_open failed: %d\n", (int)err);
		return "error";
	}
	return got;
}

/* Scale a step's screen position from 320x200 to scale s, PARK staying
 * off the screen. */
static Input_step scaled_step(Input_step st, int s)
{
	if (st.x != PARK) {
		st.x = (SHORT)(st.x * s);
	}
	if (st.y != PARK) {
		st.y = (SHORT)(st.y * s);
	}
	return st;
}

/* At scale s (1 at 320x200, 2 at 640x400): the places tree with three
 * pins, the shelf open at its flics, PLACES pulled down and the mouse over
 * DESKTOP; probe_shelf captures it, comparing with golden_name when that is
 * not NULL. */
static void look_at_places(int s, const char* golden_name)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PLACES_BTN_X, BAR_Y, MBPEN, NULL, 0},
		{PLACES_BTN_X, BAR_Y, 0, NULL, 0},
		{PLACE_X, PLACE_DESKTOP_Y, 0, NULL, 0},
		{PLACE_X, PLACE_DESKTOP_Y, 0, probe_shelf, 0},
		{PLACE_X, PLACE_DESKTOP_Y, 0, NULL, ESCKEY},
		{PARK, PARK, 0, NULL, 0},
	};
	enum { NSTEPS = (int)(sizeof(steps) / sizeof(steps[0])) };
	Input_step at[NSTEPS];
	Shelf_store* st = calloc(1, sizeof(*st));
	const char* home;
	const char* flics;
	char path[PATH_SIZE];
	Errcode err;
	int i;

	undo_fixture_set_screen_size(320 * s, 200 * s);
	mu_check(undo_fixture_init_size(1, 320 * s, 200 * s) >= Success);
	fix_clock();
	flics = make_places_tree();
	home = user_dirs[SHELF_FOLDER_HOME];
	snprintf(path, sizeof(path), "%s/projects/duck movie", home);
	mu_check(shelf_store_add_pin(st, path));
	snprintf(path, sizeof(path), "%s/client acme", home);
	mu_check(shelf_store_add_pin(st, path));
	snprintf(path, sizeof(path), "%s/sprite library", home);
	mu_check(shelf_store_add_pin(st, path));
	mu_check(shelf_store_save(st, NULL) >= Success);
	free(st);

	for (i = 0; i < NSTEPS; i++) {
		at[i] = scaled_step(steps[i], s);
	}
	golden_frame_free(&seen.frame);
	memset(&seen, 0, sizeof(seen));
	seen.golden = -1;
	seen.golden_name = golden_name;
	choose_with_steps(flics, at, NSTEPS, &err);
	mu_assert_int_eq(Err_abort, err);
	mu_assert_int_eq(1, seen.runs);
	places_cleanup();
	unfix_time();
}

/* The pull-down's rows at 320x200, from y 16, 9 high, with a 4 high
 * separator before the path lines, the pins and PIN THIS FOLDER:
 * RECENT HOME DESKTOP DOCUMENTS | ~/ PROJECTS/ DUCK MOVIE/ FLICS/ |
 * PINNED DUCK MOVIE CLIENT ACME SPRITE LIBRARY | + PIN THIS FOLDER. */
#define PLACES_ROWS 13
static int places_row_top(int row)
{
	return 16 + row * 9 + (row >= 4) * 4 + (row >= 8) * 4 + (row >= 12) * 4;
}

/* Pixels of colour c, and pixels unlike the pull-down's background, in
 * row's band of the pull-down. */
static void places_row_ink(const GoldenFrame* f, int row, const Rgb3* c, int* of_c, int* ink)
{
	const Rgb3 bg = mc_rgb(MC_WHITE);
	int x, y, top = places_row_top(row);

	*of_c = *ink = 0;
	for (y = top; y < top + 9; y++) {
		for (x = 32; x < 144; x++) {
			*of_c += rgb_is(f, x, y, c);
			*ink += !rgb_is(f, x, y, &bg);
		}
	}
}

MU_TEST(places_lists_user_folders_path_and_pins)
{
	Rgb3 red;
	int row, reds, ink;

	look_at_places(1, NULL);
	red = mc_rgb(MC_RED);
	/* every row has its text: the user folders, the four path lines, the
	 * three pins under PINNED, and PIN THIS FOLDER */
	for (row = 0; row < PLACES_ROWS; row++) {
		places_row_ink(&seen.frame, row, &red, &reds, &ink);
		if (ink < 10) {
			fprintf(stderr, "places row %d is empty (%d)\n", row, ink);
		}
		mu_check(ink >= 10); /* "~/" is the least */
		/* red: DESKTOP under the mouse, FLICS/ the folder shown */
		mu_check((reds > 0) == (row == 2 || row == 7));
	}
	golden_frame_free(&seen.frame);
}

/* The mockup's PLACES state, at 320x200 and 640x400. */
MU_TEST(golden_places_320x200)
{
	look_at_places(1, "places_320x200");
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
}

MU_TEST(golden_places_640x400)
{
	look_at_places(2, "places_640x400");
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
}

MU_TEST(places_jumps_to_a_path_line)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PLACES_BTN_X, BAR_Y, MBPEN, NULL, 0},
		{PLACES_BTN_X, BAR_Y, 0, NULL, 0},
		{PLACE_X, PLACE_PROJECTS_Y, 0, NULL, 0},
		{PLACE_X, PLACE_PROJECTS_Y, MBPEN, NULL, 0},
		{PLACE_X, PLACE_PROJECTS_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_folder, 0},
		/* Back returns to where PLACES was opened */
		{BACK_X, BAR_Y, MBPEN, NULL, 0},
		{BACK_X, BAR_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_folder, 0},
	};
	char want[PATH_SIZE];
	const char* flics;

	mu_check(undo_fixture_init(1) >= Success);
	flics = make_places_tree();
	nav_with_steps(flics, steps, (int)(sizeof(steps) / sizeof(steps[0])));
	mu_assert_int_eq(2, nav.n);
	snprintf(want, sizeof(want), "%s/projects", user_dirs[SHELF_FOLDER_HOME]);
	mu_assert_string_eq(want, nav.folder[0]);
	mu_assert_int_eq(2, nav.count); /* duck movie/ and project.flc */
	mu_assert_string_eq(flics, nav.folder[1]);
	places_cleanup();
}

MU_TEST(pin_and_unpin_this_folder_persist)
{
	const Input_step pin[] = {
		{PARK, PARK, 0, NULL, 0},
		{PLACES_BTN_X, BAR_Y, MBPEN, NULL, 0},
		{PLACES_BTN_X, BAR_Y, 0, NULL, 0},
		{PLACE_X, PLACE_TOGGLE_NO_PINS_Y, 0, NULL, 0},
		{PLACE_X, PLACE_TOGGLE_NO_PINS_Y, MBPEN, NULL, 0},
		{PLACE_X, PLACE_TOGGLE_NO_PINS_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_folder, 0},
	};
	const Input_step go_pin[] = {
		{PARK, PARK, 0, NULL, 0},
		{PLACES_BTN_X, BAR_Y, MBPEN, NULL, 0},
		{PLACES_BTN_X, BAR_Y, 0, NULL, 0},
		{PLACE_X, PLACE_PIN1_FROM_PROJECTS_Y, 0, NULL, 0},
		{PLACE_X, PLACE_PIN1_FROM_PROJECTS_Y, MBPEN, NULL, 0},
		{PLACE_X, PLACE_PIN1_FROM_PROJECTS_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_folder, 0},
	};
	const Input_step unpin[] = {
		{PARK, PARK, 0, NULL, 0},
		{PLACES_BTN_X, BAR_Y, MBPEN, NULL, 0},
		{PLACES_BTN_X, BAR_Y, 0, NULL, 0},
		{PLACE_X, PLACE_TOGGLE_ONE_PIN_Y, 0, NULL, 0},
		{PLACE_X, PLACE_TOGGLE_ONE_PIN_Y, MBPEN, NULL, 0},
		{PLACE_X, PLACE_TOGGLE_ONE_PIN_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_folder, 0},
	};
	Shelf_store* st = calloc(1, sizeof(*st));
	const char* flics;
	char projects[PATH_SIZE];

	mu_check(undo_fixture_init(1) >= Success);
	flics = make_places_tree();
	snprintf(projects, sizeof(projects), "%s/projects", user_dirs[SHELF_FOLDER_HOME]);

	/* pinning the folder shown keeps the shelf there and saves the pin */
	nav_with_steps(flics, pin, 7);
	mu_assert_int_eq(1, nav.n);
	mu_assert_string_eq(flics, nav.folder[0]);
	mu_check(shelf_store_load(st, NULL) >= Success);
	mu_assert_int_eq(1, st->pin_count);
	mu_assert_string_eq(flics, st->pin[0]);

	/* opened elsewhere, the pin is listed and goes to the folder */
	nav_with_steps(projects, go_pin, 7);
	mu_assert_int_eq(1, nav.n);
	mu_assert_string_eq(flics, nav.folder[0]);

	/* in the pinned folder the row unpins it */
	nav_with_steps(flics, unpin, 7);
	mu_assert_int_eq(1, nav.n);
	mu_assert_string_eq(flics, nav.folder[0]);
	mu_check(shelf_store_load(st, NULL) >= Success);
	mu_assert_int_eq(0, st->pin_count);
	free(st);
	places_cleanup();
}

MU_TEST(recent_shows_recent_files_and_loads_one)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PLACES_BTN_X, BAR_Y, MBPEN, NULL, 0},
		{PLACES_BTN_X, BAR_Y, 0, NULL, 0},
		{PLACE_X, PLACE_RECENT_Y, 0, NULL, 0},
		{PLACE_X, PLACE_RECENT_Y, MBPEN, NULL, 0},
		{PLACE_X, PLACE_RECENT_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_folder, RARROW},
		{LOAD_X, LOAD_Y, MBPEN, NULL, 0},
		{LOAD_X, LOAD_Y, 0, NULL, 0},
	};
	Shelf_store* st = calloc(1, sizeof(*st));
	char a[PATH_SIZE], inside[PATH_SIZE], missing[PATH_SIZE], dir[PATH_SIZE];
	const char* got;

	mu_check(undo_fixture_init(1) >= Success);
	snprintf(dir, sizeof(dir), "%s", make_abc());
	make_places_tree();
	snprintf(a, sizeof(a), "%s/a.flc", dir);
	snprintf(inside, sizeof(inside), "%s/sub/inside.flc", dir);
	snprintf(missing, sizeof(missing), "%s/missing.flc", dir);
	shelf_store_add_recent(st, inside);
	shelf_store_add_recent(st, missing);
	shelf_store_add_recent(st, a);
	mu_check(shelf_store_save(st, NULL) >= Success);
	free(st);

	got = nav_with_steps(user_dirs[SHELF_FOLDER_HOME], steps,
						 (int)(sizeof(steps) / sizeof(steps[0])));
	mu_assert_int_eq(1, nav.n);
	mu_assert_string_eq("RECENT", nav.folder[0]);
	/* newest first, the missing file left out, each named from its file */
	mu_assert_int_eq(2, nav.count);
	mu_assert_string_eq("a.flc", nav.names[0]);
	mu_assert_string_eq("inside.flc", nav.names[1]);
	/* LOAD chose the second */
	mu_assert_string_eq(inside, got);
	places_cleanup();
}

MU_TEST(back_up_and_path_buttons_navigate)
{
	char sub[PATH_SIZE], media[PATH_SIZE];
	Input_step steps[20];
	const char* dir;
	int n = 0, cur_x;

	mu_check(undo_fixture_init(1) >= Success);
	dir = make_abc();
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	snprintf(media, sizeof(media), "%s/" SHELF_FIXTURE_PARENT, undo_fixture_dir());
	/* in abc the path buttons read MEDIA (5 characters) and ABC */
	cur_x = 76 + (5 * 6 + 8) + 6 + 2 + 4;

	memset(steps, 0, sizeof(steps));
#define CLICK(px, py)                                                                            \
	steps[n].x = (SHORT)(px), steps[n].y = (SHORT)(py), steps[n++].buttons = MBPEN;             \
	steps[n].x = (SHORT)(px), steps[n].y = (SHORT)(py), n++
#define LOOK(k) steps[n].x = PARK, steps[n].y = PARK, steps[n].probe = probe_folder, steps[n++].key = (k)
	steps[n].x = steps[n].y = PARK;
	n++;
	CLICK(UP_X, BAR_Y);           /* abc */
	LOOK(0);
	CLICK(BACK_X, BAR_Y);         /* sub */
	LOOK('\b');                   /* Backspace: abc */
	LOOK(0);
	CLICK(PARENT_BTN_X, BAR_Y);   /* media */
	LOOK(0);
	CLICK(BACK_X, BAR_Y);         /* abc */
	LOOK(0);
	CLICK(cur_x, BAR_Y);          /* abc again, not remembered */
	LOOK(0);
	CLICK(BACK_X, BAR_Y);         /* sub */
	LOOK(0);
#undef CLICK
#undef LOOK
	nav_with_steps(sub, steps, n);
	mu_assert_int_eq(7, nav.n);
	mu_assert_string_eq(dir, nav.folder[0]);
	mu_assert_string_eq(sub, nav.folder[1]);
	mu_assert_string_eq(dir, nav.folder[2]);
	mu_assert_string_eq(media, nav.folder[3]);
	mu_assert_string_eq(dir, nav.folder[4]);
	mu_assert_string_eq(dir, nav.folder[5]);
	mu_assert_string_eq(sub, nav.folder[6]);
	places_cleanup();
}

MU_TEST(path_over_66_characters_opens_and_loads)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, '\r'},
	};
	char stored[PATH_SIZE], folder[PATH_SIZE];
	Vset_path p;

	load_fixture();
	mu_check(shelf_fixture_make() >= Success);
	snprintf(folder, sizeof(folder), "%s", shelf_fixture_path(SHELF_FIXTURE_LONG_DIR));
	mu_check(strlen(folder) > 66);
	snprintf(stored, sizeof(stored), "%s/deep.flc", folder);
	set_stored(FLI_PATH, stored, 0);

	run_go_browse(steps, 2, false);
	get_stored(FLI_PATH, &p);
	mu_assert_string_eq(stored, p.path);
	mu_assert_int_eq(2, flix.hdr.frame_count);
	mu_assert_int_eq(64, flix.hdr.width);
	mu_assert_int_eq(48, flix.hdr.height);
}

static char home_dir[PATH_SIZE];

static const char* fake_home(Shelf_user_folder_kind kind)
{
	return kind == SHELF_FOLDER_HOME ? home_dir : NULL;
}

MU_TEST(missing_start_folder_falls_back_to_parent)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, '\r'},
	};
	char stored[PATH_SIZE], got[PATH_SIZE], want[PATH_SIZE];
	const char* dir;
	Vset_path p;

	load_fixture();
	dir = make_abc();

	/* a stored file's folder; a folder itself; the nearest parent */
	snprintf(stored, sizeof(stored), "%s/b.flc", dir);
	mu_check(shelf_start_folder(got, sizeof(got), stored) >= Success);
	mu_assert_string_eq(dir, got);
	snprintf(stored, sizeof(stored), "%s/sub", dir);
	mu_check(shelf_start_folder(got, sizeof(got), stored) >= Success);
	mu_assert_string_eq(stored, got);
	snprintf(stored, sizeof(stored), "%s/gone/also gone/x.flc", dir);
	mu_check(shelf_start_folder(got, sizeof(got), stored) >= Success);
	mu_assert_string_eq(dir, got);

	/* nothing stored: Home */
	snprintf(home_dir, sizeof(home_dir), "%s/sub", dir);
	shelf_set_user_folder_fn(fake_home);
	mu_check(shelf_start_folder(got, sizeof(got), "") >= Success);
	shelf_set_user_folder_fn(NULL);
	mu_assert_string_eq(home_dir, got);

	/* Browse opens at the parent and loads from it */
	snprintf(stored, sizeof(stored), "%s/gone/x.flc", dir);
	set_stored(FLI_PATH, stored, 0);
	run_go_browse(steps, 2, false);
	snprintf(want, sizeof(want), "%s/a.flc", dir);
	get_stored(FLI_PATH, &p);
	mu_assert_string_eq(want, p.path);
	mu_assert_int_eq(2, flix.hdr.frame_count);
}

/*--------------------------------------------------------------*/
/* FIND and SORT.                                               */
/*--------------------------------------------------------------*/

#define FIND_BTN_X 229
#define SORT_BTN_X 283
/* the SORT pull-down's rows: NAME, DATE, SIZE, FRAMES */
#define SORT_ROW_Y(k) (14 + 2 + (k) * 9 + 4)

/* What the grid probes saw: what the grid showed, the selection, whether
 * FIND was open, and SORT's label. */
static struct {
	int n;
	struct {
		int count;
		char names[8][SHELF_NAME_SIZE];
		char selected[SHELF_NAME_SIZE];
		bool finding;
		char sort[16];
	} at[8];
} grid;

static void probe_grid(void)
{
	const Shelf_entry* e;
	int i;

	if (grid.n >= 8) {
		return;
	}
	grid.at[grid.n].count = shelf_screen_shown_count();
	for (i = 0; i < 8; i++) {
		e = shelf_screen_shown(i);
		snprintf(grid.at[grid.n].names[i], SHELF_NAME_SIZE, "%s", e != NULL ? e->name : "");
	}
	e = shelf_screen_selected();
	snprintf(grid.at[grid.n].selected, SHELF_NAME_SIZE, "%s", e != NULL ? e->name : "");
	grid.at[grid.n].finding = shelf_screen_finding();
	snprintf(grid.at[grid.n].sort, 16, "%s", shelf_screen_sort_label());
	grid.n++;
}

/* Six flics as in the mockup's FIND, one of them matching "walk". */
static const char* make_find_folder(void)
{
	static const char* names[] = {"intro.flc",          "jump.flc", "run_fast.flc",
								  "sky_loop.flc",       "title.flc", "walk_cycle_v3.flc"};
	const char* dir = new_folder("find");
	int i;

	for (i = 0; i < 6; i++) {
		write_file(dir, names[i], 320, 200, 2, false, false, i + 1);
	}
	return dir;
}

/* Append steps typing text, each key on its own step at PARK. */
static int type_text(Input_step* steps, int n, const char* text)
{
	for (; *text != '\0'; text++, n++) {
		memset(&steps[n], 0, sizeof(steps[n]));
		steps[n].x = steps[n].y = PARK;
		steps[n].key = (USHORT)(unsigned char)*text;
	}
	return n;
}

static int add_step(Input_step* steps, int n, int x, int y, LONG buttons, void (*probe)(void),
					USHORT key)
{
	steps[n].x = (SHORT)x;
	steps[n].y = (SHORT)y;
	steps[n].buttons = buttons;
	steps[n].probe = probe;
	steps[n].key = key;
	return n + 1;
}

/* Steps choosing SORT row k. */
static int choose_sort(Input_step* steps, int n, int k)
{
	n = add_step(steps, n, SORT_BTN_X, BAR_Y, MBPEN, NULL, 0);
	n = add_step(steps, n, SORT_BTN_X, BAR_Y, 0, NULL, 0);
	n = add_step(steps, n, SORT_BTN_X, SORT_ROW_Y(k), 0, NULL, 0);
	n = add_step(steps, n, SORT_BTN_X, SORT_ROW_Y(k), MBPEN, NULL, 0);
	n = add_step(steps, n, SORT_BTN_X, SORT_ROW_Y(k), 0, NULL, 0);
	return add_step(steps, n, PARK, PARK, 0, NULL, 0);
}

/* Open the shelf at folder, play steps then Escape, recording the probes
 * in grid; returns shelf_open's result and the choice in chosen. */
static Errcode grid_with_steps(const char* folder, const Input_step* steps, int n,
							   const char** chosen)
{
	Errcode err;
	const char* got;

	memset(&grid, 0, sizeof(grid));
	got = choose_with_steps(folder, steps, n, &err);
	if (chosen != NULL) {
		*chosen = got;
	}
	return err;
}

MU_TEST(typing_starts_find_and_filters)
{
	Input_step steps[24];
	char want[PATH_SIZE];
	const char* dir;
	const char* got;
	int n = 0;

	mu_check(undo_fixture_init(1) >= Success);
	pj_delete(shelf_store_path());
	dir = make_find_folder();

	/* typing opens FIND; each key narrows; Backspace widens again */
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 'W');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 'a');
	n = type_text(steps, n, "lkx");
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, '\b');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	n = add_step(steps, n, PARK, PARK, 0, NULL, ESCKEY); /* closes FIND */
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(4, grid.n);
	mu_check(!grid.at[0].finding);
	mu_assert_int_eq(6, grid.at[0].count);
	/* "w": one name holds a w, and is selected */
	mu_check(grid.at[1].finding);
	mu_assert_int_eq(1, grid.at[1].count);
	mu_assert_string_eq("walk_cycle_v3.flc", grid.at[1].names[0]);
	mu_assert_string_eq("walk_cycle_v3.flc", grid.at[1].selected);
	/* "walkx" matches nothing, Backspace gives "walk" */
	mu_assert_int_eq(0, grid.at[2].count);
	mu_assert_string_eq("", grid.at[2].selected);
	mu_assert_int_eq(1, grid.at[3].count);
	mu_assert_string_eq("walk_cycle_v3.flc", grid.at[3].selected);

	/* FIND's button opens it too; "t" matches three, "ti" one */
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = add_step(steps, n, FIND_BTN_X, BAR_Y, MBPEN, NULL, 0);
	n = add_step(steps, n, FIND_BTN_X, BAR_Y, 0, NULL, 0);
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 't');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 'i');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	n = add_step(steps, n, PARK, PARK, 0, NULL, ESCKEY);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(3, grid.n);
	mu_check(grid.at[0].finding);
	mu_assert_int_eq(6, grid.at[0].count);
	mu_assert_int_eq(3, grid.at[1].count); /* intro, run_fast, title */
	mu_assert_string_eq("intro.flc", grid.at[1].selected);
	mu_assert_int_eq(1, grid.at[2].count);
	mu_assert_string_eq("title.flc", grid.at[2].selected);

	/* Enter loads the selected match */
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = type_text(steps, n, "run");
	n = add_step(steps, n, PARK, PARK, 0, NULL, '\r');
	mu_assert_int_eq(Success, grid_with_steps(dir, steps, n, &got));
	snprintf(want, sizeof(want), "%s/run_fast.flc", dir);
	mu_assert_string_eq(want, got);
}

/* At scale s: the six-flic FIND folder with "walk" typed; probe_shelf
 * captures it, comparing with golden_name when that is not NULL. */
static void look_at_find(int s, const char* golden_name)
{
	Input_step steps[12];
	const char* dir;
	int n = 0;

	undo_fixture_set_screen_size(320 * s, 200 * s);
	mu_check(undo_fixture_init_size(1, 320 * s, 200 * s) >= Success);
	pj_delete(shelf_store_path());
	fix_clock();
	dir = make_find_folder();
	golden_frame_free(&seen.frame);
	memset(&seen, 0, sizeof(seen));
	seen.golden = -1;
	seen.golden_name = golden_name;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = type_text(steps, n, "walk");
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = add_step(steps, n, PARK, PARK, 0, probe_shelf, ESCKEY);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, seen.runs);
	unfix_time();
}

MU_TEST(find_shows_n_of_m)
{
	Rgb3 red;

	look_at_find(1, NULL);
	/* the field's red frame where the path buttons were, the cursor after
	 * "FIND: WALK" */
	red = mc_rgb(MC_RED);
	mu_check(rgb_is(&seen.frame, 76, 2, &red));
	mu_check(rgb_is(&seen.frame, 243, 11, &red));
	mu_check(rgb_is(&seen.frame, 76 + 4 + 10 * 6 + 2, 7, &red));
	golden_frame_free(&seen.frame);
}

/* The mockup's FIND state, at 320x200 and 640x400. */
MU_TEST(golden_find_320x200)
{
	look_at_find(1, "find_320x200");
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
}

MU_TEST(golden_find_640x400)
{
	look_at_find(2, "find_640x400");
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
}

MU_TEST(escape_clears_find)
{
	Input_step steps[16];
	const char* dir;
	int n = 0;

	mu_check(undo_fixture_init(1) >= Success);
	pj_delete(shelf_store_path());
	dir = make_find_folder();
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = type_text(steps, n, "sky");
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, ESCKEY);
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	/* a second Escape (added by the helper) closes the shelf */
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(2, grid.n);
	mu_check(grid.at[0].finding);
	mu_assert_int_eq(1, grid.at[0].count);
	/* everything shows again, the match still selected */
	mu_check(!grid.at[1].finding);
	mu_assert_int_eq(6, grid.at[1].count);
	mu_assert_string_eq("intro.flc", grid.at[1].names[0]);
	mu_assert_string_eq("sky_loop.flc", grid.at[1].selected);
}

/* A folder, and four flics whose name, date, size and frame orders all
 * differ: alpha is first by name, delta the newest, charlie the largest
 * file and bravo has the most frames. */
static const char* make_sort_folder(void)
{
	static const struct {
		const char* name;
		int w, h, frames;
		long age;
	} files[] = {
		{"alpha.flc", 32, 20, 2, 3000},
		{"bravo.flc", 32, 20, 12, 2000},
		{"charlie.flc", 320, 200, 3, 1000},
		{"delta.flc", 64, 40, 4, 0},
	};
	const char* dir = new_folder("sorts");
	char path[PATH_SIZE];
	struct utimbuf t;
	size_t i;

	for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		write_file(dir, files[i].name, files[i].w, files[i].h, files[i].frames, false, false,
				   (int)i + 1);
		snprintf(path, sizeof(path), "%s/%s", dir, files[i].name);
		t.actime = t.modtime = FIXED_MTIME - files[i].age;
		if (utime(path, &t) != 0) {
			fprintf(stderr, "cannot set the time of %s\n", path);
		}
	}
	snprintf(path, sizeof(path), "%s/zz folder", dir);
	pj_make_dir(path);
	return dir;
}

MU_TEST(sort_menu_reorders_grid)
{
	static const struct {
		const char* label;
		const char* order[5];
	} want[] = {
		{"SORT:NAME", {"zz folder", "alpha.flc", "bravo.flc", "charlie.flc", "delta.flc"}},
		{"SORT:DATE", {"zz folder", "delta.flc", "charlie.flc", "bravo.flc", "alpha.flc"}},
		{"SORT:SIZE", {"zz folder", "charlie.flc", NULL, NULL, NULL}},
		{"SORT:FRAMES", {"zz folder", "bravo.flc", "delta.flc", "charlie.flc", "alpha.flc"}},
	};
	Input_step steps[24];
	const char* dir;
	int k, i, n;
	int64_t last;
	Shelf probe_list;

	mu_check(undo_fixture_init(1) >= Success);
	dir = make_sort_folder();
	shelf_init(&probe_list);
	mu_check(shelf_list(&probe_list, dir) >= Success);
	for (k = 3; k >= 0; k--) { /* FRAMES first, so NAME is a change too */
		pj_delete(shelf_store_path());
		n = 0;
		n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
		if (k == 0) {
			n = choose_sort(steps, n, 3);
		}
		n = choose_sort(steps, n, k);
		n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
		mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
		mu_assert_int_eq(1, grid.n);
		mu_assert_string_eq(want[k].label, grid.at[0].sort);
		mu_assert_int_eq(5, grid.at[0].count);
		for (i = 0; i < 5; i++) {
			if (want[k].order[i] != NULL) {
				mu_assert_string_eq(want[k].order[i], grid.at[0].names[i]);
			}
		}
		if (k == 2) { /* sizes fall from charlie on */
			last = INT64_MAX;
			for (i = 1; i < 5; i++) {
				int j;

				for (j = 0; j < probe_list.count; j++) {
					if (strcmp(probe_list.entries[j].name, grid.at[0].names[i]) == 0) {
						mu_check(probe_list.entries[j].size <= last);
						last = probe_list.entries[j].size;
					}
				}
			}
		}
	}

	/* FIND and SORT together: the matches, in the new order */
	pj_delete(shelf_store_path());
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = type_text(steps, n, "a");
	n = choose_sort(steps, n, 1);
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, ESCKEY);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, grid.n);
	mu_check(grid.at[0].finding);
	mu_assert_int_eq(4, grid.at[0].count); /* delta, charlie, bravo, alpha */
	mu_assert_string_eq("delta.flc", grid.at[0].names[0]);
	mu_assert_string_eq("alpha.flc", grid.at[0].names[3]);
	mu_assert_string_eq("delta.flc", grid.at[0].selected);
	shelf_free(&probe_list);

	/* the pull-down, drawn as PLACES is, with DATE (kept from the run
	 * above) red */
	fix_clock();
	golden_frame_free(&seen.frame);
	memset(&seen, 0, sizeof(seen));
	seen.golden = -1;
	seen.golden_name = "sort_320x200";
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = add_step(steps, n, SORT_BTN_X, BAR_Y, MBPEN, NULL, 0);
	n = add_step(steps, n, SORT_BTN_X, BAR_Y, 0, NULL, 0);
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = add_step(steps, n, PARK, PARK, 0, probe_shelf, ESCKEY); /* closes the pull-down */
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, seen.runs);
	mu_assert_int_eq(0, seen.golden);
	golden_frame_free(&seen.frame);
	unfix_time();
	pj_delete(shelf_store_path());
}

MU_TEST(sort_choice_survives_reopening)
{
	Input_step steps[16];
	Shelf_store* st = calloc(1, sizeof(*st));
	const char* dir;
	int n = 0;

	mu_check(undo_fixture_init(1) >= Success);
	pj_delete(shelf_store_path());
	dir = make_sort_folder();
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = choose_sort(steps, n, 1);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_check(shelf_store_load(st, NULL) >= Success);
	mu_assert_int_eq(SHELF_SORT_DATE, st->sort);

	/* opened again, SORT reads DATE and the grid is by date */
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, grid.n);
	mu_assert_string_eq("SORT:DATE", grid.at[0].sort);
	mu_assert_string_eq("delta.flc", grid.at[0].names[1]);

	/* recents and pins written afterwards keep it */
	{
		char path[PATH_SIZE];

		snprintf(path, sizeof(path), "%s/alpha.flc", dir);
		mu_check(shelf_store_record_recent(path) >= Success);
	}
	mu_check(shelf_store_load(st, NULL) >= Success);
	mu_assert_int_eq(SHELF_SORT_DATE, st->sort);
	free(st);
	pj_delete(shelf_store_path());
}


/*--------------------------------------------------------------*/
/* Preview and PLAY.                                            */
/*--------------------------------------------------------------*/

/* The fixture's flics play at 71 milliseconds a frame. */
#define FIXTURE_SPEED 71

/* The preview box inside its frame, and the scrub bar, at 320x200. */
#define PREVIEW_X 4
#define PREVIEW_Y 156
#define PREVIEW_W 64
#define PREVIEW_H 40
#define SCRUB_X0 73
#define SCRUB_W 245
#define SCRUB_Y 181
#define PLAY_X 88
#define PLAY_Y 192

/* x on the scrub bar for frame of frames. */
static int scrub_at(int frame, int frames)
{
	return SCRUB_X0 + frame * (SCRUB_W - 2) / (frames - 1);
}

/* What the preview probes saw, one record per probe; each probe then sets
 * the preview's clock to its entry in pv.clock. */
#define PV_MAX 12
static struct {
	int probes;
	int frame[PV_MAX];    /* shelf_screen_preview_frame() */
	int position[PV_MAX]; /* shelf_screen_preview_position() */
	bool playing[PV_MAX];
	/* Compared for identity only: the shelf frees its entries when
	 * shelf_open returns, so read names from selected_name. */
	const Shelf_entry* selected[PV_MAX];
	char selected_name[PV_MAX][SHELF_NAME_SIZE];
	long clock[PV_MAX]; /* 0: leave the clock */
	GoldenFrame frames[PV_MAX];
	bool capture;
	const char* golden[PV_MAX]; /* checked when set */
	int golden_result[PV_MAX];
	/* during full-screen PLAY */
	uint32_t table[PJ_PRESENT_TABLE_SIZE];
	Rgb3 ctab[COLORS];
	UBYTE centre_class;
} pv;

static void probe_preview(void)
{
	int n = pv.probes;

	if (n >= PV_MAX) {
		return;
	}
	pv.frame[n] = shelf_screen_preview_frame();
	pv.position[n] = shelf_screen_preview_position();
	pv.playing[n] = shelf_screen_preview_playing();
	pv.selected[n] = shelf_screen_selected();
	snprintf(pv.selected_name[n], SHELF_NAME_SIZE, "%s",
			 pv.selected[n] != NULL ? pv.selected[n]->name : "");
	if (pv.capture) {
		golden_capture_screen(&pv.frames[n]);
	}
	if (pv.golden[n] != NULL) {
		pv.golden_result[n] = shelf_golden_check_screen(pv.golden[n]);
	}
	if (pv.clock[n] != 0) {
		shelf_screen_set_millis(true, pv.clock[n]);
	}
	pv.probes++;
}

static void reset_pv(void)
{
	int i;

	for (i = 0; i < PV_MAX; i++) {
		golden_frame_free(&pv.frames[i]);
	}
	memset(&pv, 0, sizeof(pv));
}

/* Do two captures differ inside the 320x200 box x,y,w,h? */
static bool differ_in(const GoldenFrame* a, const GoldenFrame* b, int x, int y, int w, int h)
{
	int i, j;

	for (j = y; j < y + h; j++) {
		for (i = x; i < x + w; i++) {
			size_t at = ((size_t)j * a->width + i) * 3;

			if (memcmp(a->rgb + at, b->rgb + at, 3) != 0) {
				return true;
			}
		}
	}
	return false;
}

/* A folder holding one flic, play.flc, of frames frames (or a cel). */
static const char* make_play_folder(const char* name, int frames, bool cel)
{
	const char* dir = new_folder(name);

	write_file(dir, cel ? "play.cel" : "play.flc", 64, 40, frames, cel, false, 4);
	return dir;
}

MU_TEST(preview_advances_at_flic_speed)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
	};
	const long t0 = START_MILLIS, s = FIXTURE_SPEED;
	const char* dir;

	mu_check(undo_fixture_init(1) >= Success);
	dir = make_play_folder("speed", 3, false);
	reset_pv();
	pv.capture = true;
	/* Each probe sees what the poll before it did, then sets the clock for
	 * the next poll: one tick short of a frame, a frame, and so on. */
	pv.clock[0] = t0 + s - 1;
	pv.clock[1] = t0 + s;
	pv.clock[2] = t0 + 2 * s - 1;
	pv.clock[3] = t0 + 2 * s;
	pv.clock[4] = t0 + 3 * s;
	pv.clock[5] = t0 + 3 * s + 2;
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, 9));
	mu_assert_int_eq(7, pv.probes);

	/* opened playing, at the first frame */
	mu_check(pv.playing[0]);
	mu_assert_int_eq(0, pv.position[0]);
	mu_assert_int_eq(0, pv.frame[0]);
	/* one tick short of the speed: still the first */
	mu_assert_int_eq(0, pv.position[1]);
	mu_assert_int_eq(0, pv.frame[1]);
	/* at the speed, the second, decoded and shown */
	mu_assert_int_eq(1, pv.position[2]);
	mu_assert_int_eq(1, pv.frame[2]);
	mu_check(differ_in(&pv.frames[0], &pv.frames[2], PREVIEW_X, PREVIEW_Y, PREVIEW_W,
					   PREVIEW_H));
	mu_assert_int_eq(1, pv.frame[3]);
	mu_assert_int_eq(2, pv.frame[4]);
	/* after the last frame, round to the first (from the cache again) */
	mu_assert_int_eq(0, pv.position[5]);
	mu_assert_int_eq(0, pv.frame[5]);
	mu_check(!differ_in(&pv.frames[0], &pv.frames[5], PREVIEW_X, PREVIEW_Y, PREVIEW_W,
						PREVIEW_H));
	/* a frame's time has not passed again */
	mu_assert_int_eq(0, pv.frame[6]);
	mu_check(pv.playing[6]);
	reset_pv();
}

MU_TEST(scrub_sets_frame_and_pauses)
{
	const int n = 5;
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		/* a click on frame 3 */
		{(SHORT)scrub_at(3, n), SCRUB_Y, MBPEN, NULL, 0},
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, NULL, 0},
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, probe_preview, 0},
		/* paused: time passes and it stays */
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, probe_preview, 0},
		/* Right and Left step frames with the strip in focus */
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, NULL, RARROW},
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, probe_preview, LARROW},
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, NULL, LARROW},
		{(SHORT)scrub_at(3, n), SCRUB_Y, 0, probe_preview, 0},
		/* a drag from frame 4 to frame 1 */
		{(SHORT)scrub_at(4, n), SCRUB_Y, MBPEN, NULL, 0},
		{(SHORT)scrub_at(4, n), SCRUB_Y, MBPEN, probe_preview, 0},
		{(SHORT)scrub_at(1, n), SCRUB_Y, MBPEN, NULL, 0},
		{(SHORT)scrub_at(1, n), SCRUB_Y, 0, NULL, 0},
		{(SHORT)scrub_at(1, n), SCRUB_Y, 0, probe_preview, 0},
	};
	const char* dir;

	mu_check(undo_fixture_init(1) >= Success);
	dir = new_folder("scrub");
	write_file(dir, "a scrub.flc", 64, 40, n, false, false, 4);
	write_file(dir, "b other.flc", 64, 40, 2, false, false, 5);
	reset_pv();
	pv.clock[1] = START_MILLIS + 10 * FIXTURE_SPEED;
	mu_assert_int_eq(Err_abort,
					 open_with_steps(dir, steps, (int)(sizeof(steps) / sizeof(steps[0]))));
	mu_assert_int_eq(7, pv.probes);

	mu_check(pv.playing[0]);
	mu_assert_int_eq(0, pv.position[0]);
	/* the click set frame 3, shown, and paused */
	mu_assert_int_eq(3, pv.position[1]);
	mu_assert_int_eq(3, pv.frame[1]);
	mu_check(!pv.playing[1]);
	mu_assert_int_eq(3, pv.frame[2]);
	mu_check(!pv.playing[2]);
	/* Right, then Left twice: frames, not the selection, moved */
	mu_assert_int_eq(4, pv.frame[3]);
	mu_assert_int_eq(2, pv.frame[4]);
	mu_check(pv.selected[4] == pv.selected[0]);
	mu_assert_string_eq("a scrub.flc", pv.selected_name[4]);
	/* the drag followed the mouse and stopped on frame 1 */
	mu_assert_int_eq(4, pv.frame[5]);
	mu_assert_int_eq(1, pv.frame[6]);
	mu_assert_int_eq(1, pv.position[6]);
	mu_check(!pv.playing[6]);
	reset_pv();
}

MU_TEST(cel_preview_does_not_animate)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
	};
	Shelf_entry e;
	const char* dir;

	memset(&e, 0, sizeof(e));
	e.kind = SHELF_KIND_FLIC;
	e.frames = 3;
	mu_check(shelf_preview_animates(&e));
	e.kind = SHELF_KIND_CEL; /* a cel of three frames is still a cel */
	mu_check(!shelf_preview_animates(&e));
	e.kind = SHELF_KIND_FLIC;
	e.frames = 1;
	mu_check(!shelf_preview_animates(&e));
	e.frames = 3;
	e.is_folder = true;
	mu_check(!shelf_preview_animates(&e));
	e.is_folder = false;
	e.unreadable = true;
	mu_check(!shelf_preview_animates(&e));
	mu_check(!shelf_preview_animates(NULL));

	/* on the shelf, time passes and the cel stays on its first frame */
	mu_check(undo_fixture_init(1) >= Success);
	dir = make_play_folder("cel", 3, true);
	reset_pv();
	pv.capture = true;
	pv.clock[0] = START_MILLIS + 5 * FIXTURE_SPEED;
	pv.clock[1] = START_MILLIS + 9 * FIXTURE_SPEED;
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, 4));
	mu_assert_int_eq(3, pv.probes);
	mu_assert_string_eq("play.cel", pv.selected_name[0]);
	mu_check(!pv.playing[0] && !pv.playing[2]);
	mu_assert_int_eq(0, pv.position[2]);
	mu_assert_int_eq(0, pv.frame[2]);
	mu_check(!differ_in(&pv.frames[0], &pv.frames[2], 0, 0, 320, 200));
	reset_pv();
}

static void probe_full_play(void)
{
	memcpy(pv.table, pj_present_table(), sizeof(pv.table));
	memcpy(pv.ctab, vb.screen->wndo.cmap->ctab, sizeof(pv.ctab));
	pv.centre_class = class_at(160, 100);
	probe_preview();
}

MU_TEST(full_screen_play_returns_and_restores_palette)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		/* a click on the preview plays full screen ... */
		{PREVIEW_X + 30, PREVIEW_Y + 20, MBPEN, NULL, 0},
		{PREVIEW_X + 30, PREVIEW_Y + 20, 0, NULL, 0},
		{PREVIEW_X + 30, PREVIEW_Y + 20, 0, probe_full_play, 0},
		/* ... until a click (off the screen, so no cursor shows) */
		{PARK, PARK, MBPEN, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		/* the right button on PLAY plays full screen too, until a key */
		{PLAY_X, PLAY_Y, MBRIGHT, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, NULL, ' '},
		{PARK, PARK, 0, probe_preview, 0},
	};
	Rgb3 ctab[COLORS];
	uint32_t before[PJ_PRESENT_TABLE_SIZE];
	unsigned long sum;
	const char* dir;
	int i;

	mu_check(undo_fixture_init(1) >= Success);
	dir = make_play_folder("full", 3, false);
	undo_fixture_draw_pattern(5);
	for (i = 0; i < COLORS; i++) { /* a palette unlike the flic's */
		vb.pencel->cmap->ctab[i].r = (UBYTE)(255 - i);
		vb.pencel->cmap->ctab[i].g = (UBYTE)(i * 7);
		vb.pencel->cmap->ctab[i].b = (UBYTE)(i * 13);
	}
	see_cmap();
	memcpy(ctab, vb.pencel->cmap->ctab, sizeof(ctab));
	sum = undo_fixture_checksum();
	memcpy(before, pj_present_table(), sizeof(before));

	reset_pv();
	pv.capture = true;
	mu_assert_int_eq(Err_abort,
					 open_with_steps(dir, steps, (int)(sizeof(steps) / sizeof(steps[0]))));
	mu_assert_int_eq(5, pv.probes);

	/* while playing: the flic's colours in the picture palette, its
	 * pixels picture pixels in the middle of the screen */
	mu_check(memcmp(pv.ctab, ctab, sizeof(ctab)) != 0);
	mu_check(memcmp(pv.table, before, 256 * sizeof(uint32_t)) != 0);
	mu_assert_int_eq(PJ_CLASS_PIC, pv.centre_class);
	mu_check(differ_in(&pv.frames[0], &pv.frames[1], 0, 0, 320, 200));
	/* the click ended it: the shelf is back as it was */
	mu_check(!differ_in(&pv.frames[0], &pv.frames[2], 0, 0, 320, 200));
	/* the right button on PLAY played it full screen, and a key ended it */
	mu_check(differ_in(&pv.frames[0], &pv.frames[3], 0, 0, 320, 200));
	mu_check(!differ_in(&pv.frames[0], &pv.frames[4], 0, 0, 320, 200));

	/* after: palette, picture and both tables as they were */
	mu_check(memcmp(ctab, vb.pencel->cmap->ctab, sizeof(ctab)) == 0);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(memcmp(pj_present_table(), before, sizeof(before)) == 0);
	reset_pv();
}

/* The play marker on tile slot 0 at 320x200: red box, white triangle. */
static void check_play_marker(const GoldenFrame* f, bool shown)
{
	Rgb3 red = mc_rgb(MC_RED), white = mc_rgb(MC_BRIGHT);
	int x = 2, y = 16;

	mu_check(rgb_is(f, x + 3, y + 29, &red) == shown);
	mu_check(rgb_is(f, x + 9, y + 34, &red) == shown);
	mu_check(rgb_is(f, x + 4, y + 29, &white) == shown);
	mu_check(rgb_is(f, x + 4, y + 33, &white) == shown);
	mu_check(rgb_is(f, x + 6, y + 31, &white) == shown);
	mu_check(rgb_is(f, x + 7, y + 31, &red) == shown);
}

MU_TEST(selected_tile_animates_with_preview)
{
	static const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
		{PARK, PARK, 0, probe_preview, 0},
		/* PLAY pauses: the marker goes and PLAY is no longer lit */
		{PLAY_X, PLAY_Y, MBPEN, NULL, 0},
		{PLAY_X, PLAY_Y, 0, NULL, 0},
		{PARK, PARK, 0, probe_preview, 0},
	};
	const char* dir;

	mu_check(undo_fixture_init(1) >= Success);
	fix_clock();
	dir = make_play_folder("tile", 3, false);
	reset_pv();
	pv.capture = true;
	pv.golden[0] = "play_frame0_320x200";
	pv.golden[1] = "play_frame1_320x200";
	pv.clock[0] = START_MILLIS + FIXTURE_SPEED;
	mu_assert_int_eq(Err_abort, open_with_steps(dir, steps, 7));
	mu_assert_int_eq(3, pv.probes);
	mu_assert_int_eq(0, pv.golden_result[0]);
	mu_assert_int_eq(0, pv.golden_result[1]);

	mu_assert_int_eq(0, pv.frame[0]);
	mu_assert_int_eq(1, pv.frame[1]);
	/* the tile's picture moved with the preview's */
	mu_check(differ_in(&pv.frames[0], &pv.frames[1], 3, 17, 56, 35));
	mu_check(differ_in(&pv.frames[0], &pv.frames[1], PREVIEW_X, PREVIEW_Y, PREVIEW_W,
					   PREVIEW_H));
	/* the rest of the grid did not */
	mu_check(!differ_in(&pv.frames[0], &pv.frames[1], 62, 14, 250, 138));
	/* the play marker shows on the selected tile while it plays */
	check_play_marker(&pv.frames[0], true);
	check_play_marker(&pv.frames[1], true);
	mu_check(!pv.playing[2]);
	check_play_marker(&pv.frames[2], false);
	mu_assert_int_eq(1, pv.frame[2]);
	unfix_time();
	reset_pv();
}

/*--------------------------------------------------------------*/
/* AS CEL and MORE.                                             */
/*--------------------------------------------------------------*/

#define AS_CEL_X 127
#define MORE_BTN_X 169
#define MORE_BTN_Y 192
#define MORE_ROW_X 175
#define MORE_ROW_Y(k) (154 + 2 + (k) * 9 + 4)
#define MORE_REVEAL 0
#define MORE_RENAME 1
#define MORE_DELETE 2

/* Steps choosing MORE row k. */
static int choose_more(Input_step* steps, int n, int k)
{
	n = add_step(steps, n, MORE_BTN_X, MORE_BTN_Y, MBPEN, NULL, 0);
	n = add_step(steps, n, MORE_BTN_X, MORE_BTN_Y, 0, NULL, 0);
	n = add_step(steps, n, MORE_ROW_X, MORE_ROW_Y(k), 0, NULL, 0);
	n = add_step(steps, n, MORE_ROW_X, MORE_ROW_Y(k), MBPEN, NULL, 0);
	n = add_step(steps, n, MORE_ROW_X, MORE_ROW_Y(k), 0, NULL, 0);
	return add_step(steps, n, PARK, PARK, 0, NULL, 0);
}

/* A key typed into a requester, then two still steps: closing a requester
 * and opening the next each wait for the pen to be up, which reads one. */
static int answer(Input_step* steps, int n, USHORT key)
{
	n = add_step(steps, n, PARK, PARK, 0, NULL, key);
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	return add_step(steps, n, PARK, PARK, 0, NULL, 0);
}

/* RENAME: choose it, type name (nothing for an empty name) and Enter. */
static int rename_to(Input_step* steps, int n, const char* name)
{
	n = choose_more(steps, n, MORE_RENAME);
	if (name[0] == '\0') {
		n = add_step(steps, n, PARK, PARK, 0, NULL, ESCKEY);
	}
	n = type_text(steps, n, name);
	return answer(steps, n, '\r');
}

/* What the trash and URL stubs saw. */
static struct {
	int trashed;
	char trash_path[4][PATH_SIZE];
	bool no_trash; /* answer Err_no_trash */
	int opened;
	char url[PATH_SIZE * 3];
} more;

/* Stands in for the Trash: the file is moved to a folder of the fixture. */
static Errcode stub_trash(const char* path)
{
	char dst[PATH_SIZE], name[SHELF_NAME_SIZE];

	if (more.trashed < 4) {
		snprintf(more.trash_path[more.trashed], PATH_SIZE, "%s", path);
	}
	more.trashed++;
	if (more.no_trash) {
		return Err_no_trash;
	}
	snprintf(dst, sizeof(dst), "%s/trash", undo_fixture_dir());
	if (!pj_folder_exists(dst)) {
		pj_make_dir(dst);
	}
	if (shelf_path_last(name, sizeof(name), path) < Success) {
		return Err_file_name_err;
	}
	snprintf(dst, sizeof(dst), "%s/trash/%s", undo_fixture_dir(), name);
	pj_delete(dst);
	return pj_rename(path, dst);
}

static bool stub_open_url(const char* url)
{
	more.opened++;
	snprintf(more.url, sizeof(more.url), "%s", url);
	return true;
}

static void more_setup(void)
{
	memset(&more, 0, sizeof(more));
	memset(&grid, 0, sizeof(grid));
	shelf_screen_set_trash_fn(stub_trash);
	shelf_screen_set_open_url_fn(stub_open_url);
}

static void more_teardown(void)
{
	shelf_screen_set_trash_fn(NULL);
	shelf_screen_set_open_url_fn(NULL);
}

static bool in_folder(const char* dir, const char* name)
{
	char path[PATH_SIZE];

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	return file_exists(path);
}

MU_TEST(as_cel_loads_flic_as_cel)
{
	const Input_step steps[] = {
		{PARK, PARK, 0, NULL, 0},
		{AS_CEL_X, LOAD_Y, MBPEN, NULL, 0},
		{AS_CEL_X, LOAD_Y, 0, NULL, 0},
	};
	const Input_step on_cel_shelf[] = {
		{PARK, PARK, 0, NULL, 0},
		{AS_CEL_X, LOAD_Y, MBPEN, NULL, 0},
		{AS_CEL_X, LOAD_Y, 0, NULL, 0},
		{PARK, PARK, 0, NULL, 0},
	};
	char stored[PATH_SIZE], chosen[PATH_SIZE];
	const char* dir;
	const char* got;
	Errcode err;
	Vset_path p;
	int frames;

	load_fixture();
	free_the_cel();
	dir = new_folder("ascel");
	write_file(dir, "a.flc", 320, 200, 2, false, false, 1);
	write_file(dir, "b.flc", 64, 40, 3, false, false, 2);
	snprintf(stored, sizeof(stored), "%s/b.flc", dir);

	/* the shelf says AS CEL rather than LOAD */
	got = choose_with_steps(dir, steps, 3, &err);
	mu_assert_int_eq(SHELF_AS_CEL, err);
	snprintf(chosen, sizeof(chosen), "%s/a.flc", dir);
	mu_assert_string_eq(chosen, got);

	/* Browse loads it as the cel, not as the flic */
	set_stored(FLI_PATH, stored, 0);
	frames = flix.hdr.frame_count;
	run_go_browse(steps, 3, false);
	mu_check(thecel != NULL && thecel->rc != NULL);
	mu_assert_int_eq(64, thecel->rc->width);
	mu_assert_int_eq(40, thecel->rc->height);
	mu_assert_int_eq(frames, flix.hdr.frame_count);
	get_stored(CEL_PATH, &p);
	mu_assert_string_eq(stored, p.path);
	get_stored(FLI_PATH, &p);
	mu_assert_string_eq(stored, p.path);
	free_the_cel();

	/* the cel shelf has no AS CEL: the click there does nothing */
	chosen[0] = '\0';
	install_steps(on_cel_shelf, 4, true);
	err = shelf_open(dir, SHELF_KIND_CEL, chosen, sizeof(chosen));
	remove_driver();
	mu_assert_int_eq(Err_abort, err);
	mu_assert_string_eq("", chosen);
}

MU_TEST(reveal_builds_file_url)
{
	Input_step steps[16];
	char url[64], want[PATH_SIZE * 3];
	const char* dir;
	int n = 0;

	/* the URL: percent-encoded UTF-8, '/' kept */
	mu_assert_int_eq(Success, shelf_folder_url(url, sizeof(url), "/a b/caf\xC3\xA9/[1]%"));
	mu_assert_string_eq("file:///a%20b/caf%C3%A9/%5B1%5D%25", url);
	mu_assert_int_eq(Success, shelf_folder_url(url, sizeof(url), "/"));
	mu_assert_string_eq("file:///", url);
	mu_assert_int_eq(Err_too_big, shelf_folder_url(url, 12, "/a b/c"));
	mu_assert_string_eq("", url);
#ifdef _WIN32
	mu_assert_int_eq(Success, shelf_folder_url(url, sizeof(url), "C:\\My Flics"));
	mu_assert_string_eq("file:///C:/My%20Flics", url);
	mu_assert_int_eq(Success, shelf_folder_url(url, sizeof(url), "\\\\server\\share"));
	mu_assert_string_eq("file://server/share", url);
#endif

	/* REVEAL hands the folder's URL to the opener and the shelf stays */
	mu_check(undo_fixture_init(1) >= Success);
	more_setup();
	dir = new_folder("re veal");
	write_file(dir, "x.flc", 64, 40, 2, false, false, 1);
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = choose_more(steps, n, MORE_REVEAL);
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, more.opened);
	mu_assert_int_eq(Success, shelf_folder_url(want, sizeof(want), dir));
	mu_assert_string_eq(want, more.url);
	mu_check(strncmp(more.url, "file:///", 8) == 0);
	mu_check(strstr(more.url, "/re%20veal") != NULL);
	mu_assert_int_eq(1, grid.n);
	mu_assert_string_eq("x.flc", grid.at[0].selected);
	more_teardown();
}

MU_TEST(rename_refuses_existing_and_keeps_suffix)
{
	Input_step steps[38];
	char name[64];
	const char* dir;
	int n = 0;

	/* the name rules */
	mu_assert_int_eq(Success, shelf_rename_name(name, sizeof(name), "a.flc", "walk"));
	mu_assert_string_eq("walk.flc", name);
	mu_assert_int_eq(Success, shelf_rename_name(name, sizeof(name), "a.flc", "walk.FLI"));
	mu_assert_string_eq("walk.FLI", name);
	mu_assert_int_eq(Success, shelf_rename_name(name, sizeof(name), "a.cel", "v1.2"));
	mu_assert_string_eq("v1.2.cel", name);
	mu_assert_int_eq(Err_bad_input, shelf_rename_name(name, sizeof(name), "a.flc", ""));
	mu_assert_int_eq(Err_bad_input, shelf_rename_name(name, sizeof(name), "a.flc", "  "));
	mu_assert_int_eq(Err_file_name_err, shelf_rename_name(name, sizeof(name), "a.flc", "x/y"));
	mu_assert_int_eq(Err_file_name_err, shelf_rename_name(name, sizeof(name), "a.flc", "x\\y"));
	mu_assert_string_eq("", name);

	mu_check(undo_fixture_init(1) >= Success);
	more_setup();
	pj_delete(shelf_store_path());
	dir = new_folder("rename");
	write_file(dir, "a.flc", 64, 40, 2, false, false, 1);
	write_file(dir, "b.flc", 64, 40, 2, false, false, 2);

	/* refused: an empty name, a separator, a name taken; each says so */
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = rename_to(steps, n, "");
	n = answer(steps, n, 'c');
	n = rename_to(steps, n, "x/y");
	n = answer(steps, n, 'c');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_check(n <= 38);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, grid.n);
	mu_check(!grid.at[0].finding); /* each 'c' answered a message, not FIND */
	mu_assert_int_eq(2, grid.at[0].count);
	mu_assert_string_eq("a.flc", grid.at[0].selected);
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = rename_to(steps, n, "b");
	n = answer(steps, n, 'c');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, grid.n);
	mu_check(!grid.at[0].finding);
	mu_assert_int_eq(2, grid.at[0].count);
	mu_assert_string_eq("a.flc", grid.at[0].selected);
	mu_check(in_folder(dir, "a.flc"));
	mu_check(in_folder(dir, "b.flc"));

	/* "z" keeps the suffix; the grid lists z.flc, still selected */
	n = 0;
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = rename_to(steps, n, "z");
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	memset(&grid, 0, sizeof(grid));
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, grid.n);
	mu_assert_int_eq(2, grid.at[0].count);
	mu_assert_string_eq("b.flc", grid.at[0].names[0]);
	mu_assert_string_eq("z.flc", grid.at[0].names[1]);
	mu_assert_string_eq("z.flc", grid.at[0].selected);
	mu_check(!in_folder(dir, "a.flc"));
	mu_check(in_folder(dir, "z.flc"));
	mu_check(in_folder(dir, "b.flc"));
	more_teardown();
}

MU_TEST(delete_confirms_then_trashes)
{
	Input_step steps[38];
	char a[PATH_SIZE];
	const char* dir;
	int n = 0;

	mu_check(undo_fixture_init(1) >= Success);
	more_setup();
	pj_delete(shelf_store_path());
	dir = new_folder("delete");
	write_file(dir, "a.flc", 64, 40, 2, false, false, 1);
	write_file(dir, "b.flc", 64, 40, 2, false, false, 2);
	write_file(dir, "c.flc", 64, 40, 2, false, false, 3);
	snprintf(a, sizeof(a), "%s/a.flc", dir);

	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	/* No: nothing happens */
	n = choose_more(steps, n, MORE_DELETE);
	n = answer(steps, n, 'n');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	/* Yes: to the Trash, and the next file takes its place */
	n = choose_more(steps, n, MORE_DELETE);
	n = answer(steps, n, 'y');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(2, grid.n);
	mu_assert_int_eq(3, grid.at[0].count);
	mu_assert_string_eq("a.flc", grid.at[0].selected);
	mu_assert_int_eq(1, more.trashed);
	mu_assert_string_eq(a, more.trash_path[0]);
	mu_assert_int_eq(2, grid.at[1].count);
	mu_assert_string_eq("b.flc", grid.at[1].names[0]);
	mu_assert_string_eq("c.flc", grid.at[1].names[1]);
	mu_assert_string_eq("b.flc", grid.at[1].selected);
	mu_check(!grid.at[0].finding && !grid.at[1].finding);
	mu_check(!in_folder(dir, "a.flc"));
	more_teardown();
}

MU_TEST(delete_without_trash_asks_again_before_deleting)
{
	Input_step steps[38];
	const char* dir;
	int n = 0;

	mu_check(undo_fixture_init(1) >= Success);
	more_setup();
	more.no_trash = true;
	pj_delete(shelf_store_path());
	dir = new_folder("notrash");
	write_file(dir, "a.flc", 64, 40, 2, false, false, 1);
	write_file(dir, "b.flc", 64, 40, 2, false, false, 2);

	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	/* Yes, then No to deleting for good: the file stays */
	n = choose_more(steps, n, MORE_DELETE);
	n = answer(steps, n, 'y');
	n = answer(steps, n, 'n');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	/* Yes twice: deleted */
	n = choose_more(steps, n, MORE_DELETE);
	n = answer(steps, n, 'y');
	n = answer(steps, n, 'y');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(2, grid.n);
	mu_assert_int_eq(2, grid.at[0].count);
	mu_assert_string_eq("a.flc", grid.at[0].selected);
	mu_assert_int_eq(2, more.trashed);
	mu_assert_int_eq(1, grid.at[1].count);
	mu_assert_string_eq("b.flc", grid.at[1].selected);
	mu_check(!grid.at[0].finding && !grid.at[1].finding);
	mu_check(!in_folder(dir, "a.flc"));
	mu_check(in_folder(dir, "b.flc"));
	more_teardown();
}

MU_TEST(rename_and_delete_update_recents)
{
	Input_step steps[38];
	Shelf_store* st = calloc(1, sizeof(*st));
	char a[PATH_SIZE], b[PATH_SIZE], c[PATH_SIZE], z[PATH_SIZE];
	const char* dir;
	int n = 0;

	/* in the store: a recent and a pin follow a rename */
	shelf_store_add_recent(st, "/x/old.flc");
	shelf_store_add_recent(st, "/x/new.flc");
	shelf_store_add_recent(st, "/x/top.flc");
	shelf_store_add_pin(st, "/x/old");
	mu_check(shelf_store_rename_path(st, "/x/old.flc", "/x/new.flc"));
	mu_assert_int_eq(2, st->recent_count);
	mu_assert_string_eq("/x/top.flc", st->recent[0]);
	mu_assert_string_eq("/x/new.flc", st->recent[1]);
	mu_check(shelf_store_rename_path(st, "/x/old", "/x/older"));
	mu_assert_string_eq("/x/older", st->pin[0]);
	mu_check(!shelf_store_rename_path(st, "/x/none.flc", "/x/other.flc"));

	mu_check(undo_fixture_init(1) >= Success);
	more_setup();
	dir = new_folder("recents");
	write_file(dir, "a.flc", 64, 40, 2, false, false, 1);
	write_file(dir, "b.flc", 64, 40, 2, false, false, 2);
	write_file(dir, "c.flc", 64, 40, 2, false, false, 3);
	snprintf(a, sizeof(a), "%s/a.flc", dir);
	snprintf(b, sizeof(b), "%s/b.flc", dir);
	snprintf(c, sizeof(c), "%s/c.flc", dir);
	snprintf(z, sizeof(z), "%s/z.flc", dir);
	shelf_store_clear(st);
	shelf_store_add_recent(st, c);
	shelf_store_add_recent(st, b);
	shelf_store_add_recent(st, a);
	mu_check(shelf_store_save(st, NULL) >= Success);

	/* a is selected: rename it to z, then (b now first) delete b */
	n = add_step(steps, n, PARK, PARK, 0, NULL, 0);
	n = rename_to(steps, n, "z");
	n = add_step(steps, n, PARK, PARK, 0, NULL, HOMEKEY);
	n = choose_more(steps, n, MORE_DELETE);
	n = answer(steps, n, 'y');
	n = add_step(steps, n, PARK, PARK, 0, probe_grid, 0);
	mu_assert_int_eq(Err_abort, grid_with_steps(dir, steps, n, NULL));
	mu_assert_int_eq(1, grid.n);
	mu_assert_int_eq(2, grid.at[0].count);
	mu_assert_int_eq(1, more.trashed);
	mu_assert_string_eq(b, more.trash_path[0]);

	mu_check(shelf_store_load(st, NULL) >= Success);
	mu_assert_int_eq(2, st->recent_count);
	mu_assert_string_eq(z, st->recent[0]);
	mu_assert_string_eq(c, st->recent[1]);
	free(st);
	more_teardown();
}

MU_TEST_SUITE(shelf_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(fixture_tree_has_long_utf8_and_hidden_names);
	MU_RUN_TEST(fixture_flics_and_cels_read_back);
	MU_RUN_TEST(scripted_keys_reach_the_input_loop);
	MU_RUN_TEST(golden_helper_round_trips_at_320x200_and_640x400);
	MU_RUN_TEST(detail_lines_show_frames_size_and_time);
	MU_RUN_TEST(shelf_draws_mockup_layout_320x200);
	MU_RUN_TEST(shelf_scales_to_640x400);
	MU_RUN_TEST(golden_grid_320x200);
	MU_RUN_TEST(golden_grid_640x400);
	MU_RUN_TEST(long_names_stay_inside_their_tiles);
	MU_RUN_TEST(opening_and_closing_leaves_palette_and_picture);
	MU_RUN_TEST(unreadable_folder_shows_message_not_crash);
	MU_RUN_TEST(thumbnail_shows_whole_frame_at_its_aspect);
	MU_RUN_TEST(thumbnail_pixels_are_ui_class);
	MU_RUN_TEST(only_visible_tiles_are_decoded);
	MU_RUN_TEST(cached_stamp_reused_after_scroll);
	MU_RUN_TEST(unreadable_file_shows_cant_read);
	MU_RUN_TEST(palette_unchanged_after_thumbnails);
	MU_RUN_TEST(cel_clear_pixels_show_checkerboard);
	MU_RUN_TEST(click_selects_and_double_click_loads_flic);
	MU_RUN_TEST(keyboard_moves_selection_and_enter_loads);
	MU_RUN_TEST(escape_and_cancel_load_nothing);
	MU_RUN_TEST(browse_cels_loads_a_cel);
	MU_RUN_TEST(reopening_returns_to_scroll_position);
	MU_RUN_TEST(dragging_scroll_thumb_scrolls_rows);
	MU_RUN_TEST(mouse_wheel_scrolls_rows);
	MU_RUN_TEST(path_over_66_characters_opens_and_loads);
	MU_RUN_TEST(missing_start_folder_falls_back_to_parent);
	MU_RUN_TEST(places_lists_user_folders_path_and_pins);
	MU_RUN_TEST(golden_places_320x200);
	MU_RUN_TEST(golden_places_640x400);
	MU_RUN_TEST(places_jumps_to_a_path_line);
	MU_RUN_TEST(pin_and_unpin_this_folder_persist);
	MU_RUN_TEST(recent_shows_recent_files_and_loads_one);
	MU_RUN_TEST(back_up_and_path_buttons_navigate);
	MU_RUN_TEST(typing_starts_find_and_filters);
	MU_RUN_TEST(find_shows_n_of_m);
	MU_RUN_TEST(golden_find_320x200);
	MU_RUN_TEST(golden_find_640x400);
	MU_RUN_TEST(escape_clears_find);
	MU_RUN_TEST(sort_menu_reorders_grid);
	MU_RUN_TEST(sort_choice_survives_reopening);
	MU_RUN_TEST(preview_advances_at_flic_speed);
	MU_RUN_TEST(scrub_sets_frame_and_pauses);
	MU_RUN_TEST(cel_preview_does_not_animate);
	MU_RUN_TEST(full_screen_play_returns_and_restores_palette);
	MU_RUN_TEST(selected_tile_animates_with_preview);
	MU_RUN_TEST(as_cel_loads_flic_as_cel);
	MU_RUN_TEST(reveal_builds_file_url);
	MU_RUN_TEST(rename_refuses_existing_and_keeps_suffix);
	MU_RUN_TEST(delete_confirms_then_trashes);
	MU_RUN_TEST(delete_without_trash_asks_again_before_deleting);
	MU_RUN_TEST(rename_and_delete_update_recents);
}

int main(void)
{
	MU_RUN_SUITE(shelf_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
