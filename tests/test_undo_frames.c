/* test_undo_frames.c - frame-structure operations are undoable. */

#include "minunit.h"

#include <string.h>

#include "blue.h"
#include "flx.h"
#include "inks.h"
#include "jfile.h"
#include "pentools.h"
#include "timemenu.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#ifdef WITH_POCO
#include "pocolib.h"
extern PolibMisc po_libmisc;
#endif

#define NFRAMES 5
#define MAXN 16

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
	int i;

	if (undo_fixture_init(NFRAMES) < 0 || undo_init() < 0) {
		return 0;
	}
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(10 + i);
	}
	undo_fixture_seek(0);
	return 1;
}

static int snap(unsigned long* sums)
{
	int i, n = undo_fixture_frame_count();

	for (i = 0; i < n; i++) {
		undo_fixture_seek(i);
		sums[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(0);
	return n;
}

static int matches(const unsigned long* sums, int n)
{
	int i;

	if (undo_fixture_frame_count() != n) {
		return 0;
	}
	for (i = 0; i < n; i++) {
		undo_fixture_seek(i);
		if (undo_fixture_checksum() != sums[i]) {
			return 0;
		}
	}
	return 1;
}

/* Run op, reuse free space in the live file, undo, redo, undo.  One entry. */
static int round_trip(void (*op)(void), int expect_after_count)
{
	unsigned long before[MAXN], after[MAXN];
	int nb, na;

	nb = snap(before);
	op();
	if (undo_stack_count() != 1) {
		return 0;
	}
	if (expect_after_count && undo_fixture_frame_count() != expect_after_count) {
		return 0;
	}
	undo_fixture_seek(0);
	undo_fixture_draw_pattern(99);
	na = snap(after);
	if (undo_perform() < 0 || !matches(before, nb)) {
		return 0;
	}
	if (redo_perform() < 0 || !matches(after, na)) {
		return 0;
	}
	if (undo_perform() < 0 || !matches(before, nb)) {
		return 0;
	}
	return undo_stack_count() == 0 && redo_stack_count() == 1;
}

static void op_insert(void)
{
	undo_fixture_seek(1);
	insert_after_current(2);
}
static void op_delete(void)
{
	undo_fixture_seek(1);
	delete_some(2);
}
static void op_grow(void)
{
	set_flx_length(8);
}
static void op_shrink(void)
{
	set_flx_length(3);
}
static void op_spread(void)
{
	spread_flx_frames(2);
}
static void op_first(void)
{
	set_first_frame(2);
}
static void op_clear_all(void)
{
	empty_cleared_flx(0);
}
static void op_tween(void)
{
	undo_fixture_seek(1);
	attatch_inks();
	insert_tween();
}
#ifdef WITH_POCO
static void op_new_flic(void)
{
	po_libmisc.plNewFlic();
}
#endif

MU_TEST(undo_redo_insert_frames)
{
	mu_check(begin());
	mu_check(round_trip(op_insert, NFRAMES + 2));
}
MU_TEST(undo_redo_delete_frames)
{
	mu_check(begin());
	mu_check(round_trip(op_delete, NFRAMES - 2));
}
MU_TEST(undo_redo_total_frames_grow)
{
	mu_check(begin());
	mu_check(round_trip(op_grow, 8));
}
MU_TEST(undo_redo_total_frames_shrink)
{
	mu_check(begin());
	mu_check(round_trip(op_shrink, 3));
}
MU_TEST(undo_redo_spread_frames)
{
	mu_check(begin());
	mu_check(round_trip(op_spread, NFRAMES * 2));
}
MU_TEST(undo_redo_set_first_frame)
{
	mu_check(begin());
	mu_check(round_trip(op_first, NFRAMES));
}
MU_TEST(undo_redo_clear_all)
{
	mu_check(begin());
	mu_check(round_trip(op_clear_all, NFRAMES));
}
MU_TEST(undo_redo_tween_insert)
{
	mu_check(begin());
	mu_check(round_trip(op_tween, NFRAMES + 1));
}

/* Insert Tween run on frame ix, then Undo: the frame count goes back and
 * the current frame is ix again, showing its own image. */
static int tween_undo_lands_on(int ix)
{
	unsigned long sums[MAXN];

	if (!begin()) {
		return 0;
	}
	snap(sums);
	undo_fixture_seek(ix);
	attatch_inks();
	insert_tween();
	if (undo_fixture_frame_count() != NFRAMES + 1) {
		return 0;
	}
	if (undo_perform() < 0) {
		return 0;
	}
	return undo_fixture_frame_count() == NFRAMES && undo_fixture_frame() == ix &&
		   undo_fixture_checksum() == sums[ix];
}

MU_TEST(undo_insert_tween_returns_to_original_frame)
{
	mu_check(tween_undo_lands_on(1));
}
MU_TEST(undo_insert_tween_from_last_frame)
{
	mu_check(tween_undo_lands_on(NFRAMES - 1));
}
#ifdef WITH_POCO
MU_TEST(undo_redo_new_flic_same_size)
{
	mu_check(begin());
	mu_check(round_trip(op_new_flic, 1));
}
#endif

MU_TEST_SUITE(undo_frames_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_redo_insert_frames);
	MU_RUN_TEST(undo_redo_delete_frames);
	MU_RUN_TEST(undo_redo_total_frames_grow);
	MU_RUN_TEST(undo_redo_total_frames_shrink);
	MU_RUN_TEST(undo_redo_spread_frames);
	MU_RUN_TEST(undo_redo_set_first_frame);
	MU_RUN_TEST(undo_redo_clear_all);
	MU_RUN_TEST(undo_redo_tween_insert);
	MU_RUN_TEST(undo_insert_tween_returns_to_original_frame);
	MU_RUN_TEST(undo_insert_tween_from_last_frame);
#ifdef WITH_POCO
	MU_RUN_TEST(undo_redo_new_flic_same_size);
#endif
}

int main(void)
{
	MU_RUN_SUITE(undo_frames_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
