/* test_ui_legacy_scripts.c - old Poco scripts draw and read back what they
 * did before the direct-colour work.
 *
 * Each case runs a script from tests/legacy_scripts/ with qrun_pocofile() in
 * the headless fixture, then checks (a) the presented frame against a golden
 * frame (tests/golden/<case>.gfr) and (b) the text the script wrote of every
 * value it read back against tests/golden/<case>.txt.  The goldens were
 * captured on the tree named in tests/golden/README.md, before the screen
 * gained a class plane.  GOLDEN_UPDATE=1 rewrites them.
 *
 * Every case runs under three palettes: the default, a 256-step grey ramp,
 * and one with no colour near white (so the menu colours have no good match
 * and GetMenuColors falls back to forced-distinct closest indices).
 *
 * Cases that depend on the 251-255 menu-colour override are not captured,
 * by construction: no menu or requester is up while these scripts run, so the
 * override is never on.  They are:
 *  - GetMenuColors called from a callback while a requester is up on a
 *    palette poor enough to turn the override on (only UdQnumber's update
 *    callback can do it); today that returns 251-255.
 *  - Reading the screen where Animator's own requester is drawn with the
 *    override on; today that reads 251-255.
 *  - A script's picture pixels in 251-255 while a requester is up on a poor
 *    palette; today they show in menu colours.
 *  - A colour above 255; today it is truncated to 8 bits.  After the change
 *    values with bit 8 set are UI colours, so no legacy script passes one here.
 */

#define REXLIB_INTERNALS /* Porexlib, the table POE modules get */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "cmap.h"
#include "inks.h"
#include "jimk.h"
#include "pjbasics.h"
#include "pocolib.h"
#include "qpoco.h"
#include "rastcurs.h"
#include "rastcall.h"
#include "rcel.h"
#include "undo_redo/undo_redo.h"
#include "reqlib.h"
#include "tagrast.h"
#include "vpmenus.h"
#include "wndo.h"

#include "golden_frame.h"
#include "undo_fixture.h"

#ifndef LEGACY_SCRIPTS_DIR
#error LEGACY_SCRIPTS_DIR must name tests/legacy_scripts
#endif
#ifndef COLTEST_POC
#error COLTEST_POC must name src/poekit/colorutl/COLTEST.POC
#endif
#ifndef COLORUTL_POE
#error COLORUTL_POE must name the built colorutl.poe
#endif

extern void see_cmap(void);
extern PolibScreen po_libscreen; /* the Poco Screen library (pocoblit.c) */
extern Porexlib aa_pocolib;      /* what POE modules call (pocolibs.c) */

enum { PAL_DEFAULT, PAL_GREY, PAL_NO_WHITE, PAL_COUNT };

static const char* const pal_names[PAL_COUNT] = {"default", "grey", "nowhite"};

static void* quiet_token;
static bool quiet;
static SHORT saved_ccolor;
static bool ccolor_saved;

static void test_setup(void)
{
}

static void test_teardown(void)
{
	cleanup_toptext();
	if (ccolor_saved) {
		vs.ccolor = saved_ccolor;
		ccolor_saved = false;
	}
	if (quiet) {
		undo_fixture_errors_to_stderr(false, quiet_token);
		quiet_token = NULL;
		quiet = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
}

/* Boot the fixture with a w x h pencel (0 for the fixture's own size, -1 for
 * the whole screen) and an undo history for the script run to push into. */
static int begin(int size)
{
	Errcode err;

	if (undo_fixture_init(1) < 0) {
		return 0;
	}
	if (size < 0) {
		err = undo_fixture_init_size(1, vb.screen->wndo.width, vb.screen->wndo.height);
		if (err < Success || vb.pencel != (Rcel*)vb.screen) {
			return 0;
		}
	}
	/* The physical screen outlives a fixture; start each case on black. */
	pj_set_rast(&vb.screen->wndo, 0);
	pj_set_rast(vb.pencel, 0);
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	quiet = true;
	if (vl.ink == NULL) {
		attatch_inks();
	}
	vs.make_mask = vs.use_mask = 0;
	vs.multi = 0;
	if (undo_init() < 0) {
		return 0;
	}
	undo_clear_all();
	return 1;
}

static void fill_palette(Cmap* cm, int which)
{
	int i;

	switch (which) {
		case PAL_GREY:
			for (i = 0; i < COLORS; i++) {
				cm->ctab[i].r = cm->ctab[i].g = cm->ctab[i].b = (UBYTE)i;
			}
			break;
		case PAL_NO_WHITE:
			/* Every component below 128: nothing within reach of white. */
			for (i = 0; i < COLORS; i++) {
				cm->ctab[i].r = (UBYTE)((i * 37) & 0x7F);
				cm->ctab[i].g = (UBYTE)((i * 11) & 0x7F);
				cm->ctab[i].b = (UBYTE)((i * 5) & 0x7F);
			}
			break;
		default:
			pj_get_default_cmap(cm);
			break;
	}
}

/* Load a palette into the picture and the screen. */
static void set_palette(int which)
{
	Cmap* screen_cmap = vb.screen->wndo.cmap;

	fill_palette(vb.pencel->cmap, which);
	if (screen_cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, screen_cmap);
	}
	pj_cmap_copy(vb.pencel->cmap, undof->cmap);
	see_cmap();
}

static void out_path(char* buf, size_t size)
{
	snprintf(buf, size, "%s/readback.txt", undo_fixture_dir());
}

/* Copy the Poco error file to stderr after a failed run. */
static void show_poco_errors(void)
{
	char path[1024];
	char line[512];
	FILE* f;

	snprintf(path, sizeof(path), "%s/AATEMP.ERR", undo_fixture_dir());
	if ((f = fopen(path, "r")) == NULL) {
		return;
	}
	while (fgets(line, sizeof(line), f) != NULL) {
		fputs(line, stderr);
	}
	fclose(f);
}

/* Write a wrapper into the fixture directory that defines OUT_PATH (and
 * any extra defines), then includes each of the given scripts; run it. */
static Errcode run_wrapped(const char* defines, const char* const* includes, int count)
{
	char wrapper[1024];
	char out[1024];
	FILE* f;
	int i;
	Errcode err;

	snprintf(wrapper, sizeof(wrapper), "%s/legacy.poc", undo_fixture_dir());
	out_path(out, sizeof(out));
	remove(out);
	if ((f = fopen(wrapper, "w")) == NULL) {
		return Err_create;
	}
	fprintf(f, "#define OUT_PATH \"%s\"\n", out);
	if (defines != NULL) {
		fputs(defines, f);
	}
	for (i = 0; i < count; i++) {
		fprintf(f, "#include \"%s\"\n", includes[i]);
	}
	fclose(f);
	if ((err = qrun_pocofile(wrapper, false)) < Success) {
		show_poco_errors();
	}
	return err;
}

static Errcode run_script(const char* defines, const char* name)
{
	char path[1024];
	const char* inc[1];

	snprintf(path, sizeof(path), "%s/%s", LEGACY_SCRIPTS_DIR, name);
	inc[0] = path;
	return run_wrapped(defines, inc, 1);
}

/* Non-zero at the pixels of the visible screen that are picture class: the
 * ones the frame goldens hold to.  Pixels of Animator's own windows (UI
 * class) change colour on purpose and are left out.  NULL when the screen
 * has no class plane (every pixel is then compared). */
static unsigned char* picture_pixels(void)
{
	Raster* vis = (Raster*)vb.screen->viscel;
	const UBYTE* cls = pj_tagrast_class_plane(vis);
	unsigned char* where;
	int x, y;

	if (cls == NULL) {
		return NULL;
	}
	where = malloc((size_t)vis->width * vis->height);
	if (where == NULL) {
		return NULL;
	}
	for (y = 0; y < vis->height; y++) {
		for (x = 0; x < vis->width; x++) {
			where[(size_t)y * vis->width + x] =
				cls[(size_t)y * vis->hw.bm.bpr + x] == PJ_CLASS_PIC;
		}
	}
	return where;
}

/* Compare the presented frame (at picture-class pixels) and the read-back
 * text (in full) with <name>, as tests/golden/README.md says. */
static int matches_goldens(const char* name)
{
	GoldenFrame f;
	char out[1024];
	unsigned char* where;
	int frame_ok, text_ok;

	if (golden_capture_screen(&f) != 0) {
		return 0;
	}
	where = picture_pixels();
	frame_ok = golden_compare_where(&f, name, where) == 0;
	free(where);
	if (getenv("LEGACY_PNG_DIR") != NULL) {
		char png[1024];

		snprintf(png, sizeof(png), "%s/%s.png", getenv("LEGACY_PNG_DIR"), name);
		golden_dump_png(&f, png);
	}
	golden_frame_free(&f);
	out_path(out, sizeof(out));
	text_ok = golden_compare_text(out, name) == 0;
	return frame_ok && text_ok;
}

#define expect_ok(expr)                                                     \
	do {                                                                    \
		Errcode err_ = (expr);                                              \
		if (err_ < Success) {                                               \
			fprintf(stderr, "%s: script failed with %d\n", __func__, err_); \
		}                                                                   \
		mu_check(err_ >= Success);                                          \
	} while (0)

/* Run one case and tear it down whatever happened, so that a failing case
 * reports and the next one starts on a fresh fixture.  Returns non-zero
 * when the case matches its goldens. */
static int run_case(int size, int pal, const char* defines, const char* script,
					const char* golden_prefix)
{
	char name[128];
	Errcode err;
	int ok = 0;

	snprintf(name, sizeof(name), "%s_%s", golden_prefix, pal_names[pal]);
	if (!begin(size)) {
		fprintf(stderr, "%s: fixture did not start\n", name);
	} else {
		set_palette(pal);
		if ((err = run_script(defines, script)) < Success) {
			fprintf(stderr, "%s: script failed with %d\n", name, err);
		} else if (!matches_goldens(name)) {
			fprintf(stderr, "%s: does not match its goldens\n", name);
		} else {
			ok = 1;
		}
	}
	test_teardown();
	return ok;
}

/* ---- the cases ---- */

MU_TEST(legacy_physical_menus_match_golden)
{
	int pal, ok = 1;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		ok &= run_case(0, pal, NULL, "physical_menus.poc", "legacy_physical_menus");
	}
	mu_check(ok);
}

MU_TEST(legacy_physical_menus_fullscreen_flic_match_golden)
{
	int pal, ok = 1;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		ok &= run_case(-1, pal, NULL, "physical_menus.poc", "legacy_physical_menus_fullscreen");
	}
	mu_check(ok);
}

MU_TEST(legacy_scroll_step_round_trips_match_golden)
{
	mu_check(run_case(0, PAL_DEFAULT, "#define SCROLL_STEP 1\n", "physical_menus.poc",
					  "legacy_scroll_step"));
}

MU_TEST(legacy_menu_colors_and_printf_readback_match_golden)
{
	int pal, ok = 1;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		ok &= run_case(0, pal, NULL, "menu_colors_readback.poc", "legacy_menu_colors");
	}
	mu_check(ok);
}

/* COLTEST.POC unchanged, its main() renamed so coltest_readback.poc can
 * record what it returns; colorutl.poe sits beside the wrapper, where the
 * #pragma poco library search looks first. */
static Errcode run_coltest(void)
{
	char poe[1024];
	char readback[1024];
	const char* inc[2];
	FILE *in, *out;
	char buf[4096];
	size_t n;

	snprintf(poe, sizeof(poe), "%s/colorutl.poe", undo_fixture_dir());
	if ((in = fopen(COLORUTL_POE, "rb")) == NULL) {
		return Err_no_file;
	}
	if ((out = fopen(poe, "wb")) == NULL) {
		fclose(in);
		return Err_create;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		fwrite(buf, 1, n, out);
	}
	fclose(in);
	fclose(out);

	snprintf(readback, sizeof(readback), "%s/coltest_readback.poc", LEGACY_SCRIPTS_DIR);
	inc[0] = COLTEST_POC;
	inc[1] = readback;
	return run_wrapped("#define main coltest_main\n", inc, 2) < Success
			   ? Err_nogood
			   : Success;
}

MU_TEST(legacy_coltest_poe_output_matches_golden)
{
	int pal, all_ok = 1;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		char name[128];
		char out[1024];
		int ok = 0;

		snprintf(name, sizeof(name), "legacy_coltest_%s", pal_names[pal]);
		if (begin(0)) {
			set_palette(pal);
			if (run_coltest() < Success) {
				fprintf(stderr, "%s: script failed\n", name);
			} else {
				out_path(out, sizeof(out));
				ok = golden_compare_text(out, name) == 0;
			}
		}
		test_teardown();
		if (!ok) {
			fprintf(stderr, "%s: does not match its golden\n", name);
		}
		all_ok &= ok;
	}
	mu_check(all_ok);
}

/* ---- GetMenuColors, the POE table function, and physical-screen reads ---- */

/* Load ctab into the picture and the screen. */
static void load_ctab(const Rgb3* ctab)
{
	memcpy(vb.pencel->cmap->ctab, ctab, COLORS * sizeof(Rgb3));
	if (vb.screen->wndo.cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, vb.screen->wndo.cmap);
	}
	pj_cmap_copy(vb.pencel->cmap, undof->cmap);
	see_cmap();
}

/* The default palette with the menu colours exactly at base + 3 * i and
 * 251-255 a dark grey, so the closest indices are not 251-255. */
static void menu_colours_at(Rgb3* ctab, int base)
{
	Cmap* cm = NULL;
	int i;

	if (pj_cmap_alloc(&cm, COLORS) < Success) {
		return;
	}
	pj_get_default_cmap(cm);
	memcpy(ctab, cm->ctab, COLORS * sizeof(Rgb3));
	pj_cmap_free(cm);
	for (i = FIRST_MUCOLOR; i < COLORS; i++) {
		ctab[i].r = ctab[i].g = ctab[i].b = 7;
	}
	for (i = 0; i < NUM_MUCOLORS; i++) {
		ctab[base + 3 * i] = vb.screen->mc_ideals[i];
	}
}

static void script_menu_colors(Pixel out[NUM_MUCOLORS])
{
	int c[NUM_MUCOLORS];
	int i;

	po_libscreen.plGetMenuColors(&c[MC_BLACK], &c[MC_GREY], &c[MC_WHITE], &c[MC_BRIGHT],
								 &c[MC_RED]);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		out[i] = (Pixel)c[i];
	}
}

MU_TEST(get_menu_colors_returns_closest_indices_for_current_palette)
{
	static Rgb3 ctab[COLORS];
	Pixel got[NUM_MUCOLORS], first[NUM_MUCOLORS];
	Pixel* poe_ix;
	Rgb3 *poe_rgbs, *poe_ideals;
	int i, moved = 0;

	mu_check(begin(0));
	menu_colours_at(ctab, 20);
	load_ctab(ctab);
	script_menu_colors(first);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(first[i] == (Pixel)closestc(&vb.screen->mc_ideals[i], ctab, COLORS));
		mu_check(first[i] < FIRST_MUCOLOR);
	}
	/* Computed at the call: a new palette gives new indices at once. */
	menu_colours_at(ctab, 100);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		ctab[20 + 3 * i].r = ctab[20 + 3 * i].g = ctab[20 + 3 * i].b = 7;
	}
	load_ctab(ctab);
	script_menu_colors(got);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(got[i] == (Pixel)closestc(&vb.screen->mc_ideals[i], ctab, COLORS));
		mu_check(got[i] < FIRST_MUCOLOR);
		moved += got[i] != first[i];
	}
	mu_check(moved > 0);
	/* The POE table function hands out the same indices. */
	mu_check(aa_pocolib.pl_getmucolors(&poe_ix, &poe_rgbs, &poe_ideals) == NUM_MUCOLORS);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(poe_ix[i] == got[i]);
		mu_check(memcmp(&poe_rgbs[i], &ctab[got[i]], sizeof(Rgb3)) == 0);
	}
	mu_check(poe_ix != vb.screen->mc_colors);
	mu_check(poe_ideals == vb.screen->mc_ideals);
}

MU_TEST(poe_get_menu_colors_current_rgbs_differ_from_ideals_on_a_poor_palette)
{
	Pixel* ix;
	Rgb3 *rgbs, *ideals;
	Pixel want[NUM_MUCOLORS];
	const Rgb3* ctab;
	int i, j;

	mu_check(begin(0));
	set_palette(PAL_NO_WHITE);
	ctab = vb.screen->viscel->cmap->ctab;
	mu_check(aa_pocolib.pl_getmucolors(&ix, &rgbs, &ideals) == NUM_MUCOLORS);
	mu_check(ideals == vb.screen->mc_ideals);
	mc_legacy_indices(vb.screen->viscel->cmap, ideals, want);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(ix[i] == want[i]);
		/* "current" is the palette colour at the index, not the ideal */
		mu_check(memcmp(&rgbs[i], &ctab[ix[i]], sizeof(Rgb3)) == 0);
		for (j = 0; j < i; j++) {
			mu_check(ix[i] != ix[j]); /* forced distinct */
		}
	}
	/* Nothing near white in this palette, so white and bright differ. */
	mu_check(memcmp(&rgbs[MC_WHITE], &ideals[MC_WHITE], sizeof(Rgb3)) != 0);
	mu_check(memcmp(&rgbs[MC_BRIGHT], &ideals[MC_BRIGHT], sizeof(Rgb3)) != 0);
	/* GetMenuColors agrees. */
	script_menu_colors(want);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(ix[i] == want[i]);
	}
}

/* UI-class pixels of the visible screen in rows y..y+h. */
static long ui_pixels_in_rows(int y, int h)
{
	Raster* vis = (Raster*)vb.screen->viscel;
	const UBYTE* cls = pj_tagrast_class_plane(vis);
	long n = 0;
	int i, j;

	for (j = y; j < y + h; j++) {
		for (i = 0; i < vis->width; i++) {
			n += cls[(size_t)j * vis->hw.bm.bpr + i] == PJ_CLASS_UI;
		}
	}
	return n;
}

/* Decision #362: GetPhysicalScreen is the root window, whose reads are
 * clipped by the window system, so the printf line is never read: the
 * read returns the picture under it, as it did before the UI table. */
MU_TEST(physical_screen_getblock_over_printf_line_returns_legacy_indices)
{
	void* phys;
	char* buf;
	int pw, ph, lh, y0, i;
	long top, bottom, wrong = 0;

	mu_check(begin(0));
	set_palette(PAL_NO_WHITE);
	phys = po_libscreen.plGetPhysicalScreen();
	mu_check(phys == (void*)vb.screen);
	po_libscreen.plGetScreenSize(phys, &pw, &ph);
	lh = po_libscreen.plMenuTextHeight() + 4;
	po_libscreen.plSetBox(phys, 100, 0, 0, pw, lh);
	po_libscreen.plSetBox(phys, 100, 0, ph - lh, pw, lh);
	top_textf("Legacy read back");
	/* The line is up, in UI class, at the top or the bottom. */
	top = ui_pixels_in_rows(0, lh);
	bottom = ui_pixels_in_rows(ph - lh, lh);
	mu_check(top > 0 || bottom > 0);
	y0 = top > 0 ? 0 : ph - lh;
	buf = malloc((size_t)pw * lh);
	mu_check(buf != NULL);
	po_libscreen.plGetBlock(phys, buf, 0, y0, pw, lh);
	for (i = 0; i < pw * lh; i++) {
		wrong += (UBYTE)buf[i] != 100;
	}
	for (i = 0; i < pw; i += 7) {
		wrong += po_libscreen.plGetPixel(phys, i, y0 + lh / 2) != 100;
	}
	free(buf);
	cleanup_toptext();
	mu_check(wrong == 0);
}

/* UI-class pixels drawn into the root itself (marks over the picture when
 * the flic fills the screen) read back as the legacy indices. */
MU_TEST(physical_screen_read_flattens_ui_pixels_drawn_into_the_root)
{
	Wndo* root;
	void* phys;
	Pixel legacy[NUM_MUCOLORS];
	char row[64];
	int i, moved = 0;

	mu_check(begin(0));
	set_palette(PAL_GREY);
	saved_ccolor = vs.ccolor;
	ccolor_saved = true;
	vs.ccolor = 42;
	root = &vb.screen->wndo;
	phys = po_libscreen.plGetPhysicalScreen();
	pj_set_rect(root, 100, 0, 0, 64, 4);
	pj_class_push(PJ_CLASS_UI);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		pj_set_rect(root, FIRST_MUCOLOR + i, 8 * i, 0, 8, 2);
	}
	pj_set_rect(root, CURS_CCOLOR, 40, 0, 8, 2);
	pj_set_rect(root, 17, 48, 0, 8, 2);
	pj_class_pop();
	/* A script's own 251 is a picture pixel and stays 251. */
	po_libscreen.plSetBox(phys, FIRST_MUCOLOR, 56, 0, 8, 2);
	mc_legacy_indices(vb.screen->viscel->cmap, vb.screen->mc_ideals, legacy);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		moved += legacy[i] != (Pixel)(FIRST_MUCOLOR + i);
		mu_check(po_libscreen.plGetPixel(phys, 8 * i + 1, 1) == (int)legacy[i]);
	}
	mu_check(moved > 0);
	mu_check(po_libscreen.plGetPixel(phys, 41, 1) == 42);
	mu_check(po_libscreen.plGetPixel(phys, 49, 1) == 17);
	mu_check(po_libscreen.plGetPixel(phys, 57, 1) == FIRST_MUCOLOR);
	mu_check(po_libscreen.plGetPixel(phys, 3, 3) == 100);
	po_libscreen.plGetBlock(phys, row, 0, 1, 64, 1);
	for (i = 0; i < 64; i++) {
		int want = i < 40 ? (int)legacy[i / 8] : i < 48 ? 42 : i < 56 ? 17 : FIRST_MUCOLOR;

		mu_check((UBYTE)row[i] == want);
	}
}

/* The goldens notice a change: one SetBox colour different from the script
 * the goldens were made with must fail both comparisons. */
MU_TEST(legacy_goldens_fail_when_a_script_colour_is_changed)
{
	GoldenFrame f;
	GoldenDiff d;
	char out[1024];
	const char* update = getenv("GOLDEN_UPDATE");

	if (update != NULL && strcmp(update, "1") == 0) {
		return; /* nothing to compare against while rewriting */
	}
	mu_check(begin(0));
	set_palette(PAL_DEFAULT);
	expect_ok(run_script("#define BOX7_COLOR 129\n", "physical_menus.poc"));
	mu_check(golden_capture_screen(&f) == 0);
	mu_check(golden_compare_ex(&f, "legacy_physical_menus_default", &d) != 0);
	mu_check(!d.size_mismatch);
	/* The first difference is in the eighth box, in the bottom band. */
	mu_check(d.y > f.height / 2);
	golden_frame_free(&f);
	out_path(out, sizeof(out));
	mu_check(golden_compare_text(out, "legacy_physical_menus_default") != 0);
	test_teardown();
}

MU_TEST_SUITE(legacy_scripts_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(legacy_physical_menus_match_golden);
	MU_RUN_TEST(legacy_physical_menus_fullscreen_flic_match_golden);
	MU_RUN_TEST(legacy_scroll_step_round_trips_match_golden);
	MU_RUN_TEST(legacy_menu_colors_and_printf_readback_match_golden);
	MU_RUN_TEST(legacy_coltest_poe_output_matches_golden);
	MU_RUN_TEST(legacy_goldens_fail_when_a_script_colour_is_changed);
	MU_RUN_TEST(get_menu_colors_returns_closest_indices_for_current_palette);
	MU_RUN_TEST(poe_get_menu_colors_current_rgbs_differ_from_ideals_on_a_poor_palette);
	MU_RUN_TEST(physical_screen_getblock_over_printf_line_returns_legacy_indices);
	MU_RUN_TEST(physical_screen_read_flattens_ui_pixels_drawn_into_the_root);
}

int main(void)
{
	MU_RUN_SUITE(legacy_scripts_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
