/* test_undo_aborts.c - an aborted or failed operation leaves the undo and
 * redo stacks exactly as they were. */

#include "minunit.h"

#include <stdio.h>
#include <string.h>

#include "auto.h"
#include "flicel.h"
#include "inks.h"
#include "mask.h"
#include "pentools.h"
#include "rcel.h"
#include "redo.h"
#include "textedit.h"
#include "tween.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "undo_sites.h"
#include "vpsubs.h"

#define NFRAMES 2

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_modal_leave();
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	free_the_mask();
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	if (vl.ink == NULL) {
		attatch_inks();
	}
	vs.multi = 0;
	vs.make_mask = vs.use_mask = 0;
	vs.ccolor = 250;
	vl.undoit = stack_undo;
	return undo_init() >= 0;
}

/* One older step, then one step that has been undone: the redo stack holds
 * one entry.  *now gets the frame now, *redone the frame Redo would give. */
static void with_redo(unsigned long* now, unsigned long* redone)
{
	undo_fixture_draw_pattern(1);
	save_undo();
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(2);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(3);
	*redone = undo_fixture_checksum();
	mu_check(undo_perform() >= 0);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	save_undo();
	*now = undo_fixture_checksum();
}

/* History as with_redo left it, and Redo still gives the undone step. */
static void check_history_kept(unsigned long now, unsigned long redone)
{
	mu_check(undo_fixture_checksum() == now);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == redone);
	mu_check(undo_stack_count() == 2);
	mu_check(redo_stack_count() == 0);
}

static Errcode mover_abort(Rcel* rc, bool fit_cel, bool one_color)
{
	(void)rc;
	(void)fit_cel;
	(void)one_color;
	return Err_abort;
}

MU_TEST(aborted_move_keeps_redo_stack)
{
	Move_p mop;
	Rcel* clip = NULL;
	unsigned long now, redone;

	mu_check(begin());
	with_redo(&now, &redone);
	mop.orig.x = 2;
	mop.orig.y = 3;
	mop.orig.width = 12;
	mop.orig.height = 9;
	mu_check(clip_celrect(vb.pencel, &mop.orig, &clip) >= Success);
	mu_check(move_or_copy_commit(clip, &mop, true, mover_abort) < Success);
	pj_rcel_free(clip);
	check_history_kept(now, redone);
}

MU_TEST(aborted_tween_trails_keeps_redo_stack)
{
	bool pushed;
	unsigned long now, redone;

	mu_check(begin());
	with_redo(&now, &redone);
	undo_modal_enter(); /* Trails is run from the Tween editor */
	pushed = tween_trails_commit();
	mu_check(pushed);
	undo_fixture_draw_pattern(7); /* the trails */
	mu_check(undo_fixture_checksum() != now);
	tween_trails_discard(pushed);
	undo_modal_leave();
	check_history_kept(now, redone);
}

static int make_cel(int w, int h, Pixel color)
{
	Rcel* rc = NULL;
	int x, y;

	if (valloc_ramcel(&rc, w, h) < 0) {
		return 0;
	}
	pj_cmap_copy(vb.pencel->cmap, rc->cmap);
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			pj_put_dot(rc, (Pixel)(color + ((x + y) & 3)), x, y);
		}
	}
	rc->x = 10;
	rc->y = 12;
	free_the_cel();
	if (make1_flicel(cel_name, cel_fli_name, &thecel, rc) < 0) {
		return 0;
	}
	return thecel != NULL;
}

/* A render that draws part of the cel, then fails. */
static Errcode render_fail(void)
{
	pj_put_dot(vb.pencel, 33, 1, 1);
	pj_put_dot(vb.pencel, 34, 2, 1);
	return Err_no_memory;
}

MU_TEST(aborted_cel_stretch_keeps_redo_stack)
{
	Fcelpos pos0, pos;
	unsigned long now, redone;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	with_redo(&now, &redone);
	get_fcelpos(thecel, &pos0);
	/* the stretch rubber-band moved the cel; the final render fails */
	thecel->cd.stretch.x += 6;
	thecel->cd.stretch.y += 4;
	mu_check(cel_render_done_with(&pos0, render_fail) < Success);
	get_fcelpos(thecel, &pos);
	mu_check(memcmp(&pos, &pos0, sizeof(pos)) == 0);
	mu_check(undo_fixture_checksum() == now);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	/* a main-screen Paste whose render fails, likewise */
	mu_check(cel_paste_render_with(render_fail) < Success);
	check_history_kept(now, redone);
}

/* Draws into the frame, then the user aborts. */
static Errcode effect_aborted(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	int x;

	(void)data;
	(void)ix;
	(void)intween;
	(void)scale;
	(void)aa;
	for (x = 0; x < 20; x++) {
		pj_put_dot(vb.pencel, 77, x, 5);
	}
	return Err_abort;
}

MU_TEST(aborted_single_frame_effect_leaves_no_entry)
{
	Autoarg aa;
	unsigned long now, redone;

	mu_check(begin());
	with_redo(&now, &redone);
	memset(&aa, 0, sizeof(aa));
	aa.avec = effect_aborted;
	mu_check(noask_do_auto(&aa, DOAUTO_FRAME) < Success);
	check_history_kept(now, redone);
}

MU_TEST(failed_cel_load_leaves_no_entry)
{
	char path[512];
	Flicel* old;
	unsigned long now, redone;
	void* tok;
	Errcode err;

	mu_check(begin());
	snprintf(path, sizeof(path), "%s/no_such_cel.flc", undo_fixture_dir());
	/* no cel before */
	with_redo(&now, &redone);
	tok = undo_fixture_errors_to_stderr(true, NULL);
	err = load_the_cel(path);
	undo_fixture_errors_to_stderr(false, tok);
	mu_check(err < Success);
	mu_check(thecel == NULL);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	/* with a cel before: it is still there */
	mu_check(make_cel(9, 7, 20));
	old = thecel;
	tok = undo_fixture_errors_to_stderr(true, NULL);
	err = load_the_cel(path);
	undo_fixture_errors_to_stderr(false, tok);
	mu_check(err < Success);
	mu_check(thecel == old);
	check_history_kept(now, redone);
}

static unsigned long mask_sum(void)
{
	unsigned long sum = 0;
	int x, y;

	for (y = 0; y < UNDO_FIXTURE_HEIGHT; y++) {
		for (x = 0; x < UNDO_FIXTURE_WIDTH; x++) {
			sum = sum * 3 + pj_get_dot((Raster*)mask_rast, x, y);
		}
	}
	return sum;
}

MU_TEST(failed_mask_load_leaves_no_entry)
{
	char path[512];
	unsigned long now, redone, msum;
	void* tok;
	Errcode err;

	mu_check(begin());
	mu_check(alloc_the_mask() >= 0);
	pj_clear_rast(mask_rast);
	pj_put_dot((Raster*)mask_rast, 1, 3, 3);
	pj_put_dot((Raster*)mask_rast, 1, 10, 7);
	msum = mask_sum();
	with_redo(&now, &redone);
	snprintf(path, sizeof(path), "%s/no_such.msk", undo_fixture_dir());
	tok = undo_fixture_errors_to_stderr(true, NULL);
	err = load_mask_undoable(path);
	undo_fixture_errors_to_stderr(false, tok);
	mu_check(err < Success);
	mu_check(mask_rast != NULL);
	mu_check(mask_sum() == msum);
	check_history_kept(now, redone);
}

/* What a multi Get does when the user cancels: the old cel is set aside
 * while the new one is made, then put back. */
static Errcode multi_get_cancelled(void* data)
{
	Flicel* old = thecel;

	(void)data;
	thecel = NULL;
	thecel = old;
	return Err_abort;
}

MU_TEST(cancelled_multi_get_leaves_no_entry)
{
	Flicel* old;
	unsigned long now, redone;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	old = thecel;
	with_redo(&now, &redone);
	mu_check(cel_replace_undoable(multi_get_cancelled, NULL) < Success);
	mu_check(thecel == old);
	check_history_kept(now, redone);
}

MU_TEST(empty_text_paste_leaves_no_entry)
{
	Text_file gf;
	unsigned long now, redone;

	mu_check(begin());
	with_redo(&now, &redone);
	clear_struct(&gf);
	gf.font = vb.screen->mufont;
	gf.twin.x = 4;
	gf.twin.y = 4;
	gf.twin.width = 50;
	gf.twin.height = 30;
	gf.ccolor = 250;
	gf.raster = (Raster*)vb.pencel;
	titles_paste(&gf);
	check_history_kept(now, redone);
}

MU_TEST_SUITE(undo_aborts_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(aborted_move_keeps_redo_stack);
	MU_RUN_TEST(aborted_tween_trails_keeps_redo_stack);
	MU_RUN_TEST(aborted_cel_stretch_keeps_redo_stack);
	MU_RUN_TEST(aborted_single_frame_effect_leaves_no_entry);
	MU_RUN_TEST(failed_cel_load_leaves_no_entry);
	MU_RUN_TEST(failed_mask_load_leaves_no_entry);
	MU_RUN_TEST(cancelled_multi_get_leaves_no_entry);
	MU_RUN_TEST(empty_text_paste_leaves_no_entry);
}

int main(void)
{
	MU_RUN_SUITE(undo_aborts_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
