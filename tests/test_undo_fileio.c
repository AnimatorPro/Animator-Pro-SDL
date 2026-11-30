/* test_undo_fileio.c - file failures while taking or restoring snapshots. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "aaconfig.h"
#include "flipath.h"
#include "raster.h"
#include "composit.h"
#include "flicel.h"
#include "flx.h"
#include "jfile.h"
#include "jimk.h"
#include "rcel.h"
#include "timemenu.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define NFRAMES 4

static void* err_token;

static void test_setup(void)
{
}

static void test_teardown(void)
{
	pj_fault_copy = 0;
	pj_fault_rename = 0;
	pj_fault_open_read = NULL;
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	undo_cleanup();
	undo_fixture_cleanup();
	undo_fixture_errors_to_stderr(false, err_token);
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	err_token = undo_fixture_errors_to_stderr(true, NULL); /* errors must not wait for a click */
	return undo_init() >= 0;
}

static void undo_path(char* buf, size_t size, const char* name)
{
	snprintf(buf, size, "%s/undo/%s", vconfg.temp_path, name);
}

static int file_exists(const char* path)
{
	struct stat sb;

	return stat(path, &sb) == 0;
}

/* Files in the undo directory. */
static int undo_dir_files(void)
{
	char dir[PATH_MAX];
	char** names;
	int n;

	snprintf(dir, sizeof(dir), "%s/undo", vconfg.temp_path);
	if ((n = undo_fixture_dir_names(dir, &names)) >= 0) {
		undo_fixture_free_names(names, n);
	}
	return n;
}

/* Give every frame its own pixels; end on frame 0. */
static void paint_frames(unsigned long* sums)
{
	int i;

	for (i = 0; i < undo_fixture_frame_count(); i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(20 + i);
	}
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

/* ---- Copies ---- */

MU_TEST(cpfile_read_error_fails_the_copy)
{
	char src[PATH_MAX];
	char dst[PATH_MAX];
	FILE* f;
	Errcode which = Success;
	long i;

	mu_check(begin());
	snprintf(src, sizeof(src), "%s/copy_src.bin", undo_fixture_dir());
	snprintf(dst, sizeof(dst), "%s/copy_dst.bin", undo_fixture_dir());
	f = fopen(src, "wb");
	mu_check(f != NULL);
	for (i = 0; i < 3 * PJ_COPY_FILE_BLOCK + 17; i++) {
		fputc((int)(i * 7), f);
	}
	fclose(f);

	/* a good copy still works */
	mu_check(pj_cpfile(src, dst, &which) >= Success);
	mu_assert_int_eq(Success, which);
	mu_check(undo_fixture_file_sum(src) == undo_fixture_file_sum(dst));
	pj_delete(dst);

	/* a read error part way through is not end of file */
	pj_fault_copy = 1;
	mu_check(pj_cpfile(src, dst, &which) < Success);
	mu_assert_int_eq(Err_read, which);
	mu_check(!file_exists(dst));

	/* the same through the clone path */
	pj_fault_copy = 1;
	mu_check(pj_clonefile(src, dst) < Success);
	mu_check(!file_exists(dst));

#ifndef _WIN32
	/* a real read error: a directory opens but cannot be read */
	which = Success;
	mu_check(pj_cpfile(undo_fixture_dir(), dst, &which) < Success);
	mu_check(!file_exists(dst));
#endif
}

MU_TEST(failed_flic_snapshot_leaves_no_partial_file)
{
	unsigned long sums[NFRAMES];

	mu_check(begin());
	paint_frames(sums);
	mu_assert_int_eq(0, undo_dir_files());

	pj_fault_copy = 1;
	mu_check(undo_push(UNDO_TIME_SEGMENT) < Success);
	mu_check(!undo_available());
	mu_assert_int_eq(0, undo_dir_files());
	mu_check(sums_match(sums, NFRAMES));
}

MU_TEST(failed_restore_leaves_no_restore_tmp)
{
	unsigned long sums[NFRAMES];
	char path[PATH_MAX];

	mu_check(begin());
	paint_frames(sums);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= Success);
	undo_fixture_seek(1);
	undo_fixture_draw_pattern(99);
	undo_fixture_seek(0);
	undo_fixture_seek(1);
	sums[1] = undo_fixture_checksum();
	undo_fixture_seek(0);

	/* copy 1 is the redo snapshot, copy 2 stages the undo snapshot */
	pj_fault_copy = 2;
	mu_check(undo_perform() < Success);
	mu_assert_int_eq(0, pj_fault_copy);
	undo_path(path, sizeof(path), "restore.tmp");
	mu_check(!file_exists(path));
	/* the live flic is untouched and nothing was half applied */
	mu_check(sums_match(sums, NFRAMES));
	mu_check(!redo_available());
}

/* ---- Flic restore swap ---- */

/* Paint, take a Flic entry, then change frame 1: sums_before is the state
 * the entry holds, sums_now the live state. */
static void flic_entry_then_change(unsigned long* sums_before, unsigned long* sums_now)
{
	paint_frames(sums_before);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= Success);
	undo_fixture_seek(1);
	undo_fixture_draw_pattern(77);
	undo_fixture_seek(0);
	memcpy(sums_now, sums_before, NFRAMES * sizeof(*sums_now));
	undo_fixture_seek(1);
	sums_now[1] = undo_fixture_checksum();
	undo_fixture_seek(0);
}

MU_TEST(flic_restore_rename_failure_keeps_live_flic)
{
	unsigned long before[NFRAMES];
	unsigned long now[NFRAMES];
	char real[PATH_MAX];
	char path[PATH_MAX];
	int which;

	/* every rename fails; then only the second one (the snapshot into place) */
	for (which = 0; which < 2; which++) {
		mu_check(begin());
		flic_entry_then_change(before, now);
		pj_fault_rename = which == 0 ? -1 : 2;
		mu_check(undo_perform() < Success);
		pj_fault_rename = 0;
		mu_check(file_exists(pj_real_path(tflxname, real, sizeof(real))));
		mu_check(sums_match(now, NFRAMES));
		undo_path(path, sizeof(path), "restore.tmp");
		mu_check(!file_exists(path));
		test_teardown();
	}
}

MU_TEST(flic_restore_rename_failure_keeps_entry)
{
	unsigned long before[NFRAMES];
	unsigned long now[NFRAMES];

	mu_check(begin());
	flic_entry_then_change(before, now);
	mu_assert_int_eq(1, (int)undo_stack_count());

	pj_fault_rename = -1;
	mu_check(undo_perform() < Success);
	pj_fault_rename = 0;
	/* the file was only held: the step stays for another try */
	mu_assert_int_eq(1, (int)undo_stack_count());
	mu_check(!redo_available());

	mu_check(undo_perform() >= Success);
	mu_check(sums_match(before, NFRAMES));
	mu_check(redo_perform() >= Success);
	mu_check(sums_match(now, NFRAMES));
}

/* ---- Dropping a Flic entry ---- */

/* Delete every Flic snapshot file in the undo directory. */
static void damage_flic_snapshots(void)
{
	char dir[PATH_MAX];
	char path[PATH_MAX];
	char** names;
	int i, n;

	snprintf(dir, sizeof(dir), "%s/undo", vconfg.temp_path);
	if ((n = undo_fixture_dir_names(dir, &names)) < 0) {
		return;
	}
	for (i = 0; i < n; i++) {
		if (strncmp(names[i], "time_", 5) == 0) {
			snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
			remove(path);
		}
	}
	undo_fixture_free_names(names, n);
}

MU_TEST(dropped_flic_entry_clears_older_frame_entries)
{
	unsigned long sums[NFRAMES + 1];
	int i;

	mu_check(begin());
	paint_frames(sums);
	/* an entry not tied to a frame, a Frame entry for frame 2, then a Flic
	 * step that shifts the frames */
	mu_check(undo_push(UNDO_ALT) >= Success);
	undo_fixture_seek(2);
	mu_check(undo_begin(UNDO_DRAW) >= Success);
	undo_fixture_draw_pattern(55);
	undo_fixture_seek(0);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= Success);
	mu_check(insert_frames(1, 0) >= Success);
	mu_assert_int_eq(NFRAMES + 1, undo_fixture_frame_count());
	for (i = 0; i < NFRAMES + 1; i++) {
		undo_fixture_seek(i);
		sums[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(0);
	mu_assert_int_eq(3, (int)undo_stack_count());

	/* the Flic entry cannot be restored and is dropped; the Frame entry
	 * under it names frame 2 of a flic that no longer exists, so it goes
	 * too; the swap screen entry stays */
	damage_flic_snapshots();
	mu_check(undo_perform() < Success);
	mu_assert_int_eq(1, (int)undo_stack_count());
	mu_check(sums_match(sums, NFRAMES + 1));
	mu_check(undo_perform() >= Success);
	mu_check(!undo_available());
	mu_check(sums_match(sums, NFRAMES + 1));
}

/* ---- Join ---- */

/* Join fails (its backup of the flic cannot be read back as a cel) and the
 * rebuild from that backup fails too: the flic is left as one empty frame.
 * The snapshot taken before the join is all that is left, so it stays and
 * Undo brings the animation back. */
MU_TEST(join_double_failure_keeps_snapshot_and_undo_restores_flic)
{
	unsigned long sums[NFRAMES];
	char path[PATH_MAX];
	Errcode err;

	mu_check(begin());
	paint_frames(sums);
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

	pj_fault_open_read = ram_tflx_name;
	err = render_composite(false);
	pj_fault_open_read = NULL;
	mu_check(err < Success);
	mu_assert_int_eq(1, undo_fixture_frame_count());
	mu_assert_int_eq(1, (int)undo_stack_count());
	mu_check(!redo_available());

	mu_check(undo_perform() >= Success);
	mu_check(sums_match(sums, NFRAMES));

	free_fcel(&ccb.fcela);
	free_fcel(&ccb.fcelb);
	pj_freez(&ccb.tflxpath);
}

/* ---- The cel temp image ---- */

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

/* Save a cel as the user's file 'name' and load it back, so the cel reads
 * its image from that file.  stale_temp leaves a different THECEL.FLC
 * behind, as an earlier Get or Clip would. */
static int load_user_cel(const char* name, bool stale_temp, char* path, size_t size)
{
	snprintf(path, size, "%s/%s", undo_fixture_dir(), name);
	if (!make_cel(9, 7, 20) || save_the_cel(path) < Success) {
		return 0;
	}
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	if (stale_temp) {
		if (!make_cel(9, 7, 90)) {
			return 0;
		}
		free_the_cel();
		pj_delete(cel_name);
	}
	return load_the_cel(path) >= Success && thecel != NULL;
}

MU_TEST(cel_named_mythecel_is_user_file)
{
	char path[PATH_MAX];
	int stale;

	for (stale = 0; stale < 2; stale++) {
		uint64_t count;

		mu_check(begin());
		vs.multi = 0;
		mu_check(load_user_cel("mythecel.flc", stale != 0, path, sizeof(path)));
		count = undo_stack_count();
		/* a snapshot copies the user's file, not the temp image */
		mu_check(undo_push(UNDO_CEL) >= Success);
		mu_assert_int_eq((int)count + 1, (int)undo_stack_count());
		test_teardown();
	}
}

MU_TEST(undo_after_clip_restores_loaded_mythecel)
{
	char path[PATH_MAX];
	unsigned long want;
	int stale;

	for (stale = 0; stale < 2; stale++) {
		mu_check(begin());
		vs.multi = 0;
		mu_check(load_user_cel("mythecel.flc", stale != 0, path, sizeof(path)));
		want = hash_rast((Raster*)thecel->rc);

		/* Clip: the cel is replaced by a new one */
		mu_check(undo_push(UNDO_CEL) >= Success);
		mu_check(make_cel(5, 5, 40));

		mu_check(undo_perform() >= Success);
		mu_check(thecel != NULL);
		if (thecel != NULL) {
			mu_check(hash_rast((Raster*)thecel->rc) == want);
			/* and the image file behind it holds the same picture */
			thecel->frame_loaded = -1;
			mu_check(seek_fcel_frame(thecel, 0) >= Success);
			mu_check(hash_rast((Raster*)thecel->rc) == want);
		}
		test_teardown();
	}
}

MU_TEST_SUITE(undo_fileio_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);

	MU_RUN_TEST(cpfile_read_error_fails_the_copy);
	MU_RUN_TEST(failed_flic_snapshot_leaves_no_partial_file);
	MU_RUN_TEST(failed_restore_leaves_no_restore_tmp);
	MU_RUN_TEST(flic_restore_rename_failure_keeps_live_flic);
	MU_RUN_TEST(flic_restore_rename_failure_keeps_entry);
	MU_RUN_TEST(dropped_flic_entry_clears_older_frame_entries);
	MU_RUN_TEST(join_double_failure_keeps_snapshot_and_undo_restores_flic);
	MU_RUN_TEST(cel_named_mythecel_is_user_file);
	MU_RUN_TEST(undo_after_clip_restores_loaded_mythecel);
}

int main(void)
{
	MU_RUN_SUITE(undo_fileio_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
