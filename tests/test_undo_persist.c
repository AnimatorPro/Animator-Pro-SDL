/* test_undo_persist.c - undo history surviving Exit and relaunch. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "aaconfig.h"
#include "alt.h"
#include "flicel.h"
#include "flx.h"
#include "jimk.h"
#include "mask.h"
#include "pentools.h"
#include "rcel.h"
#include "timemenu.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define NFRAMES 3
#define MAX_STEPS 16

static void test_setup(void)
{
}

static void test_teardown(void)
{
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	pj_rcel_free(vl.alt_cel);
	vl.alt_cel = NULL;
	free_the_mask();
	vs.make_mask = vs.use_mask = 0;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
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

static unsigned long cel_sig(void)
{
	unsigned long sum;
	Fcelpos pos;
	const unsigned char* p = (const unsigned char*)&pos;
	size_t i;

	if (thecel == NULL) {
		return 1;
	}
	sum = hash_rast((Raster*)thecel->rc);
	get_fcelpos(thecel, &pos);
	for (i = 0; i < sizeof(pos); i++) {
		sum = sum * 33 + p[i];
	}
	return sum;
}

/* Everything an undo step can change, folded together. */
static unsigned long state_sig(void)
{
	unsigned long sum = undo_fixture_checksum();

	sum = sum * 31 + (unsigned long)undo_fixture_frame();
	sum = sum * 31 + (unsigned long)undo_fixture_frame_count();
	sum = sum * 31 + (unsigned long)flix.hdr.speed;
	sum = sum * 31 + (unsigned long)vs.start_seg;
	sum = sum * 31 + (unsigned long)vs.stop_seg;
	sum = sum * 31 + (unsigned long)flix.overlays_in_table;
	sum = sum * 31 + cel_sig();
	sum = sum * 31 + hash_rast((Raster*)vl.alt_cel);
	sum = sum * 31 + hash_rast(mask_rast);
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

/* Count entries in the undo directory (files only). */
static int undo_dir_files(void)
{
	char path[PATH_MAX];
	char** names;
	int i, entries;
	int n = 0;

	snprintf(path, sizeof(path), "%s/undo", undo_fixture_dir());
	if ((entries = undo_fixture_dir_names(path, &names)) < 0) {
		return -1;
	}
	for (i = 0; i < entries; i++) {
		if (names[i][0] != '.') {
			n++;
		}
	}
	undo_fixture_free_names(names, entries);
	return n;
}

static void undo_path(char* buf, size_t size, const char* name)
{
	snprintf(buf, size, "%s/undo/%s", undo_fixture_dir(), name);
}

static int file_exists(const char* path)
{
	struct stat sb;

	return stat(path, &sb) == 0;
}

/* Exit and start up again, as the program does. */
static Errcode relaunch(void)
{
	Errcode err = undo_save_manifest();

	if (err < Success) {
		return err;
	}
	undo_suspend();
	return undo_init();
}

static int hist_n;

/* One undoable step of every kind; hist_n counts the steps pushed. */
static void build_history(void)
{
	Fli_frame rec;
	Short_xy cpos;
	Rectangle fpos;
	Fcelpos before, now;
	hist_n = 0;

	/* Frame */
	undo_fixture_seek(1);
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(5);
	hist_n++;

	/* Flic, with an overlay and a segment recorded in the snapshot */
	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frames_in_table) >= 0);
	memset(&rec, 0, sizeof(rec));
	rec.size = sizeof(rec);
	memset(&fpos, 0, sizeof(fpos));
	cpos.x = 7;
	cpos.y = 9;
	mu_check(add_flx_olayrec(&cpos, 3, &fpos, &rec, 1) >= 0);
	vs.start_seg = 1;
	vs.stop_seg = 2;
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	undo_fixture_seek(2);
	undo_fixture_draw_pattern(6);
	free_flx_overlays(&flix);
	vs.start_seg = 0;
	vs.stop_seg = 1;
	hist_n++;

	/* Speed */
	flix.hdr.speed = 50;
	mu_check(undo_push(UNDO_SPEED) >= 0);
	flix.hdr.speed = 90;
	hist_n++;

	/* Cel (from none), then its position */
	mu_check(undo_push(UNDO_CEL) >= 0);
	mu_check(make_cel(9, 7, 20));
	hist_n++;
	get_fcelpos(thecel, &before);
	now = before;
	now.cent.x += 17;
	put_fcelpos(thecel, &now);
	refresh_flicel_pos(thecel);
	mu_check(undo_push_cel_position(&before) >= 0);
	hist_n++;

	/* Swap screen (from none) */
	mu_check(undo_push(UNDO_ALT) >= 0);
	mu_check(make_alt(2));
	hist_n++;

	/* Mask (from none) */
	mu_check(undo_push(UNDO_MASK) >= 0);
	mu_check(make_mask(3));
	hist_n++;

	/* A step that carries both aux objects with its frame */
	mu_check(undo_begin_aux(UNDO_DRAW, UNDO_AUX_ALT | UNDO_AUX_MASK) >= 0);
	undo_fixture_draw_pattern(8);
	mu_check(make_alt(5));
	mu_check(make_mask(7));
	hist_n++;
}

MU_TEST(history_round_trips_through_manifest_for_every_entry_type)
{
	unsigned long under[MAX_STEPS], over[MAX_STEPS];
	int n, i;

	mu_check(begin());
	build_history();
	n = hist_n;
	mu_assert_int_eq(n, (int)undo_stack_count());

	/* Walk the whole history down and back up, recording every state. */
	for (i = 0; i < n; i++) {
		mu_check(undo_perform() >= 0);
		under[i] = state_sig();
	}
	for (i = 0; i < n; i++) {
		mu_check(redo_perform() >= 0);
		over[i] = state_sig();
	}
	/* Leave the last three steps to redo. */
	for (i = 0; i < 3; i++) {
		mu_check(undo_perform() >= 0);
	}
	mu_assert_int_eq(n - 3, (int)undo_stack_count());
	mu_assert_int_eq(3, (int)redo_stack_count());

	mu_check(relaunch() >= 0);
	mu_assert_int_eq(n - 3, (int)undo_stack_count());
	mu_assert_int_eq(3, (int)redo_stack_count());

	for (i = 0; i < 3; i++) {
		mu_check(redo_perform() >= 0);
		mu_check(state_sig() == over[n - 3 + i]);
	}
	for (i = 0; i < n; i++) {
		mu_check(undo_perform() >= 0);
		mu_check(state_sig() == under[i]);
	}
	for (i = 0; i < n; i++) {
		mu_check(redo_perform() >= 0);
		mu_check(state_sig() == over[i]);
	}
}

MU_TEST(mask_flags_survive_relaunch)
{
	unsigned long before;

	mu_check(begin());
	mu_check(make_mask(3));
	vs.use_mask = 1;
	vs.make_mask = 0;
	before = hash_rast(mask_rast);
	qcreate_mask();
	mu_check(vs.make_mask && !vs.use_mask);
	mu_check(relaunch() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(hash_rast(mask_rast) == before);
	mu_check(!vs.make_mask);
	mu_check(vs.use_mask);
	mu_check(redo_perform() >= 0);
	mu_check(vs.make_mask && !vs.use_mask);
}

MU_TEST(undo_after_relaunch_restores_prior_state)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_seek(1);
	before = state_sig();
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(9);
	after = state_sig();
	mu_check(before != after);

	/* Exit */
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();
	mu_check(!undo_available());
	/* startup */
	mu_check(undo_init() >= 0);

	mu_check(undo_available());
	mu_check(undo_perform() >= 0);
	mu_check(state_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(state_sig() == after);
}

MU_TEST(manifest_with_wrong_stamp_is_discarded)
{
	LONG stamp;

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();

	stamp = flix.hdr.id.update_time;
	flix.hdr.id.update_time = stamp + 1; /* the temp flic changed */
	mu_check(undo_init() >= 0);
	flix.hdr.id.update_time = stamp;
	mu_check(!undo_available());
	mu_assert_int_eq(0, undo_dir_files());
}

static int truncate_manifest(long keep)
{
	char path[PATH_MAX];
	char buf[8192];
	FILE* f;
	size_t got;

	undo_path(path, sizeof(path), "manifest");
	f = fopen(path, "rb");
	if (f == NULL) {
		return 0;
	}
	got = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	if (keep < 0) {
		keep = (long)got + keep;
	}
	f = fopen(path, "wb");
	if (f == NULL) {
		return 0;
	}
	fwrite(buf, 1, (size_t)keep, f);
	fclose(f);
	return 1;
}

MU_TEST(corrupt_or_truncated_manifest_is_discarded)
{
	char path[PATH_MAX];
	FILE* f;
	int i;
	long cuts[3] = {2, 30, -3};

	for (i = 0; i < 3; i++) {
		mu_check(begin());
		mu_check(undo_begin(UNDO_DRAW) >= 0);
		undo_fixture_draw_pattern(4);
		mu_check(undo_begin(UNDO_DRAW) >= 0);
		undo_fixture_draw_pattern(5);
		mu_check(undo_save_manifest() >= 0);
		undo_suspend();
		mu_check(truncate_manifest(cuts[i]));
		mu_check(undo_init() >= 0);
		mu_check(!undo_available());
		mu_assert_int_eq(0, undo_dir_files());
		test_teardown();
	}

	/* garbage */
	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();
	undo_path(path, sizeof(path), "manifest");
	f = fopen(path, "wb");
	mu_check(f != NULL);
	fputs("this is not a manifest at all, not even close to one", f);
	fclose(f);
	mu_check(undo_init() >= 0);
	mu_check(!undo_available());
	mu_assert_int_eq(0, undo_dir_files());
}

MU_TEST(missing_snapshot_file_discards_history)
{
	char snap[PATH_MAX];
	char** names;
	int i, entries;
	char dir[PATH_MAX];

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(5);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	entries = undo_fixture_dir_names(dir, &names);
	mu_check(entries >= 0);
	snap[0] = '\0';
	for (i = 0; i < entries; i++) {
		if (strncmp(names[i], "draw_", 5) == 0) {
			undo_path(snap, sizeof(snap), names[i]);
			break;
		}
	}
	if (entries >= 0) {
		undo_fixture_free_names(names, entries);
	}
	mu_check(snap[0] != '\0');
	mu_check(remove(snap) == 0);

	mu_check(undo_init() >= 0);
	mu_check(!undo_available());
	mu_check(!redo_available());
	mu_assert_int_eq(0, undo_dir_files());
}

MU_TEST(quit_discards_history)
{
	char path[PATH_MAX];

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_dir_files() > 0);

	undo_exit(false); /* Quit */
	mu_assert_int_eq(0, undo_dir_files());
	mu_check(undo_init() >= 0);
	mu_check(!undo_available());
	undo_path(path, sizeof(path), "manifest");
	mu_check(!file_exists(path));
}

MU_TEST(exit_keeps_history_for_next_launch)
{
	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	undo_exit(true); /* Exit */
	mu_check(!undo_available());
	mu_check(undo_init() >= 0);
	mu_assert_int_eq(1, (int)undo_stack_count());
}

MU_TEST(orphan_undo_files_are_deleted_at_startup)
{
	char orphan[PATH_MAX];
	char kept[PATH_MAX];
	FILE* f;
	char** names;
	int i, entries;
	char dir[PATH_MAX];

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();

	undo_path(orphan, sizeof(orphan), "draw_1_000007.undo.cel");
	f = fopen(orphan, "wb");
	mu_check(f != NULL);
	fputs("x", f);
	fclose(f);

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	entries = undo_fixture_dir_names(dir, &names);
	mu_check(entries >= 0);
	kept[0] = '\0';
	for (i = 0; i < entries; i++) {
		if (strncmp(names[i], "draw_", 5) == 0 && strstr(names[i], "000007") == NULL) {
			undo_path(kept, sizeof(kept), names[i]);
		}
	}
	if (entries >= 0) {
		undo_fixture_free_names(names, entries);
	}
	mu_check(kept[0] != '\0');

	mu_check(undo_init() >= 0);
	mu_assert_int_eq(1, (int)undo_stack_count());
	mu_check(!file_exists(orphan));
	mu_check(file_exists(kept));

	/* and with no usable manifest, everything goes */
	f = fopen(orphan, "wb");
	mu_check(f != NULL);
	fclose(f);
	undo_clear_all();
	undo_suspend();
	mu_check(undo_init() >= 0);
	mu_assert_int_eq(0, undo_dir_files());
}

/* A Poco run's pre-run entry carries the whole cel: it comes back after a
 * relaunch, and the cel file survives the startup sweep. */
MU_TEST(persist_poco_entry_keeps_cel)
{
	unsigned long before, changed;

	mu_check(begin());
	mu_check(make_cel(20, 16, 40));
	before = cel_sig();
	mu_check(undo_begin_aux(UNDO_TIME_SEGMENT, UNDO_AUX_ALT | UNDO_AUX_MASK | UNDO_AUX_CEL) >= 0);
	mu_check(make_cel(12, 9, 90));
	changed = cel_sig();
	mu_check(changed != before);
	mu_check(relaunch() >= 0);
	mu_check(undo_available());
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == changed);
}

/* The cel's raster can differ from its image file (a script drew into it);
 * that copy is part of the entry and survives a relaunch and the sweep. */
MU_TEST(persist_cel_raster_survives_relaunch)
{
	unsigned long before, changed;

	mu_check(begin());
	mu_check(make_cel(20, 16, 40));
	pj_put_dot(thecel->rc, 250, 1, 1);
	pj_put_dot(thecel->rc, 251, 2, 2);
	before = cel_sig();
	mu_check(undo_push(UNDO_CEL) >= 0);
	mu_check(undo_begin_aux(UNDO_TIME_SEGMENT, UNDO_AUX_ALT | UNDO_AUX_MASK | UNDO_AUX_CEL) >= 0);
	mu_check(make_cel(12, 9, 90));
	changed = cel_sig();
	mu_check(relaunch() >= 0);
	mu_check(undo_stack_count() == 2);
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == changed);
	mu_check(undo_perform() >= 0);
	mu_check(make_cel(12, 9, 90));
	mu_check(undo_perform() >= 0); /* the UNDO_CEL entry */
	mu_check(cel_sig() == before);
}

MU_TEST(persist_poco_entry_keeps_no_cel)
{
	mu_check(begin());
	mu_check(undo_begin_aux(UNDO_TIME_SEGMENT, UNDO_AUX_CEL) >= 0);
	mu_check(make_cel(12, 9, 90));
	mu_check(relaunch() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(thecel == NULL);
}

static void older_manifest_is_rejected(int version)
{
	char path[PATH_MAX];
	FILE* f;

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();
	undo_path(path, sizeof(path), "manifest");
	f = fopen(path, "r+b");
	mu_check(f != NULL);
	mu_check(fseek(f, 4, SEEK_SET) == 0); /* the version word, after the magic */
	mu_check(fputc(version, f) == version);
	fclose(f);
	mu_check(undo_init() >= 0);
	mu_check(!undo_available());
}

MU_TEST(version_2_manifest_is_rejected)
{
	older_manifest_is_rejected(2);
}

/* version 3 had no cel raster file */
MU_TEST(version_3_manifest_is_rejected)
{
	older_manifest_is_rejected(3);
}

/* Exit saves over the manifest the previous Exit left behind; rename() on
 * Windows refuses an existing target, so the save must replace it. */
MU_TEST(manifest_save_replaces_existing_manifest)
{
	char path[PATH_MAX];
	char src[PATH_MAX];
	char buf[16];
	FILE* f;
	size_t n;

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_save_manifest() >= 0);
	undo_path(path, sizeof(path), "manifest");
	mu_check(file_exists(path));
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(5);
	mu_check(undo_save_manifest() >= 0); /* over the existing one */
	undo_suspend();
	mu_check(undo_init() >= 0);
	mu_assert_int_eq(2, (int)undo_stack_count());

	/* the replace-rename itself */
	undo_path(src, sizeof(src), "replace_src.tmp");
	undo_path(path, sizeof(path), "replace_dst.tmp");
	f = fopen(src, "wb");
	mu_check(f != NULL);
	fputs("new", f);
	fclose(f);
	f = fopen(path, "wb");
	mu_check(f != NULL);
	fputs("old contents", f);
	fclose(f);
	mu_check(pj_rename_replace(src, path) >= Success);
	mu_check(!file_exists(src));
	f = fopen(path, "rb");
	mu_check(f != NULL);
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	mu_assert_string_eq("new", buf);
	pj_delete(path);
}

/* ---- Validation against the open flic and this build ---- */

MU_TEST(manifest_with_out_of_range_frame_index_is_discarded)
{
	USHORT count;

	/* a frame entry beyond a Flic entry is checked against the flic that
	 * entry holds, not the current one: frame 2 of 3, then two frames go */
	mu_check(begin());
	undo_fixture_seek(2);
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	undo_fixture_seek(1);
	mu_check(delete_some(2) >= 0);
	mu_assert_int_eq(1, undo_fixture_frame_count());
	mu_assert_int_eq(2, (int)undo_stack_count());
	mu_check(relaunch() >= 0);
	mu_assert_int_eq(2, (int)undo_stack_count());
	test_teardown();

	/* an entry for a frame the flic does not have */
	mu_check(begin());
	undo_fixture_seek(2);
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	undo_fixture_seek(0);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();
	count = flix.hdr.frame_count;
	flix.hdr.frame_count = 2;
	mu_check(undo_init() >= 0);
	flix.hdr.frame_count = count;
	mu_check(!undo_available());
	mu_assert_int_eq(0, undo_dir_files());
}

/* The name of the first undo directory file starting with prefix. */
static int find_undo_file(const char* prefix, char* path, size_t size)
{
	char dir[PATH_MAX];
	char** names;
	int i, entries;
	int found = 0;

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	if ((entries = undo_fixture_dir_names(dir, &names)) < 0) {
		return 0;
	}
	for (i = 0; !found && i < entries; i++) {
		if (strncmp(names[i], prefix, strlen(prefix)) == 0) {
			snprintf(path, size, "%s/%s", dir, names[i]);
			found = 1;
		}
	}
	undo_fixture_free_names(names, entries);
	return found;
}

static int patch_file(const char* path, long offset, const void* bytes, size_t n)
{
	FILE* f = fopen(path, "r+b");
	int ok;

	if (f == NULL) {
		return 0;
	}
	ok = fseek(f, offset, SEEK_SET) == 0 && fwrite(bytes, 1, n, f) == n;
	return fclose(f) == 0 && ok;
}

static uint32_t read_u32_at(const char* path, long offset)
{
	FILE* f = fopen(path, "rb");
	unsigned char b[4] = {0, 0, 0, 0};

	if (f != NULL) {
		if (fseek(f, offset, SEEK_SET) != 0 || fread(b, 1, 4, f) != 4) {
			memset(b, 0, sizeof(b));
		}
		fclose(f);
	}
	return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

MU_TEST(manifest_with_mismatched_overlay_table_is_discarded)
{
	Fli_frame rec;
	Short_xy cpos;
	Rectangle fpos;
	char path[PATH_MAX];
	LONG fit;

	mu_check(begin());
	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frames_in_table) >= 0);
	memset(&rec, 0, sizeof(rec));
	rec.size = sizeof(rec);
	memset(&fpos, 0, sizeof(fpos));
	cpos.x = 7;
	cpos.y = 9;
	mu_check(add_flx_olayrec(&cpos, 0, &fpos, &rec, 1) >= 0);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= 0);
	free_flx_overlays(&flix);

	/* the table matches the snapshot: kept */
	mu_check(relaunch() >= 0);
	mu_assert_int_eq(1, (int)undo_stack_count());

	/* the snapshot's index is a different size than the table */
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();
	mu_check(find_undo_file("time_", path, sizeof(path)));
	fit = (LONG)read_u32_at(path, OFFSET(Flx_head, frames_in_table)) + 3;
	mu_check(patch_file(path, OFFSET(Flx_head, frames_in_table), &fit, sizeof(fit)));
	mu_check(undo_init() >= 0);
	mu_check(!undo_available());
	mu_assert_int_eq(0, undo_dir_files());
}

MU_TEST(manifest_from_different_abi_is_discarded)
{
	char path[PATH_MAX];
	uint32_t other;

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(undo_save_manifest() >= 0);
	undo_suspend();

	/* after magic and version: the pointer size the raw records were
	 * written with */
	undo_path(path, sizeof(path), "manifest");
	mu_assert_int_eq((int)sizeof(void*), (int)read_u32_at(path, 8));
	other = sizeof(void*) == 8 ? 4 : 8;
	mu_check(patch_file(path, 8, &other, 4));
	mu_check(undo_init() >= 0);
	mu_check(!undo_available());
	mu_assert_int_eq(0, undo_dir_files());
}

/* Plant files under the names the next Frame entries would get if the
 * clock stepped back to a time an earlier launch used, as persisted
 * snapshots from that launch would be. */
MU_TEST(snapshot_names_never_reuse_an_existing_file)
{
	char path[PATH_MAX];
	char planted[PATH_MAX * 2];
	const char* base;
	long long t;
	int c, i, dt, n_planted = 0;
	FILE* f;

	mu_check(begin());
	mu_check(undo_begin(UNDO_DRAW) >= 0);
	undo_fixture_draw_pattern(4);
	mu_check(find_undo_file("draw_", path, sizeof(path)));
	base = strrchr(path, '/') + 1;
	mu_check(sscanf(base, "draw_%lld_%d.", &t, &c) == 2);

	for (dt = -1; dt <= 2; dt++) {
		for (i = 1; i <= 4; i++) {
			snprintf(planted, sizeof(planted), "%s/undo/draw_%lld_%06d.undo.cel", undo_fixture_dir(),
					 t + dt, c + i);
			f = fopen(planted, "wb");
			mu_check(f != NULL);
			fputs("persisted", f);
			fclose(f);
			n_planted++;
		}
	}

	for (i = 0; i < 4; i++) {
		mu_check(undo_begin(UNDO_DRAW) >= 0);
		undo_fixture_draw_pattern(5 + i);
	}
	mu_assert_int_eq(5, (int)undo_stack_count());
	/* every planted file is still there, untouched, besides the 5 entries */
	mu_assert_int_eq(5 + n_planted, undo_dir_files());
	for (dt = -1; dt <= 2; dt++) {
		for (i = 1; i <= 4; i++) {
			char buf[32];
			size_t got;

			snprintf(planted, sizeof(planted), "%s/undo/draw_%lld_%06d.undo.cel", undo_fixture_dir(),
					 t + dt, c + i);
			f = fopen(planted, "rb");
			mu_check(f != NULL);
			if (f != NULL) {
				got = fread(buf, 1, sizeof(buf) - 1, f);
				buf[got] = '\0';
				fclose(f);
				mu_check(strcmp(buf, "persisted") == 0);
			}
		}
	}
}

MU_TEST_SUITE(undo_persist_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(history_round_trips_through_manifest_for_every_entry_type);
	MU_RUN_TEST(mask_flags_survive_relaunch);
	MU_RUN_TEST(undo_after_relaunch_restores_prior_state);
	MU_RUN_TEST(manifest_with_wrong_stamp_is_discarded);
	MU_RUN_TEST(persist_poco_entry_keeps_cel);
	MU_RUN_TEST(persist_cel_raster_survives_relaunch);
	MU_RUN_TEST(persist_poco_entry_keeps_no_cel);
	MU_RUN_TEST(version_2_manifest_is_rejected);
	MU_RUN_TEST(version_3_manifest_is_rejected);
	MU_RUN_TEST(corrupt_or_truncated_manifest_is_discarded);
	MU_RUN_TEST(missing_snapshot_file_discards_history);
	MU_RUN_TEST(quit_discards_history);
	MU_RUN_TEST(exit_keeps_history_for_next_launch);
	MU_RUN_TEST(manifest_save_replaces_existing_manifest);
	MU_RUN_TEST(orphan_undo_files_are_deleted_at_startup);
	MU_RUN_TEST(manifest_with_out_of_range_frame_index_is_discarded);
	MU_RUN_TEST(manifest_with_mismatched_overlay_table_is_discarded);
	MU_RUN_TEST(manifest_from_different_abi_is_discarded);
	MU_RUN_TEST(snapshot_names_never_reuse_an_existing_file);
}

int main(void)
{
	MU_RUN_SUITE(undo_persist_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
