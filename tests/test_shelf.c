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
#include "input.h"
#include "jfile.h"
#include "jimk.h"
#include "picfile.h"
#include "present.h"
#include "rastcurs.h"
#include "shelf_screen.h"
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
#define tzset _tzset
#define utime _utime
#define utimbuf _utimbuf
#endif

static void test_setup(void)
{
}

static void test_teardown(void)
{
	remove_driver();
	shelf_fixture_remove();
	shelf_golden_set_dir(NULL);
	shelf_screen_set_clock(0);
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
} seen;

static void probe_shelf(void)
{
	seen.runs++;
	memcpy(seen.table, pj_present_table(), sizeof(seen.table));
	golden_frame_free(&seen.frame);
	memset(&seen.frame, 0, sizeof(seen.frame));
	golden_capture_screen(&seen.frame);
	if (seen.golden_name != NULL) {
		seen.golden = shelf_golden_check_screen(seen.golden_name);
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
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 319, 199, "grid_320x200"));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	mu_assert_int_eq(0, seen.golden);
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
	mu_assert_int_eq(Err_abort, open_look_escape(shelf_fixture_root(), 639, 399, "grid_640x400"));
	mu_assert_int_eq(1, seen.runs);
	mu_check(!seen.chose);
	mu_assert_int_eq(0, seen.golden);
	check_layout(&seen.frame, 2);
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
	MU_RUN_TEST(long_names_stay_inside_their_tiles);
	MU_RUN_TEST(opening_and_closing_leaves_palette_and_picture);
	MU_RUN_TEST(unreadable_folder_shows_message_not_crash);
}

int main(void)
{
	MU_RUN_SUITE(shelf_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
