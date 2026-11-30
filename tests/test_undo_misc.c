/* test_undo_misc.c - smaller undo items: Speed keeps the frame, adopt pushes
 * redraw the buttons, Join Preview takes no snapshot, an unchanged screen
 * size keeps history. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "aaconfig.h"
#include "auto.h"
#include "flipath.h"
#include "composit.h"
#include "flicel.h"
#include "flx.h"
#include "inks.h"
#include "jfile.h"
#include "pentools.h"
#include "redo.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define NFRAMES 4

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
	if (vl.ink == NULL) {
		attatch_inks();
	}
	vs.multi = 0;
	vs.make_mask = vs.use_mask = 0;
	vl.undoit = stack_undo;
	return undo_init() >= 0;
}

MU_TEST(undo_speed_keeps_current_frame)
{
	LONG speed;

	mu_check(begin());
	undo_fixture_seek(2);
	speed = flix.hdr.speed;
	mu_check(undo_push(UNDO_SPEED) >= Success); /* the Speed slider's push */
	flix.hdr.speed = speed + 25;
	undo_fixture_seek(0);
	mu_check(undo_perform() >= Success);
	mu_check(flix.hdr.speed == speed);
	mu_check(undo_fixture_frame() == 0);
	undo_fixture_seek(3);
	mu_check(redo_perform() >= Success);
	mu_check(flix.hdr.speed == speed + 25);
	mu_check(undo_fixture_frame() == 3);
}

MU_TEST(all_mode_push_updates_undo_button_state)
{
	char old[512];
	bool u, r;

	mu_check(begin());
	undo_redo_redraw_buttons();
	mu_check(palet2_undo_button_disabled());
	options_buttons_disabled(&u, &r);
	mu_check(u);
	/* an All-frames operation hands its "before" flic to the stack */
	snprintf(old, sizeof(old), "%s/before_all.flx", undo_fixture_dir());
	flush_tflx();
	if (flix.xf != NULL) {
		xfflush(flix.xf);
	}
	mu_check(pj_copyfile(tflxname, old) >= Success);
	mu_check(undo_push_flic_adopt(old) >= Success);
	mu_check(undo_stack_count() == 1);
	mu_check(!palet2_undo_button_disabled());
	options_buttons_disabled(&u, &r);
	mu_check(!u);
}

MU_TEST(join_preview_takes_no_snapshot)
{
	char path[512];
	uint64_t copies;
	int i;

	mu_check(begin());
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(i + 1);
	}
	undo_fixture_seek(0);
	snprintf(path, sizeof(path), "%s/join_b.flc", undo_fixture_dir());
	mu_check(sv_fli(path) >= Success);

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

	copies = undo_flic_snapshot_count();
	(void)render_composite(true);
	mu_check(undo_flic_snapshot_count() == copies);
	mu_check(undo_stack_count() == 0);
	mu_check(undo_fixture_frame_count() == NFRAMES);

	free_fcel(&ccb.fcela);
	free_fcel(&ccb.fcelb);
	pj_freez(&ccb.tflxpath);
}

MU_TEST(unchanged_screen_size_keeps_history)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	mu_check(undo_begin(UNDO_FRAME) >= Success);
	undo_fixture_draw_pattern(2);
	after = undo_fixture_checksum();
	mu_check(undo_begin(UNDO_FRAME) >= Success);
	undo_fixture_draw_pattern(3);
	mu_check(undo_perform() >= Success);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	scrub_cur_frame();

	/* the size dialog cancelled, or confirmed with the same size */
	mu_check(set_penwndo_size(vb.pencel->width, vb.pencel->height) >= Success);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);

	fli_abs_tseek(vb.pencel, vs.frame_ix); /* the frame comes back from the flic */
	save_undo();
	mu_check(undo_fixture_checksum() == after);
	mu_check(undo_perform() >= Success);
	mu_check(undo_fixture_checksum() == before);
}

MU_TEST_SUITE(undo_misc_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_speed_keeps_current_frame);
	MU_RUN_TEST(all_mode_push_updates_undo_button_state);
	MU_RUN_TEST(join_preview_takes_no_snapshot);
	MU_RUN_TEST(unchanged_screen_size_keeps_history);
}

int main(void)
{
	MU_RUN_SUITE(undo_misc_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
