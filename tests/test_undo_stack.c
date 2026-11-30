/* test_undo_stack.c - the multi-step undo/redo stack. */

#include "minunit.h"

#include "pentools.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#include "fli.h"
#include "zoom.h"
#include "memory.h"


#define NFRAMES 5

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	return undo_init() >= 0;
}

/* One freehand stroke: snapshot via start_line_undo, draw, end. */
static void stroke(int seed)
{
	start_line_undo();
	undo_fixture_draw_pattern(seed);
	end_line_undo();
}

MU_TEST(freehand_stroke_undo_then_redo_restores_both_states)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	stroke(2);
	after = undo_fixture_checksum();
	mu_check(before != after);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

MU_TEST(undo_of_edit_on_other_frame_restores_that_frame_only)
{
	unsigned long f0, f2_before, f2_after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	f0 = undo_fixture_checksum();
	undo_fixture_seek(2);
	f2_before = undo_fixture_checksum();
	stroke(5);
	f2_after = undo_fixture_checksum();
	undo_fixture_seek(0);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 2);
	mu_check(undo_fixture_checksum() == f2_before);
	undo_fixture_seek(0);
	mu_check(undo_fixture_checksum() == f0);
	undo_fixture_seek(2);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == f2_after);
}

MU_TEST(redo_snapshot_is_taken_from_the_entry_frame)
{
	unsigned long f2_after;

	mu_check(begin());
	undo_fixture_seek(2);
	stroke(7);
	f2_after = undo_fixture_checksum();
	undo_fixture_seek(4);
	undo_fixture_draw_pattern(9); /* frame 4 differs from frame 2 */

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 2);
	mu_check(undo_perform() < 0); /* nothing else to undo */
	/* the redo entry must hold frame 2's edited state, not frame 4's */
	undo_fixture_seek(4);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_frame() == 2);
	mu_check(undo_fixture_checksum() == f2_after);
}

MU_TEST(new_operation_clears_redo_stack)
{
	mu_check(begin());
	stroke(1);
	stroke(2);
	mu_check(undo_perform() >= 0);
	mu_check(redo_available());
	mu_check(redo_stack_count() == 1);

	stroke(3);
	mu_check(!redo_available());
	mu_check(redo_stack_count() == 0);
	mu_check(undo_stack_count() == 2);
}

MU_TEST(redo_perform_keeps_remaining_redo_entries)
{
	mu_check(begin());
	stroke(1);
	stroke(2);
	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(redo_stack_count() == 2);
	mu_check(redo_perform() >= 0);
	mu_check(redo_stack_count() == 1);
	mu_check(undo_stack_count() == 1);
}

MU_TEST(pop_keeps_counts_accurate)
{
	mu_check(begin());
	stroke(1);
	stroke(2);
	mu_check(undo_stack_count() == 2);
	undo_pop();
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(redo_stack_count() == 1);
	redo_pop();
	mu_check(redo_stack_count() == 0);
	undo_pop(); /* empty: stays at zero */
	redo_pop();
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 0);
}

MU_TEST(undof_matches_frame_after_undo)
{
	unsigned long before;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	stroke(2);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(undof != NULL);
	{
		unsigned long cur = before, u;
		/* undof must hold the restored image: swap-compare via checksum */
		swap_undo();
		u = undo_fixture_checksum();
		swap_undo();
		mu_check(u == cur);
	}
}

MU_TEST(history_survives_frame_changes)
{
	unsigned long f1_before, f3_before;

	mu_check(begin());
	undo_fixture_seek(1);
	undo_fixture_draw_pattern(1);
	f1_before = undo_fixture_checksum();
	stroke(2);
	undo_fixture_seek(3);
	undo_fixture_draw_pattern(3);
	f3_before = undo_fixture_checksum();
	stroke(4);
	undo_fixture_seek(0);
	undo_fixture_seek(4);
	undo_fixture_seek(2);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 3);
	mu_check(undo_fixture_checksum() == f3_before);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 1);
	mu_check(undo_fixture_checksum() == f1_before);
}

/* Make one undoable edit so the stack is non-empty. */
static int make_history(void)
{
	if (!begin()) {
		return 0;
	}
	stroke(1);
	return undo_available();
}

static int stub_calls;
static void stub_undo(void)
{
	stub_calls++;
}

MU_TEST(menu_doundo_calls_installed_undoit)
{
	VFUNC old = vl.undoit;

	stub_calls = 0;
	vl.undoit = stub_undo;
	menu_doundo();
	vl.undoit = old;
	mu_check(stub_calls == 1);
}

MU_TEST(default_undoit_is_stack_undo)
{
	unsigned long before;

	mu_check(begin());
	before = undo_fixture_checksum();
	stroke(3);
	vl.undoit = stack_undo;
	menu_doundo();
	mu_check(undo_fixture_checksum() == before);
	vl.undoit = NULL;
}

MU_TEST(null_undoit_disables_undo)
{
	unsigned long after;

	mu_check(make_history());
	after = undo_fixture_checksum();
	vl.undoit = NULL;
	menu_doundo();
	menu_doredo_undo();
	mu_check(undo_fixture_checksum() == after);
	mu_check(undo_available());
}

MU_TEST(true_redo_entry_point_reverses_last_undo)
{
	unsigned long before, after;

	mu_check(begin());
	before = undo_fixture_checksum();
	stroke(4);
	after = undo_fixture_checksum();
	vl.undoit = stack_undo;
	menu_doundo();
	mu_check(undo_fixture_checksum() == before);
	menu_doredo_undo();
	mu_check(undo_fixture_checksum() == after);
	vl.undoit = NULL;
}

static int redo_calls;
static void stub_redo(bool edit)
{
	(void)edit;
	redo_calls++;
}

MU_TEST(menu_doredo_still_repeats_last_tool)
{
	VFUNC old = vl.redoit;

	redo_calls = 0;
	vl.redoit = (VFUNC)stub_redo;
	menu_doredo();
	vl.redoit = old;
	mu_check(redo_calls == 1);
}

MU_TEST(load_flic_clears_history)
{
	/* resize_load_fli starts with begin_flic_load(); the full loader needs
	 * picture drivers and modal error boxes, so test the barrier step. */
	mu_check(make_history());
	begin_flic_load();
	pop_most();
	rezoom();
	mu_check(!undo_available());
	mu_check(!redo_available());
}

MU_TEST(reset_clears_history)
{
	mu_check(make_history());
	mu_check(open_default_flx() >= 0);
	mu_check(!undo_available());
}

/* A new size is a history barrier (the same size is not; see
 * test_undo_misc.c unchanged_screen_size_keeps_history). */
MU_TEST(resize_clears_history)
{
	mu_check(make_history());
	set_penwndo_size(UNDO_FIXTURE_WIDTH + 8, UNDO_FIXTURE_HEIGHT);
	mu_check(!undo_available());
	set_penwndo_size(UNDO_FIXTURE_WIDTH, UNDO_FIXTURE_HEIGHT);
}

MU_TEST_SUITE(undo_stack_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(freehand_stroke_undo_then_redo_restores_both_states);
	MU_RUN_TEST(undo_of_edit_on_other_frame_restores_that_frame_only);
	MU_RUN_TEST(redo_snapshot_is_taken_from_the_entry_frame);
	MU_RUN_TEST(new_operation_clears_redo_stack);
	MU_RUN_TEST(redo_perform_keeps_remaining_redo_entries);
	MU_RUN_TEST(pop_keeps_counts_accurate);
	MU_RUN_TEST(undof_matches_frame_after_undo);
	MU_RUN_TEST(history_survives_frame_changes);
	MU_RUN_TEST(menu_doundo_calls_installed_undoit);
	MU_RUN_TEST(default_undoit_is_stack_undo);
	MU_RUN_TEST(null_undoit_disables_undo);
	MU_RUN_TEST(true_redo_entry_point_reverses_last_undo);
	MU_RUN_TEST(menu_doredo_still_repeats_last_tool);
	MU_RUN_TEST(load_flic_clears_history);
	MU_RUN_TEST(reset_clears_history);
	MU_RUN_TEST(resize_clears_history);
}

int main(void)
{
	MU_RUN_SUITE(undo_stack_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
