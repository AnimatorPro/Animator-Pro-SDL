/* test_undo_modal.c - the global history while a modal editor is open. */

#include "minunit.h"

#include <string.h>

#include "celmenu.h"
#include "flicel.h"
#include "inks.h"
#include "rcel.h"
#include "undo_fixture.h"
#include "undo_sites.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define NFRAMES 3

static void test_setup(void)
{
}

static void test_teardown(void)
{
	cmcb = NULL;
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	undo_modal_leave();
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

/* Two steps on frame 0, the second one undone: one undo and one redo entry. */
static void two_steps_one_undone(unsigned long* after_undo)
{
	undo_fixture_draw_pattern(1);
	save_undo();
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(2);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(3);
	mu_check(undo_perform() >= 0);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	*after_undo = undo_fixture_checksum();
}

/* Every way Undo is reached from inside Optics: the options and ink panels'
 * Undo button and Backspace go through menu_doundo, which calls vl.undoit;
 * Redo (`r`) goes through menu_doredo_undo. */
static void try_undo_every_way(VFUNC vl_undoit_saved)
{
	vl.undoit = vl_undoit_saved;
	menu_doundo();
	stack_undo();
	undo_perform();
}

static void try_redo_every_way(VFUNC vl_undoit_saved)
{
	vl.undoit = vl_undoit_saved;
	menu_doredo_undo();
	redo_perform();
}

MU_TEST(undo_inside_optics_does_nothing)
{
	unsigned long sum;

	mu_check(begin());
	two_steps_one_undone(&sum);
	undo_modal_enter(); /* what go_ado does */
	/* Even with the global handler still installed (the ink and options
	 * panels used to reach it), Undo changes nothing. */
	try_undo_every_way(stack_undo);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	undo_modal_leave();
}

MU_TEST(redo_inside_optics_does_nothing)
{
	unsigned long sum;

	mu_check(begin());
	two_steps_one_undone(&sum);
	undo_modal_enter();
	try_redo_every_way(stack_undo);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	undo_modal_leave();
}

MU_TEST(history_unchanged_after_leaving_optics)
{
	unsigned long sum, first;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	first = undo_fixture_checksum();
	two_steps_one_undone(&sum);
	undo_modal_enter();
	try_undo_every_way(stack_undo);
	try_redo_every_way(stack_undo);
	try_undo_every_way(stack_undo);
	undo_modal_leave();
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	/* Outside again, both directions work on the same history. */
	vl.undoit = stack_undo;
	mu_check(redo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == first);
	mu_check(undo_stack_count() == 0);
}


/* ---- A modal editor session is one undo step ---- */

static Celmu_cb g_celcb;

/* What do_cel_menu does around its menu loop. */
static void enter_anim_cel(void)
{
	undo_session_begin();
	memset(&g_celcb, 0, sizeof(g_celcb));
	cmcb = &g_celcb;
}

static void leave_anim_cel(void)
{
	cmcb = NULL;
	undo_session_end();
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

MU_TEST(undo_after_anim_cel_paste_reverses_the_paste)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(make_cel(9, 7, 20));
	save_undo();
	before = undo_fixture_checksum();
	enter_anim_cel();
	mu_check(cel_paste_render() >= Success); /* the Anim Cel Paste tool */
	dirties();
	after = undo_fixture_checksum();
	mu_check(after != before);
	leave_anim_cel();
	mu_check(undo_stack_count() == 1);
	mu_check(undo_fixture_checksum() == after);
	mu_check(undo_perform() >= Success);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= Success);
	mu_check(undo_fixture_checksum() == after);
}

MU_TEST(redo_unavailable_after_anim_cel_change)
{
	unsigned long sum;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	two_steps_one_undone(&sum);
	enter_anim_cel();
	mu_check(!redo_available());
	mu_check(cel_paste_render() >= Success);
	dirties();
	leave_anim_cel();
	mu_check(!redo_available());
	mu_check(redo_stack_count() == 0);
	mu_check(undo_stack_count() == 2);
	/* Redo cannot wipe the change; Undo takes it off */
	mu_check(redo_perform() < Success);
	mu_check(undo_perform() >= Success);
	mu_check(undo_fixture_checksum() == sum);
}

MU_TEST(undo_after_tween_tools_box_reverses_the_box)
{
	Rectangle r = {10, 10, 20, 20};
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	save_undo();
	before = undo_fixture_checksum();
	undo_session_begin(); /* tween_menu */
	box_apply(&r);        /* Tween > Tools > Box */
	after = undo_fixture_checksum();
	mu_check(after != before);
	mu_check(undo_stack_count() == 1); /* only the session's own entry */
	undo_session_end();
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= Success);
	mu_check(undo_fixture_checksum() == after);
}

MU_TEST(undo_after_anim_cel_get_restores_old_cel)
{
	Rectangle r = {4, 4, 13, 11};
	Fcelpos pos0, pos;
	int w, h;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(make_cel(9, 7, 20));
	get_fcelpos(thecel, &pos0);
	enter_anim_cel();
	mu_check(cel_from_rect(&r, false) >= Success); /* Get: the old cel is freed */
	mu_check(thecel != NULL);
	w = thecel->rc->width;
	h = thecel->rc->height;
	mu_check(w != 9 || h != 7);
	leave_anim_cel();
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	mu_check(thecel != NULL);
	mu_check(thecel->rc->width == 9 && thecel->rc->height == 7);
	get_fcelpos(thecel, &pos);
	mu_check(memcmp(&pos, &pos0, sizeof(pos)) == 0);
	mu_check(redo_perform() >= Success);
	mu_check(thecel != NULL && thecel->rc->width == w && thecel->rc->height == h);
}

MU_TEST(unchanged_modal_session_leaves_history_and_redo_alone)
{
	unsigned long sum;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	two_steps_one_undone(&sum);
	/* Anim Cel, Tween and Optics visits that change nothing */
	enter_anim_cel();
	leave_anim_cel();
	undo_session_begin();
	undo_session_end();
	undo_session_begin();
	undo_fixture_seek(1); /* looking around is not a change */
	undo_fixture_seek(0);
	undo_session_end();
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	mu_check(redo_perform() >= Success);
	mu_check(undo_stack_count() == 2);
}

/* The session entry's cel record carries the time it was written in its
 * header, and the capture at the end of the session writes a new one.  A
 * visit that changes nothing but outlasts a clock second is still
 * unchanged: age the entry's records instead of waiting for the clock. */
MU_TEST(unchanged_modal_session_across_a_second_is_unchanged)
{
	unsigned long sum;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	two_steps_one_undone(&sum);
	enter_anim_cel();
	mu_check(undo_fixture_age_undo_flics(".tmp", 5) >= 1);
	leave_anim_cel();
	undo_session_begin();
	mu_check(undo_fixture_age_undo_flics(".tmp", 5) >= 1);
	undo_session_end();
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	mu_check(redo_perform() >= Success);
	mu_check(undo_stack_count() == 2);
}

/* Only the record's own times are left out: a session that moves the cel
 * changes the record past its header and is still a step. */
MU_TEST(aged_modal_session_that_moves_the_cel_is_a_step)
{
	unsigned long sum;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	two_steps_one_undone(&sum);
	undo_session_begin();
	mu_check(undo_fixture_age_undo_flics(".tmp", 5) >= 1);
	translate_flicel(thecel, 3, 0);
	undo_session_end();
	mu_check(undo_stack_count() == 2);
	mu_check(redo_stack_count() == 0);
}

MU_TEST_SUITE(undo_modal_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_inside_optics_does_nothing);
	MU_RUN_TEST(redo_inside_optics_does_nothing);
	MU_RUN_TEST(history_unchanged_after_leaving_optics);
	MU_RUN_TEST(undo_after_anim_cel_paste_reverses_the_paste);
	MU_RUN_TEST(redo_unavailable_after_anim_cel_change);
	MU_RUN_TEST(undo_after_tween_tools_box_reverses_the_box);
	MU_RUN_TEST(undo_after_anim_cel_get_restores_old_cel);
	MU_RUN_TEST(unchanged_modal_session_leaves_history_and_redo_alone);
	MU_RUN_TEST(unchanged_modal_session_across_a_second_is_unchanged);
	MU_RUN_TEST(aged_modal_session_that_moves_the_cel_is_a_step);
}

int main(void)
{
	MU_RUN_SUITE(undo_modal_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
