/* test_undo_refuse.c - an operation whose undo snapshot fails is refused.
 *
 * The snapshot is made to fail with the pj_fault_copy hook, so the copy of
 * the temp flic into the undo directory gets a read error. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "aaconfig.h"
#include "auto.h"
#include "composit.h"
#include "flicel.h"
#include "flipath.h"
#include "flx.h"
#include "inks.h"
#include "jfile.h"
#include "timemenu.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#ifdef WITH_POCO
#include "qpoco.h"
#endif

#define NFRAMES 4
#define MAXF 16

static void* quiet_token;

/* While on, the next file copy fails part way (pj_fault_copy): the copy of
 * the temp flic into the undo directory that the snapshot makes.  Turning it
 * off records whether that copy was reached. */
static bool snapshot_fault_armed;
static bool snapshot_fault_fired;

static void snapshot_fails(bool on)
{
	if (on) {
		pj_fault_copy = 1;
		snapshot_fault_fired = false;
	} else {
		snapshot_fault_fired = snapshot_fault_fired || (snapshot_fault_armed && pj_fault_copy == 0);
		pj_fault_copy = 0;
	}
	snapshot_fault_armed = on;
}

static void test_setup(void)
{
}

static void test_teardown(void)
{
	snapshot_fails(false);
	pj_fault_rename = 0;
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	int i;

	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	if (vl.ink == NULL) {
		attatch_inks();
	}
	if (undo_init() < 0) {
		return 0;
	}
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(10 + i);
	}
	undo_fixture_seek(1);
	undo_clear_all();
	return 1;
}

typedef struct {
	int frames;
	int frame_ix;
	unsigned long sum[MAXF];
} Scene;

static void snap(Scene* s)
{
	int i, here = vs.frame_ix;

	memset(s, 0, sizeof(*s));
	s->frames = flix.hdr.frame_count;
	s->frame_ix = here;
	for (i = 0; i < s->frames && i < MAXF; i++) {
		undo_fixture_seek(i);
		s->sum[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(here);
}

static bool same(const Scene* a, const Scene* b)
{
	return memcmp(a, b, sizeof(*a)) == 0;
}

/* One undo and one redo entry, so a refused op can be seen to keep both. */
static void make_history(void)
{
	undo_begin(UNDO_FRAME);
	undo_fixture_draw_pattern(77);
	undo_begin(UNDO_FRAME);
	undo_fixture_draw_pattern(78);
	undo_perform();
}

/* Run op with the undo directory read-only; the scene and both stacks must
 * come back as they were. */
static void refused(Errcode (*op)(void))
{
	Scene before, after;
	uint64_t undo_n, redo_n;

	mu_check(begin());
	make_history();
	undo_n = undo_stack_count();
	redo_n = redo_stack_count();
	mu_check(undo_n == 1 && redo_n == 1);
	snap(&before);
	snapshot_fails(true);
	mu_check(op() < Success);
	snapshot_fails(false);
	mu_check(snapshot_fault_fired);
	snap(&after);
	mu_check(same(&before, &after));
	mu_check(undo_stack_count() == undo_n);
	mu_check(redo_stack_count() == redo_n);
	/* and the history still works */
	mu_check(undo_perform() >= Success);
	mu_check(redo_perform() >= Success);
}

static Errcode op_insert(void)
{
	return insert_after_current(2);
}

static Errcode op_insert_a_frame(void)
{
	insert_a_frame();
	return flix.hdr.frame_count == NFRAMES ? Err_reported : Success;
}

static Errcode op_delete(void)
{
	return delete_some(1);
}

static Errcode op_set_length(void)
{
	return set_flx_length(NFRAMES + 3);
}

static Errcode op_spread(void)
{
	spread_flx_frames(2);
	return flix.hdr.frame_count == NFRAMES ? Err_reported : Success;
}

MU_TEST(insert_frames_refused_when_snapshot_fails)
{
	refused(op_insert);
}

MU_TEST(insert_a_frame_refused_when_snapshot_fails)
{
	refused(op_insert_a_frame);
}

MU_TEST(delete_frames_refused_when_snapshot_fails)
{
	refused(op_delete);
}

MU_TEST(set_length_refused_when_snapshot_fails)
{
	refused(op_set_length);
}

MU_TEST(spread_refused_when_snapshot_fails)
{
	refused(op_spread);
}

static Errcode op_set_first_frame(void)
{
	return set_first_frame(2);
}

MU_TEST(set_first_frame_refused_when_snapshot_fails)
{
	refused(op_set_first_frame);
}

static Errcode op_new_flic(void)
{
	return new_flic_same_size();
}

MU_TEST(new_flic_refused_when_snapshot_fails)
{
	refused(op_new_flic);
}

/* Clear with time mode All: the flic is rebuilt (one blank frame if that
 * fails), so it must not start without its snapshot. */
static Errcode op_clear_all(void)
{
	unsigned long sum = undo_fixture_checksum();

	empty_cleared_flx(200);
	return undo_fixture_checksum() != sum ? Success : Err_reported;
}

MU_TEST(clear_all_frames_refused_when_snapshot_fails)
{
	refused(op_clear_all);
}

/* Screen Size or Format asking for a new flic at the unchanged size: the old
 * temp flic becomes a Flic step.  The screen is already reopened by then, so
 * if that snapshot fails the old flic is gone and the history must go with
 * it: older Frame entries would land on the new flic's frames. */
static Errcode unchanged_resize(bool writable)
{
	Errcode err;

	flush_tflx();
	close_temp_flx();
	/* the old flic is moved into the undo directory, or copied if it can't be */
	pj_fault_rename = writable ? 0 : 1;
	snapshot_fails(!writable);
	err = retire_tempflx(true);
	snapshot_fails(false);
	pj_fault_rename = 0;
	if (empty_newflx() < Success) {
		return Err_reported;
	}
	return err;
}

MU_TEST(unchanged_resize_drops_history_when_snapshot_fails)
{
	mu_check(begin());
	make_history();
	mu_check(undo_stack_count() == 1 && redo_stack_count() == 1);
	mu_check(unchanged_resize(false) < Success);
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 0);
}

MU_TEST(unchanged_resize_keeps_history_as_a_flic_step)
{
	Scene before, after;

	mu_check(begin());
	make_history();
	snap(&before);
	mu_check(unchanged_resize(true) >= Success);
	mu_check(flix.hdr.frame_count != NFRAMES);
	mu_check(undo_stack_count() == 2);
	mu_check(redo_stack_count() == 0);
	mu_check(undo_perform() >= Success);
	snap(&after);
	after.frame_ix = before.frame_ix; /* the new flic started at frame 0 */
	mu_check(same(&before, &after));
}

/* A refusal keeps both stacks, and once the snapshot works again the same op
 * goes through as one more step. */
MU_TEST(refused_op_leaves_history_unchanged)
{
	Scene before, after;
	uint64_t n;

	refused(op_insert);
	n = undo_stack_count();
	snap(&before);
	mu_check(insert_after_current(2) >= Success);
	snap(&after);
	mu_check(after.frames == NFRAMES + 2);
	mu_check(undo_stack_count() == n + 1);
	mu_check(undo_perform() >= Success);
	snap(&after);
	mu_check(same(&before, &after));
}

#ifdef WITH_POCO
static Errcode op_poco_run(void)
{
	char path[1024];
	FILE* f;

	snprintf(path, sizeof(path), "%s/refuse.poc", undo_fixture_dir());
	f = fopen(path, "w");
	if (f == NULL) {
		return Err_create;
	}
	fputs("void main(void)\n{\n\tBox(2, 2, 20, 20);\n\tSetFrameCount(7);\n}\n", f);
	fclose(f);
	return qrun_poco(path, false);
}

MU_TEST(poco_run_refused_when_snapshot_fails)
{
	refused(op_poco_run);
}
#endif

/* ---- the keep-redo push sites ---- */

static Errcode mutate(void* data, int ix, int intween, int scale, Autoarg* aa)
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

static Errcode op_segment(void)
{
	Autoarg aa;

	memset(&aa, 0, sizeof(aa));
	aa.avec = mutate;
	vs.start_seg = 0;
	vs.stop_seg = NFRAMES - 1;
	return noask_do_auto(&aa, DOAUTO_SEGMENT);
}

MU_TEST(segment_effect_refused_when_snapshot_fails)
{
	refused(op_segment);
}

static Errcode op_join(void)
{
	char path[512];
	Errcode err;

	snapshot_fails(false);
	snprintf(path, sizeof(path), "%s/join_b.flc", undo_fixture_dir());
	if (sv_fli(path) < Success) {
		return Success; /* fails the test */
	}
	memset(&ccb, 0, sizeof(ccb));
	ccb.tflxpath = pj_malloc(sizeof(Flipath) * 2);
	ccb.maskpath = ccb.tflxpath + 1;
	ccb.maskpath->path[0] = 0;
	if (read_flx_path(&flix, ccb.tflxpath) < Success ||
		pdr_load_any_flicel(path, NULL, NULL, &ccb.fcelb) < Success) {
		return Success;
	}
	vs.co_type = COMP_CUT;
	vs.co_still = 1;
	vs.co_b_first = 0;
	ccb.transition_frames = 0;
	snapshot_fails(true);
	err = render_composite(false);
	snapshot_fails(false);
	free_fcel(&ccb.fcela);
	free_fcel(&ccb.fcelb);
	pj_freez(&ccb.tflxpath);
	return err;
}

MU_TEST(join_refused_when_snapshot_fails)
{
	refused(op_join);
}

MU_TEST_SUITE(undo_refuse_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(insert_frames_refused_when_snapshot_fails);
	MU_RUN_TEST(insert_a_frame_refused_when_snapshot_fails);
	MU_RUN_TEST(delete_frames_refused_when_snapshot_fails);
	MU_RUN_TEST(set_length_refused_when_snapshot_fails);
	MU_RUN_TEST(spread_refused_when_snapshot_fails);
	MU_RUN_TEST(set_first_frame_refused_when_snapshot_fails);
	MU_RUN_TEST(new_flic_refused_when_snapshot_fails);
	MU_RUN_TEST(clear_all_frames_refused_when_snapshot_fails);
	MU_RUN_TEST(unchanged_resize_drops_history_when_snapshot_fails);
	MU_RUN_TEST(unchanged_resize_keeps_history_as_a_flic_step);
	MU_RUN_TEST(refused_op_leaves_history_unchanged);
#ifdef WITH_POCO
	MU_RUN_TEST(poco_run_refused_when_snapshot_fails);
#endif
	MU_RUN_TEST(segment_effect_refused_when_snapshot_fails);
	MU_RUN_TEST(join_refused_when_snapshot_fails);
}

int main(void)
{
	MU_RUN_SUITE(undo_refuse_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
