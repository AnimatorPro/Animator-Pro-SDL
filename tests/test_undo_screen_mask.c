/* test_undo_screen_mask.c - the swap screen and the mask as undoable objects. */

#include "minunit.h"

#include <limits.h>
#include <string.h>

#include "alt.h"
#include "auto.h"
#include "composit.h"
#include "flicel.h"
#include "flipath.h"
#include "flx.h"
#include "inks.h"
#include "jimk.h"
#include "mask.h"
#include "memory.h"
#include "palmenu.h"
#include "pentools.h"
#include "rcel.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

static void test_setup(void)
{
}

static void test_teardown(void)
{
	pj_rcel_free(vl.alt_cel);
	vl.alt_cel = NULL;
	free_the_mask();
	vs.make_mask = vs.use_mask = 0;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(2) < 0) {
		return 0;
	}
	vs.multi = 0;
	return undo_init() >= 0;
}

static unsigned long hash_rast(Raster* r)
{
	unsigned long sum = 5381;
	Pixel row[1024];
	int x, y;

	if (r == NULL) {
		return 1;
	}
	for (y = 0; y < r->height; y++) {
		pj_get_hseg(r, row, 0, y, r->width);
		for (x = 0; x < r->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	return sum;
}

static unsigned long alt_sig(void)
{
	return hash_rast((Raster*)vl.alt_cel);
}

static unsigned long mask_sig(void)
{
	return hash_rast(mask_rast);
}

static int make_alt(int seed)
{
	pj_rcel_free(vl.alt_cel);
	vl.alt_cel = NULL;
	if (alloc_pencel(&vl.alt_cel) < 0) {
		return 0;
	}
	pj_cmap_copy(vb.pencel->cmap, vl.alt_cel->cmap);
	pj_set_rast(vl.alt_cel, (Pixel)(seed + 3));
	pj_put_dot(vl.alt_cel, (Pixel)(seed + 9), 5, 5);
	return 1;
}

static int make_mask(int seed)
{
	int i;

	if (alloc_the_mask() < 0) {
		return 0;
	}
	pj_clear_rast(mask_rast);
	for (i = 0; i < 20; i++) {
		pj_put_dot(mask_rast, 1, seed + i, seed + 2 * i);
	}
	return 1;
}

/* Undo/redo round trip of an alt-affecting step. */
static void check_alt(unsigned long before, unsigned long after)
{
	mu_check(before != after);
	mu_check(undo_perform() >= 0);
	mu_check(alt_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(alt_sig() == after);
	mu_check(undo_perform() >= 0);
	mu_check(alt_sig() == before);
}

static void check_mask(unsigned long before, unsigned long after)
{
	mu_check(before != after);
	mu_check(undo_perform() >= 0);
	mu_check(mask_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(mask_sig() == after);
	mu_check(undo_perform() >= 0);
	mu_check(mask_sig() == before);
}

MU_TEST(undo_redo_swap_clip)
{
	unsigned long before, after;

	mu_check(begin());
	mu_check(make_alt(1));
	before = alt_sig();
	pj_set_rast(vb.pencel, 44);
	grab_alt();
	after = alt_sig();
	mu_assert_int_eq(1, (int)undo_stack_count());
	check_alt(before, after);

	/* from no alt */
	pj_rcel_free(vl.alt_cel);
	vl.alt_cel = NULL;
	undo_clear_all();
	grab_alt();
	mu_check(vl.alt_cel != NULL);
	mu_check(undo_perform() >= 0);
	mu_check(vl.alt_cel == NULL);
	mu_check(redo_perform() >= 0);
	mu_check(vl.alt_cel != NULL);
}

MU_TEST(undo_redo_swap_release)
{
	unsigned long before;

	mu_check(begin());
	mu_check(make_alt(2));
	before = alt_sig();
	free_alt();
	mu_check(vl.alt_cel == NULL);
	mu_check(undo_perform() >= 0);
	mu_check(vl.alt_cel != NULL);
	mu_check(alt_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(vl.alt_cel == NULL);
}

MU_TEST(undo_redo_swap_trade_restores_frame_and_alt)
{
	unsigned long frame0, alt0, frame1, alt1;

	mu_check(begin());
	undo_fixture_draw_pattern(3);
	mu_check(make_alt(4));
	frame0 = undo_fixture_checksum();
	alt0 = alt_sig();
	swap_alt();
	frame1 = undo_fixture_checksum();
	alt1 = alt_sig();
	mu_check(frame1 != frame0);
	mu_check(alt1 != alt0);
	mu_assert_int_eq(1, (int)undo_stack_count());

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == frame0);
	mu_check(alt_sig() == alt0);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == frame1);
	mu_check(alt_sig() == alt1);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == frame0);
	mu_check(alt_sig() == alt0);
}

MU_TEST(undo_redo_mask_create)
{
	unsigned long before, after;

	mu_check(begin());
	mu_check(make_mask(3));
	vs.use_mask = 1;
	vs.make_mask = 0;
	before = mask_sig();
	qcreate_mask(); /* turns make_mask on, replacing the mask with an empty one */
	mu_check(vs.make_mask);
	mu_check(!vs.use_mask);
	mu_check(mask_rast != NULL);
	mu_assert_int_eq(1, (int)undo_stack_count());
	after = mask_sig();
	mu_check(after != before);
	mu_check(undo_perform() >= 0);
	mu_check(mask_sig() == before);
	mu_check(!vs.make_mask);
	mu_check(vs.use_mask);
	mu_check(redo_perform() >= 0);
	mu_check(mask_sig() == after);
	mu_check(vs.make_mask);
	mu_check(!vs.use_mask);
}

MU_TEST(undo_redo_mask_grab)
{
	unsigned long before, after;

	mu_check(begin());
	mu_check(make_mask(1));
	before = mask_sig();
	undo_fixture_draw_pattern(5);
	mask_grab_picture();
	after = mask_sig();
	check_mask(before, after);

	/* from no mask */
	free_the_mask();
	undo_clear_all();
	mask_grab_picture();
	mu_check(mask_rast != NULL);
	mu_check(undo_perform() >= 0);
	mu_check(mask_rast == NULL);
	mu_check(redo_perform() >= 0);
	mu_check(mask_rast != NULL);
}

MU_TEST(undo_redo_mask_invert)
{
	unsigned long before, after;

	mu_check(begin());
	mu_check(make_mask(2));
	before = mask_sig();
	mask_invert();
	after = mask_sig();
	check_mask(before, after);
}

MU_TEST(undo_redo_mask_delete)
{
	unsigned long before;

	mu_check(begin());
	mu_check(make_mask(4));
	vs.use_mask = 1;
	before = mask_sig();
	qdelete_mask();
	mu_check(mask_rast == NULL);
	mu_check(!vs.use_mask);
	mu_check(undo_perform() >= 0);
	mu_check(mask_rast != NULL);
	mu_check(mask_sig() == before);
	mu_check(vs.use_mask);
	mu_check(redo_perform() >= 0);
	mu_check(mask_rast == NULL);
	mu_check(!vs.use_mask);
}

MU_TEST(undo_redo_stroke_with_make_mask_restores_mask)
{
	unsigned long frame0, mask0, frame1, mask1;

	mu_check(begin());
	mu_check(make_mask(1));
	vs.make_mask = 1;
	frame0 = undo_fixture_checksum();
	mask0 = mask_sig();
	undo_begin(UNDO_DRAW);
	undo_fixture_draw_pattern(7);
	pj_put_dot(mask_rast, 1, 30, 10);
	pj_put_dot(mask_rast, 1, 31, 10);
	frame1 = undo_fixture_checksum();
	mask1 = mask_sig();
	mu_check(frame1 != frame0);
	mu_check(mask1 != mask0);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == frame0);
	mu_check(mask_sig() == mask0);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == frame1);
	mu_check(mask_sig() == mask1);
}

/* ---- operations that swap the mask to disk before their undo entry ---- */

static Errcode mutate_corner(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	int x, y;

	(void)data;
	(void)ix;
	(void)intween;
	(void)scale;
	(void)aa;
	for (y = 0; y < 10; y++) {
		for (x = 0; x < 10; x++) {
			pj_put_dot(vb.pencel, (Pixel)(200 + x), x, y);
		}
	}
	return Success;
}

/* Make-mask on with a mask present and a picture on the frame. */
static int begin_make_mask(void)
{
	if (!begin()) {
		return 0;
	}
	if (vl.ink == NULL) {
		attatch_inks();
	}
	if (!make_mask(3)) {
		return 0;
	}
	vs.make_mask = 1;
	vs.start_seg = 0;
	vs.stop_seg = 1;
	undo_fixture_draw_pattern(1);
	return 1;
}

/* Undo must leave the mask as it was before the operation; Redo and a second
 * Undo keep it too (the operation itself does not touch the mask). */
static void check_mask_kept(unsigned long before)
{
	mu_check(mask_rast != NULL);
	mu_check(mask_sig() == before);
	mu_check(undo_perform() >= 0);
	mu_check(mask_rast != NULL);
	mu_check(mask_sig() == before);
	mu_check(vs.make_mask);
	mu_check(redo_perform() >= 0);
	mu_check(mask_sig() == before);
	mu_check(undo_perform() >= 0);
	mu_check(mask_sig() == before);
}

/* What the Flic > Effects menu (rpmuzauto) runs once a mode is chosen. */
static void effect_pushmost(int mode)
{
	Autoarg aa;

	memset(&aa, 0, sizeof(aa));
	aa.avec = mutate_corner;
	aa.flags = AUTO_UNZOOM | AUTO_HIDEMP | AUTO_PUSHMOST;
	mu_check(noask_do_auto(&aa, mode) >= Success);
}

MU_TEST(effect_with_make_mask_undo_keeps_mask_frame_mode)
{
	unsigned long before;

	mu_check(begin_make_mask());
	before = mask_sig();
	effect_pushmost(DOAUTO_FRAME);
	mu_check(undo_stack_count() == 1);
	check_mask_kept(before);
}

MU_TEST(effect_with_make_mask_undo_keeps_mask_segment_mode)
{
	unsigned long before;

	mu_check(begin_make_mask());
	before = mask_sig();
	effect_pushmost(DOAUTO_SEGMENT);
	mu_check(undo_stack_count() == 1);
	check_mask_kept(before);
}

MU_TEST(palette_cycle_with_make_mask_undo_keeps_mask)
{
	unsigned long before;

	mu_check(begin_make_mask());
	vs.multi = 0;
	before = mask_sig();
	ccycle(); /* Palette > Cycle, through pmhmpauto */
	mu_check(undo_stack_count() == 1);
	check_mask_kept(before);
}

/* Palette > Squeeze (cpack): push_most, then the effect through
 * do_autodraw once the colour count has been asked for. */
MU_TEST(squeeze_with_make_mask_undo_keeps_mask)
{
	unsigned long before;

	mu_check(begin_make_mask());
	vs.multi = 0;
	before = mask_sig();
	mu_check(push_most() >= Success);
	mu_check(do_autodraw(mutate_corner, NULL) >= Success);
	pop_most();
	mu_check(undo_stack_count() == 1);
	check_mask_kept(before);
}

/* Join: qdo_composite pushes everything to disk before the menu, and the
 * render takes its entry from inside that. */
MU_TEST(join_with_make_mask_undo_keeps_mask)
{
	unsigned long before;
	char path[512];
	Errcode err;

	mu_check(begin_make_mask());
	snprintf(path, sizeof(path), "%s/join_b.flc", undo_fixture_dir());
	mu_check(sv_fli(path) >= Success);
	before = mask_sig();

	memset(&ccb, 0, sizeof(ccb));
	ccb.tflxpath = pj_malloc(sizeof(Flipath) * 2);
	mu_check(ccb.tflxpath != NULL);
	ccb.maskpath = ccb.tflxpath + 1;
	ccb.maskpath->path[0] = 0;
	mu_check(read_flx_path(&flix, ccb.tflxpath) >= Success);
	mu_check(pdr_load_any_flicel(path, NULL, NULL, &ccb.fcelb) >= Success);
	vs.co_type = COMP_CUT;
	vs.co_still = 1;
	vs.co_b_first = 0;
	ccb.transition_frames = 0;

	mu_check(push_most() >= Success); /* as qdo_composite */
	scrub_cur_frame();
	err = render_composite(false);
	pop_most();
	free_fcel(&ccb.fcela);
	free_fcel(&ccb.fcelb);
	pj_freez(&ccb.tflxpath);
	mu_check(err >= Success);
	mu_check(undo_stack_count() == 1);
	check_mask_kept(before);
}

/* ---- All-frames operations (adopt push) and the mask ---- */

static Errcode mutate_with_mask(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	mutate_corner(data, ix, intween, scale, aa);
	if (mask_rast != NULL) {
		pj_put_dot(mask_rast, 1, 30 + ix, 30);
	}
	return Success;
}

static void all_frames_marking_mask(void)
{
	Autoarg aa;

	memset(&aa, 0, sizeof(aa));
	aa.avec = mutate_with_mask;
	mu_check(noask_do_auto(&aa, DOAUTO_ALL) >= Success);
}

MU_TEST(all_mode_with_make_mask_undo_restores_mask)
{
	unsigned long before, after;

	mu_check(begin_make_mask());
	before = mask_sig();
	all_frames_marking_mask();
	after = mask_sig();
	mu_check(undo_stack_count() == 1);
	check_mask(before, after);
	mu_check(vs.make_mask);
}

MU_TEST(all_mode_without_make_mask_takes_no_mask_aux)
{
	unsigned long after;

	mu_check(begin_make_mask());
	vs.make_mask = 0;
	all_frames_marking_mask();
	after = mask_sig();
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(mask_rast != NULL);
	mu_check(mask_sig() == after); /* the mask is not part of the entry */
	mu_check(redo_perform() >= 0);
	mu_check(mask_sig() == after);
}

MU_TEST_SUITE(undo_screen_mask_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_redo_swap_clip);
	MU_RUN_TEST(undo_redo_swap_release);
	MU_RUN_TEST(undo_redo_swap_trade_restores_frame_and_alt);
	MU_RUN_TEST(undo_redo_mask_create);
	MU_RUN_TEST(undo_redo_mask_grab);
	MU_RUN_TEST(undo_redo_mask_invert);
	MU_RUN_TEST(undo_redo_mask_delete);
	MU_RUN_TEST(undo_redo_stroke_with_make_mask_restores_mask);
	MU_RUN_TEST(effect_with_make_mask_undo_keeps_mask_frame_mode);
	MU_RUN_TEST(effect_with_make_mask_undo_keeps_mask_segment_mode);
	MU_RUN_TEST(palette_cycle_with_make_mask_undo_keeps_mask);
	MU_RUN_TEST(squeeze_with_make_mask_undo_keeps_mask);
	MU_RUN_TEST(join_with_make_mask_undo_keeps_mask);
	MU_RUN_TEST(all_mode_with_make_mask_undo_restores_mask);
	MU_RUN_TEST(all_mode_without_make_mask_takes_no_mask_aux);
}

int main(void)
{
	MU_RUN_SUITE(undo_screen_mask_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
