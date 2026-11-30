/* test_undo_flic.c - Flic and Speed snapshot types of the undo stack. */

#include "minunit.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "auto.h"
#include "flx.h"
#include "inks.h"
#include "jfile.h"
#include "pentools.h"
#include "timemenu.h"
#include "timesels.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "undo_sites.h"
#include "vpsubs.h"

#ifdef WITH_POCO
#include "pocolib.h"
#include "qpoco.h"
#endif

#define NFRAMES 5

extern Minitime_data flxtime_data;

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

/* Give every frame its own pixels and palette; end on frame 0. */
static void paint_frames(unsigned long* sums)
{
	int i;

	for (i = 0; i < undo_fixture_frame_count(); i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(10 + i);
	}
	undo_fixture_seek(0);
	for (i = 0; i < undo_fixture_frame_count(); i++) {
		undo_fixture_seek(i);
		sums[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(0);
}

static int sums_match(const unsigned long* sums, int n)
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

MU_TEST(flic_snapshot_round_trip_restores_frames_cmaps_and_count)
{
	unsigned long sums[NFRAMES];
	unsigned long after[NFRAMES + 2];
	int i;

	mu_check(begin());
	paint_frames(sums);

	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	mu_check(insert_frames(2, 1) >= 0);
	mu_check(undo_fixture_frame_count() == NFRAMES + 2);
	/* Reuse free space in the live file before undoing. */
	undo_fixture_seek(0);
	undo_fixture_draw_pattern(99);
	for (i = 0; i < undo_fixture_frame_count(); i++) {
		undo_fixture_seek(i);
		after[i] = undo_fixture_checksum();
	}
	mu_check(after[0] != sums[0]);

	mu_check(undo_perform() >= 0);
	mu_check(sums_match(sums, NFRAMES));
	mu_check(redo_stack_count() == 1);

	mu_check(redo_perform() >= 0);
	mu_check(sums_match(after, NFRAMES + 2));
	mu_check(undo_perform() >= 0);
	mu_check(sums_match(sums, NFRAMES));
}

MU_TEST(flic_restore_resets_back_frame_cache)
{
	unsigned long sums[NFRAMES];

	mu_check(begin());
	paint_frames(sums);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	mu_check(insert_frames(1, 2) >= 0);
	vs.bframe_ix = 3;
	mu_check(undo_perform() >= 0);
	mu_check(vs.bframe_ix == 0);
	mu_check(redo_perform() >= 0);
	mu_check(vs.bframe_ix == 0);
}

MU_TEST(flic_restore_restores_frame_index_segment_and_overlays)
{
	unsigned long sums[NFRAMES];
	Fli_frame rec;
	Short_xy cpos;
	Rectangle fpos;
	Flx_overlay* o;

	mu_check(begin());
	paint_frames(sums);

	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frames_in_table) >= 0);
	memset(&rec, 0, sizeof(rec));
	rec.size = sizeof(rec);
	memset(&fpos, 0, sizeof(fpos));
	cpos.x = 7;
	cpos.y = 9;
	mu_check(add_flx_olayrec(&cpos, 3, &fpos, &rec, 2) >= 0);
	cpos.x = 11;
	mu_check(add_flx_olayrec(&cpos, 4, &fpos, &rec, 2) >= 0);

	undo_fixture_seek(2);
	vs.start_seg = 1;
	vs.stop_seg = 3;
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);

	free_flx_overlays(&flix);
	vs.start_seg = 0;
	vs.stop_seg = 4;
	undo_fixture_seek(4);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 2);
	mu_check(vs.start_seg == 1);
	mu_check(vs.stop_seg == 3);
	mu_check(flix.overlays != NULL);
	o = flix.overlays[2];
	mu_check(o != NULL);
	mu_check(o->cpos.x == 7 && o->cpos.y == 9 && o->cframe == 3);
	mu_check(o->next != NULL);
	mu_check(o->next->cpos.x == 11 && o->next->cframe == 4);
	mu_check(o->next->next == NULL);
	mu_check(flix.overlays[0] == NULL);

	/* and redo goes back to the post-operation state */
	mu_check(redo_perform() >= 0);
	mu_check(vs.stop_seg == 4);
	mu_check(flix.overlays == NULL || flix.overlays[2] == NULL);
}

static int find_undo_flc(const char* dir, char* out, size_t outsz)
{
	char path[PATH_MAX];
	char** names;
	int i, n;
	int found = 0;

	snprintf(path, sizeof(path), "%s/undo", dir);
	if ((n = undo_fixture_dir_names(path, &names)) < 0) {
		return 0;
	}
	for (i = 0; i < n; i++) {
		if (strstr(names[i], ".flc")) {
			snprintf(out, outsz, "%s/%s", path, names[i]);
			found++;
		}
	}
	undo_fixture_free_names(names, n);
	return found == 1;
}

MU_TEST(adopt_push_moves_old_file_without_copy)
{
	unsigned long sums[NFRAMES];
	char old_path[PATH_MAX], found[PATH_MAX];
	struct stat before, after;

	mu_check(begin());
	paint_frames(sums);
	scrub_cur_frame();
	flush_tflx();

	/* The operation builds a replacement; the old file is what we adopt. */
	snprintf(old_path, sizeof(old_path), "%s/old.flc", undo_fixture_dir());
	mu_check(pj_copyfile(tflxname, old_path) >= 0);
	mu_check(stat(old_path, &before) == 0);
	mu_check(insert_frames(3, 0) >= 0);

	mu_check(undo_push_flic_adopt(old_path) >= 0);
	mu_check(stat(old_path, &after) != 0); /* gone from the old place */
	mu_check(find_undo_flc(undo_fixture_dir(), found, sizeof(found)));
	mu_check(stat(found, &after) == 0);
	mu_check(after.st_ino == before.st_ino); /* same file, moved */
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(sums_match(sums, NFRAMES));
}

MU_TEST(undo_redo_speed_slider)
{
	mu_check(begin());
	flix.hdr.speed = 50;

	/* what the speed slider does when the value changes */
	mu_check(undo_push(UNDO_SPEED) >= 0);
	flix.hdr.speed = 90;

	mu_check(undo_perform() >= 0);
	mu_check(flix.hdr.speed == 50);
	mu_check(redo_perform() >= 0);
	mu_check(flix.hdr.speed == 90);
	mu_check(undo_perform() >= 0);
	mu_check(flix.hdr.speed == 50);
}

#ifdef WITH_POCO
MU_TEST(undo_redo_poco_set_speed)
{
	mu_check(begin());
	flix.hdr.speed = 40;
	po_libtime.plSetSpeed(60);
	mu_check(flix.hdr.speed == 60);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(flix.hdr.speed == 40);
	mu_check(redo_perform() >= 0);
	mu_check(flix.hdr.speed == 60);
}

/* The product path: a real script run, not a library call. */
MU_TEST(undo_redo_poco_set_speed_script)
{
	char path[1024];
	FILE* f;

	mu_check(begin());
	flix.hdr.speed = 40;
	undo_clear_all();
	snprintf(path, sizeof(path), "%s/speed.poc", undo_fixture_dir());
	f = fopen(path, "w");
	mu_check(f != NULL);
	fputs("void main(void)\n{\n\tSetSpeed(60);\n}\n", f);
	fclose(f);
	mu_check(qrun_poco(path, false) >= 0);
	mu_check(flix.hdr.speed == 60);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(flix.hdr.speed == 40);
	mu_check(redo_perform() >= 0);
	mu_check(flix.hdr.speed == 60);
	mu_check(undo_perform() >= 0);
	mu_check(flix.hdr.speed == 40);
}
#endif

/* Start from a fresh flic of n distinct frames, ending on frame 'at'. */
static int begin_painted(int n, int at)
{
	int i;

	if (undo_fixture_init(n) < 0 || undo_init() < 0) {
		return 0;
	}
	if (vl.ink == NULL) {
		attatch_inks();
	}
	vs.make_mask = vs.use_mask = 0;
	vs.multi = 0;
	for (i = 0; i < n; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(10 + i);
	}
	undo_fixture_seek(1);
	undo_fixture_seek(at);
	return 1;
}

static int frame_sums(unsigned long* sums, int max)
{
	int i, n = undo_fixture_frame_count(), at = vs.frame_ix;

	for (i = 0; i < n && i < max; i++) {
		undo_fixture_seek(i);
		sums[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(at);
	return n;
}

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

static void segment_effect(void)
{
	Autoarg aa;

	memset(&aa, 0, sizeof(aa));
	aa.avec = mutate_corner;
	vs.start_seg = 0;
	vs.stop_seg = 2;
	noask_do_auto(&aa, DOAUTO_SEGMENT);
}

/* Frame sums after 'prefix' on a fresh flic, measured in a run of its own:
 * reading the frames moves the temp flic's file position, which would write
 * out the very buffer the snapshot tests need left pending. */
static int reference_sums(int n, int at, void (*prefix)(void), unsigned long* sums, int max)
{
	int count;

	if (!begin_painted(n, at)) {
		return -1;
	}
	prefix();
	count = frame_sums(sums, max);
	undo_cleanup();
	undo_fixture_cleanup();
	return count;
}

static void prefix_spread(void)
{
	spread_flx_frames(2);
}

static void prefix_delete_restore(void)
{
	delete_some(1);
	restore_undoable();
}

static void prefix_total_restore(void)
{
	set_flx_length(8);
	restore_undoable();
}

/* Restore clears dirty_frame without writing the index, so the snapshot taken
 * by the next whole-flic push must still see the in-memory index. */
MU_TEST(flic_snapshot_after_spread_restore_insert_undo_matches)
{
	unsigned long want[16], got[16];
	int n = reference_sums(4, 0, prefix_spread, want, 16);

	mu_check(n == 8);
	mu_check(begin_painted(4, 0));
	prefix_spread();
	restore_undoable();
	insert_after_current(1);
	mu_check(undo_fixture_frame_count() == 9);
	mu_check(undo_perform() >= 0);
	mu_check(frame_sums(got, 16) == n);
	mu_check(memcmp(want, got, n * sizeof(want[0])) == 0);
}

MU_TEST(flic_snapshot_after_delete_restore_segment_undo_matches)
{
	unsigned long want[16], got[16];
	int n = reference_sums(5, 2, prefix_delete_restore, want, 16);

	mu_check(n == 4);
	mu_check(begin_painted(5, 2));
	prefix_delete_restore();
	segment_effect();
	mu_check(undo_perform() >= 0);
	mu_check(frame_sums(got, 16) == n);
	mu_check(memcmp(want, got, n * sizeof(want[0])) == 0);
}

MU_TEST(flic_snapshot_after_total_frames_restore_spread_undo_matches)
{
	unsigned long want[32], got[32];
	int n = reference_sums(5, 2, prefix_total_restore, want, 32);

	mu_check(n == 8);
	mu_check(begin_painted(5, 2));
	prefix_total_restore();
	spread_flx_frames(2);
	mu_check(undo_perform() >= 0);
	mu_check(frame_sums(got, 32) == n);
	mu_check(memcmp(want, got, n * sizeof(want[0])) == 0);
}

/* Frame-type Undo and Redo hide the overlays while they restore and show them
 * again afterwards, so the hide count ends where it started. */
MU_TEST(frame_undo_redo_keeps_olay_stack_balanced)
{
	mu_check(begin());
	flxtime_data.olay_stack = 0;
	undo_fixture_draw_pattern(1);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(2);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(3);
	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(redo_perform() >= 0);
	mu_assert_int_eq(0, flxtime_data.olay_stack);
	mu_check(!flx_olays_hidden());
	flxtime_data.olay_stack = 0;
}

/* A Flic restore that fails after hiding the overlays shows them again. */
MU_TEST(failed_flic_restore_keeps_olay_stack_balanced)
{
	char flc[PATH_MAX];
	FILE* f;
	void* tok;
	Errcode err;

	mu_check(begin());
	flxtime_data.olay_stack = 0;
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	mu_check(find_undo_flc(undo_fixture_dir(), flc, sizeof(flc)));
	f = fopen(flc, "wb");
	mu_check(f != NULL);
	fputs("not a flic file at all, just some bytes standing in for one", f);
	fclose(f);

	tok = undo_fixture_errors_to_stderr(true, NULL);
	err = undo_perform();
	undo_fixture_errors_to_stderr(false, tok);
	mu_check(err < Success);
	mu_assert_int_eq(0, flxtime_data.olay_stack);
	mu_check(!flx_olays_hidden());
	flxtime_data.olay_stack = 0;
}

/* Tool settings are not scene state: a Flic restore leaves the current ink's
 * strength and dither as they are, rather than reloading them from the
 * settings file (whose slow block is only written at Exit). */
static void set_ink(int strength, int dither)
{
	vl.ink->strength = strength;
	vl.ink->dither = dither;
}

MU_TEST(flic_undo_keeps_ink_strength_and_dither)
{
	mu_check(begin());
	if (vl.ink == NULL) {
		attatch_inks();
	}
	mu_check(vl.ink != NULL);
	set_ink(50, 0);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	set_ink(77, 1);
	mu_check(undo_perform() >= 0);
	mu_assert_int_eq(77, vl.ink->strength);
	mu_assert_int_eq(1, vl.ink->dither);
}

MU_TEST(flic_redo_keeps_ink_strength_and_dither)
{
	mu_check(begin());
	if (vl.ink == NULL) {
		attatch_inks();
	}
	mu_check(vl.ink != NULL);
	set_ink(50, 0);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	mu_check(undo_perform() >= 0);
	set_ink(63, 1);
	mu_check(redo_perform() >= 0);
	mu_assert_int_eq(63, vl.ink->strength);
	mu_assert_int_eq(1, vl.ink->dither);
}

/* ---- undof after a whole-flic push ---- */

static unsigned long rcel_sum(Rcel* c)
{
	unsigned long sum = 5381;
	Pixel row[1024];
	int x, y, i;

	for (y = 0; y < c->height; y++) {
		pj_get_hseg(c, row, 0, y, c->width);
		for (x = 0; x < c->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	for (i = 0; i < c->cmap->num_colors; i++) {
		sum = sum * 33 + c->cmap->ctab[i].r;
		sum = sum * 33 + c->cmap->ctab[i].g;
		sum = sum * 33 + c->cmap->ctab[i].b;
	}
	return sum;
}

/* Four distinct frames, on frame 1 with an edit not yet written out. */
static int begin_dirty_frame(void)
{
	if (!begin_painted(4, 1)) {
		return 0;
	}
	undo_fixture_draw_pattern(77);
	return dirty_frame != 0;
}

MU_TEST(flic_push_on_dirty_frame_keeps_undof_current)
{
	unsigned long pic;

	mu_check(begin_dirty_frame());
	pic = rcel_sum((Rcel*)vb.pencel);
	mu_check(undo_begin(UNDO_TIME_SEGMENT) >= Success);
	mu_check(rcel_sum((Rcel*)vb.pencel) == pic);
	mu_check(rcel_sum(undof) == pic);
	mu_check(vs.frame_ix == 1);
}

/* The overlay load takes its entry at the commit point, after save_undo();
 * the over/under blit then works against undof. */
MU_TEST(overlay_commit_on_dirty_frame_uses_current_undof)
{
	unsigned long pic;

	mu_check(begin_dirty_frame());
	pic = rcel_sum((Rcel*)vb.pencel);
	save_undo();
	overlay_commit_undo();
	mu_check(undo_stack_count() == 1);
	mu_check(rcel_sum(undof) == pic);
}

#ifdef WITH_POCO
/* A script that copies the undo screen onto the picture changes nothing when
 * undof holds the current frame. */
MU_TEST(poco_run_on_dirty_frame_undof_matches_picture)
{
	char path[1024];
	FILE* f;
	unsigned long pic;

	mu_check(begin_dirty_frame());
	pic = rcel_sum((Rcel*)vb.pencel);
	snprintf(path, sizeof(path), "%s/undof.poc", undo_fixture_dir());
	f = fopen(path, "w");
	mu_check(f != NULL);
	fprintf(f, "void main(void)\n{\n\tBlit(GetUndoScreen(), 0, 0, %d, %d, GetPicScreen(), 0, 0);\n}\n",
			vb.pencel->width, vb.pencel->height);
	fclose(f);
	mu_check(qrun_poco(path, false) >= 0);
	mu_check(undo_stack_count() == 1);
	mu_check(vs.frame_ix == 1);
	mu_check(rcel_sum((Rcel*)vb.pencel) == pic);
}
#endif

/* Any Undo or Redo leaves the flic with unsaved changes, even when the state
 * left behind had none (Flic > New calls cleans()). */
MU_TEST(undo_of_new_flic_marks_file_dirty)
{
	mu_check(begin());
	undo_fixture_draw_pattern(5);
	dirty_file = 1;
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	mu_check(empty_newflx() >= 0); /* what Flic > New does after its push */
	mu_check(!dirty_file);
	mu_check(undo_perform() >= 0);
	mu_check(dirty_file);
}

MU_TEST(redo_marks_file_dirty)
{
	mu_check(begin());
	undo_fixture_draw_pattern(5);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	mu_check(empty_newflx() >= 0);
	mu_check(undo_perform() >= 0);
	cleans(); /* as if the restored flic had been saved */
	mu_check(redo_perform() >= 0);
	mu_check(dirty_file);
}

MU_TEST(frame_undo_marks_file_dirty)
{
	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(2);
	cleans();
	mu_check(undo_perform() >= 0);
	mu_check(dirty_file);
	cleans();
	mu_check(redo_perform() >= 0);
	mu_check(dirty_file);
}

MU_TEST_SUITE(undo_flic_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(flic_snapshot_round_trip_restores_frames_cmaps_and_count);
	MU_RUN_TEST(flic_restore_resets_back_frame_cache);
	MU_RUN_TEST(flic_restore_restores_frame_index_segment_and_overlays);
	MU_RUN_TEST(adopt_push_moves_old_file_without_copy);
	MU_RUN_TEST(undo_redo_speed_slider);
	MU_RUN_TEST(flic_snapshot_after_spread_restore_insert_undo_matches);
	MU_RUN_TEST(flic_snapshot_after_delete_restore_segment_undo_matches);
	MU_RUN_TEST(flic_snapshot_after_total_frames_restore_spread_undo_matches);
	MU_RUN_TEST(flic_push_on_dirty_frame_keeps_undof_current);
	MU_RUN_TEST(overlay_commit_on_dirty_frame_uses_current_undof);
	MU_RUN_TEST(frame_undo_redo_keeps_olay_stack_balanced);
	MU_RUN_TEST(failed_flic_restore_keeps_olay_stack_balanced);
	MU_RUN_TEST(flic_undo_keeps_ink_strength_and_dither);
	MU_RUN_TEST(flic_redo_keeps_ink_strength_and_dither);
	MU_RUN_TEST(undo_of_new_flic_marks_file_dirty);
	MU_RUN_TEST(redo_marks_file_dirty);
	MU_RUN_TEST(frame_undo_marks_file_dirty);
#ifdef WITH_POCO
	MU_RUN_TEST(undo_redo_poco_set_speed);
	MU_RUN_TEST(undo_redo_poco_set_speed_script);
	MU_RUN_TEST(poco_run_on_dirty_frame_undof_matches_picture);
#endif
}

int main(void)
{
	MU_RUN_SUITE(undo_flic_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
