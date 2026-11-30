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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "cmap.h"
#include "inks.h"
#include "jimk.h"
#include "pjbasics.h"
#include "qpoco.h"
#include "rastcall.h"
#include "rcel.h"
#include "undo_redo/undo_redo.h"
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

enum { PAL_DEFAULT, PAL_GREY, PAL_NO_WHITE, PAL_COUNT };

static const char* const pal_names[PAL_COUNT] = {"default", "grey", "nowhite"};

static void* quiet_token;
static bool quiet;

static void test_setup(void)
{
}

static void test_teardown(void)
{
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

/* Load a palette into the picture and the screen, and settle the menu
 * colours the way Animator does when the last menu window closes. */
static void set_palette(int which)
{
	Cmap* screen_cmap = vb.screen->wndo.cmap;

	fill_palette(vb.pencel->cmap, which);
	if (screen_cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, screen_cmap);
	}
	pj_cmap_copy(vb.pencel->cmap, undof->cmap);
	see_cmap();
	find_mucolors(vb.screen);
	uncheck_mucmap(vb.screen);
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

/* Compare the presented frame and the read-back text with <name>. */
static int matches_goldens(const char* name)
{
	GoldenFrame f;
	char out[1024];
	int frame_ok, text_ok;

	if (golden_capture_screen(&f) != 0) {
		return 0;
	}
	frame_ok = golden_compare(&f, name) == 0;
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

static void run_case(int size, int pal, const char* defines, const char* script,
					 const char* golden_prefix)
{
	char name[128];

	snprintf(name, sizeof(name), "%s_%s", golden_prefix, pal_names[pal]);
	mu_check(begin(size));
	set_palette(pal);
	expect_ok(run_script(defines, script));
	if (!matches_goldens(name)) {
		fprintf(stderr, "%s: does not match its goldens\n", name);
		mu_fail("legacy script output differs from golden");
	}
	test_teardown();
}

/* ---- the cases ---- */

MU_TEST(legacy_physical_menus_match_golden)
{
	int pal;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		run_case(0, pal, NULL, "physical_menus.poc", "legacy_physical_menus");
	}
}

MU_TEST(legacy_physical_menus_fullscreen_flic_match_golden)
{
	int pal;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		run_case(-1, pal, NULL, "physical_menus.poc", "legacy_physical_menus_fullscreen");
	}
}

MU_TEST(legacy_scroll_step_round_trips_match_golden)
{
	run_case(0, PAL_DEFAULT, "#define SCROLL_STEP 1\n", "physical_menus.poc",
			 "legacy_scroll_step");
}

MU_TEST(legacy_menu_colors_and_printf_readback_match_golden)
{
	int pal;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		run_case(0, pal, NULL, "menu_colors_readback.poc", "legacy_menu_colors");
	}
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
	int pal;

	for (pal = 0; pal < PAL_COUNT; pal++) {
		char name[128];
		char out[1024];

		snprintf(name, sizeof(name), "legacy_coltest_%s", pal_names[pal]);
		mu_check(begin(0));
		set_palette(pal);
		expect_ok(run_coltest());
		out_path(out, sizeof(out));
		mu_check(golden_compare_text(out, name) == 0);
		test_teardown();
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
}

int main(void)
{
	MU_RUN_SUITE(legacy_scripts_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
