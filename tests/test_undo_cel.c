/* test_undo_cel.c - the cel (and its position) as undoable objects. */

#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <sys/utime.h>
#else
#include <utime.h>
#endif

#include "a3d.h"
#include "auto.h"
#include "celmenu.h"
#include "flicel.h"
#include "gfx.h"
#include "inks.h"
#include "jimk.h"
#include "flipath.h"
#include "pentools.h"
#include "poly.h"
#include "rcel.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define NFRAMES 3
#define MAXF 8

static void* quiet_token;

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL); /* errors must not wait for a click */
	vs.multi = 0;
	return undo_init() >= 0;
}

/* Hash of the cel image and position; 1 when there is no cel. */
static unsigned long cel_sig(void)
{
	unsigned long sum = 5381;
	Pixel row[1024];
	Rcel* rc;
	Fcelpos pos;
	const unsigned char* p = (const unsigned char*)&pos;
	int x, y;

	if (thecel == NULL) {
		return 1;
	}
	rc = thecel->rc;
	for (y = 0; y < rc->height; y++) {
		pj_get_hseg(rc, row, 0, y, rc->width);
		for (x = 0; x < rc->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	get_fcelpos(thecel, &pos);
	for (x = 0; x < (int)sizeof(pos); x++) {
		sum = sum * 33 + p[x];
	}
	return sum;
}

/* Install a w x h cel filled with 'color' (not undoable). */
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

static unsigned long rast_sum(Rcel* rc)
{
	unsigned long sum = 5381;
	Pixel row[1024];
	int x, y;

	for (y = 0; y < rc->height; y++) {
		pj_get_hseg(rc, row, 0, y, rc->width);
		for (x = 0; x < rc->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	return sum;
}

/* A cel's image flic as it is on disk. */
typedef struct {
	int frames;
	unsigned long sum[MAXF]; /* each frame's pixels */
	unsigned long file;      /* the file's bytes */
} CelImage;

static void image_of(const char* path, CelImage* im)
{
	memset(im, 0, sizeof(*im));
	im->frames = undo_fixture_flic_frames(path, im->sum, MAXF);
	im->file = undo_fixture_file_sum(path);
}

static bool same_frames(const CelImage* a, const CelImage* b)
{
	return a->frames == b->frames && memcmp(a->sum, b->sum, sizeof(a->sum)) == 0;
}

/* Every frame of the cel, seen through the cel itself, matches im; the cel
 * is left on frame 'back'. */
static bool cel_frames_match(const CelImage* im, int back)
{
	int i;
	bool ok = thecel != NULL && thecel->flif.hdr.frame_count == im->frames;

	for (i = 0; ok && i < im->frames; i++) {
		ok = seek_fcel_frame(thecel, i) >= Success && rast_sum(thecel->rc) == im->sum[i];
	}
	return ok && seek_fcel_frame(thecel, back) >= Success;
}

/* Draw a different pattern on every flic frame and Get an animated cel over
 * all of them (Get with Time Select on: one cel frame per flic frame).  The
 * cel's image is THECEL.FLC.  Not undoable. */
static int make_anim_cel(void)
{
	Rectangle r;
	Errcode err;
	int i;

	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(i + 1);
	}
	undo_fixture_seek(0);
	r.x = 4;
	r.y = 5;
	r.width = 24;
	r.height = 18;
	vs.multi = 1;
	vs.time_mode = DOAUTO_ALL;
	free_the_cel();
	err = cel_from_rect(&r, true);
	vs.multi = 0;
	return err >= Success && thecel != NULL && thecel->flif.hdr.frame_count == NFRAMES;
}

/* Undo then redo the top step and check both ends against 'before'/'after'. */
static void check_round_trip(unsigned long before, unsigned long after)
{
	mu_check(before != after);
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == after);
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == before);
}

MU_TEST(undo_redo_cel_clip)
{
	unsigned long before, after;
	int x, y;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	before = cel_sig();

	pj_set_rast(vb.pencel, vs.inks[0]);
	for (y = 30; y < 50; y++) {
		for (x = 40; x < 70; x++) {
			pj_put_dot(vb.pencel, (Pixel)(100 + ((x ^ y) & 7)), x, y);
		}
	}
	mu_check(clip_cel() >= 0);
	mu_check(thecel != NULL);
	after = cel_sig();
	mu_check(undo_stack_count() == 1);
	check_round_trip(before, after);
}

MU_TEST(undo_redo_cel_get)
{
	unsigned long before, after;
	Rectangle rect;

	mu_check(begin());
	undo_fixture_draw_pattern(3);
	mu_check(make_cel(9, 7, 20));
	before = cel_sig();

	rect.x = 5;
	rect.y = 6;
	rect.width = 24;
	rect.height = 18;
	/* cut_out_cel runs this after the user has picked the rectangle. */
	mu_check(cel_get_rect(&rect) >= 0);
	mu_check(thecel != NULL);
	after = cel_sig();
	check_round_trip(before, after);
}

MU_TEST(undo_redo_cel_get_from_no_cel)
{
	unsigned long after;
	Rectangle rect;

	mu_check(begin());
	undo_fixture_draw_pattern(3);
	mu_check(thecel == NULL);
	rect.x = 5;
	rect.y = 6;
	rect.width = 24;
	rect.height = 18;
	mu_check(cel_get_rect(&rect) >= 0);
	after = cel_sig();
	mu_check(after != 1);
	mu_check(undo_perform() >= 0);
	mu_check(thecel == NULL);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == after);
}

MU_TEST(undo_redo_cel_lasso)
{
	unsigned long before, after;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	before = cel_sig();

	/* lasso_cel hands the user's polygon to this, which pushes and replaces
	 * the cel with the lassoed region. */
	{
		Poly shape;
		static const SHORT pts[4][2] = {{20, 20}, {70, 25}, {60, 70}, {15, 55}};
		int i;

		clear_struct(&shape);
		for (i = 0; i < 4; i++) {
			LLpoint* pt = new_poly_point(&shape);

			mu_check(pt != NULL);
			pt->x = pts[i][0];
			pt->y = pts[i][1];
			pt->z = 0;
		}
		mu_check(lasso_cel_from_poly(&shape, NULL) >= 0);
		mu_check(thecel != NULL);
	}
	after = cel_sig();
	check_round_trip(before, after);
}

MU_TEST(undo_redo_cel_load)
{
	unsigned long before, after;
	char path[PATH_MAX];

	mu_check(begin());
	mu_check(make_cel(13, 9, 80));
	snprintf(path, sizeof(path), "%s/loadme.cel", undo_fixture_dir());
	mu_check(save_the_cel(path) >= 0);
	after = cel_sig();

	mu_check(make_cel(9, 7, 20));
	before = cel_sig();
	mu_check(load_the_cel(path) >= 0);
	mu_check(thecel != NULL);
	mu_check(cel_sig() != before);
	mu_check(undo_stack_count() == 1);
	after = cel_sig();
	check_round_trip(before, after);
}

MU_TEST(undo_redo_cel_load_from_no_cel)
{
	char path[PATH_MAX];
	unsigned long after;

	mu_check(begin());
	mu_check(make_cel(13, 9, 80));
	snprintf(path, sizeof(path), "%s/loadme.cel", undo_fixture_dir());
	mu_check(save_the_cel(path) >= 0);
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);

	mu_check(load_the_cel(path) >= 0);
	after = cel_sig();
	mu_check(after != 1);
	mu_check(undo_perform() >= 0);
	mu_check(thecel == NULL);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == after);
}

MU_TEST(undo_redo_cel_delete)
{
	unsigned long with_cel;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	with_cel = cel_sig();

	noask_delete_the_cel();
	mu_check(thecel == NULL);
	mu_check(undo_stack_count() == 1);

	/* undo brings the cel back, redo deletes it again, undo returns again */
	mu_check(undo_perform() >= 0);
	mu_check(thecel != NULL);
	mu_check(cel_sig() == with_cel);
	mu_check(redo_perform() >= 0);
	mu_check(thecel == NULL);
	mu_check(!pj_exists(cel_name));
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == with_cel);
}

MU_TEST(undo_cel_is_not_recorded_while_cel_menu_is_open)
{
	Celmu_cb dummy;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	memset(&dummy, 0, sizeof(dummy));
	cmcb = &dummy;
	mu_check(undo_push(UNDO_CEL) >= 0);
	cmcb = NULL;
	mu_check(undo_stack_count() == 0);
}

/* Apply 'change' to the cel position, record 'before', and round-trip. */
typedef void (*PosChange)(Fcelpos* pos);

static void do_position_change(PosChange change)
{
	Fcelpos before, now;
	unsigned long b, a;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	b = cel_sig();
	get_fcelpos(thecel, &before);
	now = before;
	change(&now);
	put_fcelpos(thecel, &now);
	refresh_flicel_pos(thecel);
	a = cel_sig();
	cel_position_done(&before);
	mu_check(undo_stack_count() == 1);
	check_round_trip(b, a);
}

static void change_move(Fcelpos* pos)
{
	pos->cent.x += 17;
	pos->cent.y -= 5;
}

static void change_turn(Fcelpos* pos)
{
	pos->rotang.z += 300;
}

static void change_stretch(Fcelpos* pos)
{
	pos->stretch.x += 11;
	pos->stretch.y += 6;
}

MU_TEST(undo_redo_cel_position_move)
{
	do_position_change(change_move);
}

MU_TEST(undo_redo_cel_position_turn)
{
	do_position_change(change_turn);
}

MU_TEST(undo_redo_cel_position_stretch)
{
	do_position_change(change_stretch);
}

/* ---- animated cels: undo capture leaves the live cel alone ---- */

/* Make the animated cel and record it before anything touches it. */
static void anim_cel_baseline(CelImage* im, unsigned long* sig)
{
	mu_check(make_anim_cel());
	undo_clear_all();
	image_of(cel_fli_name, im);
	mu_assert_int_eq(NFRAMES, im->frames);
	mu_check(im->sum[0] != im->sum[1] && im->sum[1] != im->sum[2]);
	*sig = cel_sig();
}

/* The cel is the recorded animated one: raster, position and every frame. */
static void check_anim_cel(const CelImage* want, unsigned long sig)
{
	CelImage now;

	mu_check(thecel != NULL);
	if (thecel == NULL) {
		return;
	}
	mu_check(cel_sig() == sig);
	image_of(cel_fli_name, &now);
	mu_check(same_frames(&now, want));
	mu_check(cel_frames_match(want, thecel->cd.cur_frame));
}

MU_TEST(undo_cel_capture_keeps_animated_cel_files)
{
	CelImage before, now;
	unsigned long sig, info, after;

	mu_check(begin());
	anim_cel_baseline(&before, &sig);
	info = undo_fixture_flic_sum_untimed(cel_name);
	mu_check(info != 0);

	mu_check(undo_push(UNDO_CEL) >= 0);
	image_of(cel_fli_name, &now);
	mu_assert_int_eq(NFRAMES, now.frames);
	mu_check(now.file == before.file);
	mu_check(undo_fixture_flic_sum_untimed(cel_name) == info);
	mu_assert_int_eq(NFRAMES, thecel->flif.hdr.frame_count);
	mu_check(cel_sig() == sig);

	/* replace it with a one-frame cel, then undo and redo */
	mu_check(make_cel(9, 7, 20));
	after = cel_sig();
	mu_check(undo_perform() >= 0);
	check_anim_cel(&before, sig);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == after);
	mu_check(undo_perform() >= 0);
	check_anim_cel(&before, sig);
}

/* Cel Get over an animated cel (the site pushes UNDO_CEL itself). */
MU_TEST(undo_redo_cel_get_over_animated_cel)
{
	CelImage before;
	unsigned long sig, after;
	Rectangle rect;

	mu_check(begin());
	anim_cel_baseline(&before, &sig);
	rect.x = 5;
	rect.y = 6;
	rect.width = 24;
	rect.height = 18;
	mu_check(cel_get_rect(&rect) >= 0);
	mu_check(undo_stack_count() == 1);
	mu_assert_int_eq(1, thecel->flif.hdr.frame_count);
	after = cel_sig();
	mu_check(undo_perform() >= 0);
	check_anim_cel(&before, sig);
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == after);
	mu_check(undo_perform() >= 0);
	check_anim_cel(&before, sig);
}

MU_TEST(undo_redo_delete_animated_cel)
{
	CelImage before;
	unsigned long sig;

	mu_check(begin());
	anim_cel_baseline(&before, &sig);
	noask_delete_the_cel();
	mu_check(thecel == NULL);
	mu_check(undo_perform() >= 0);
	check_anim_cel(&before, sig);
	mu_check(redo_perform() >= 0);
	mu_check(thecel == NULL);
	mu_check(undo_perform() >= 0);
	check_anim_cel(&before, sig);
}

/* A cel showing a later frame comes back on that frame. */
MU_TEST(undo_redo_animated_cel_on_later_frame)
{
	CelImage before;
	unsigned long sig;

	mu_check(begin());
	anim_cel_baseline(&before, &sig);
	mu_check(seek_fcel_frame(thecel, 2) >= Success);
	mu_check(rast_sum(thecel->rc) == before.sum[2]);
	sig = cel_sig();
	mu_check(undo_push(UNDO_CEL) >= 0);
	mu_check(make_cel(9, 7, 20));
	mu_check(undo_perform() >= 0);
	mu_check(thecel != NULL && thecel->cd.cur_frame == 2);
	check_anim_cel(&before, sig);
}

static bool cel_reads_from(const char* name)
{
	size_t n, k = strlen(name);

	if (thecel == NULL || thecel->cpath == NULL) {
		return false;
	}
	n = strlen(thecel->cpath->path);
	return n >= k && strcmp(thecel->cpath->path + n - k, name) == 0;
}

/* A cel loaded from a file is read in place, but the snapshot copies its
 * image (and never touches the user's file).  While the user's file is
 * unchanged, the restored cel reads it again, so Cel Save still knows it. */
MU_TEST(undo_redo_loaded_animated_cel)
{
	CelImage anim, user, now;
	unsigned long sig, after;
	char path[PATH_MAX];

	mu_check(begin());
	anim_cel_baseline(&anim, &sig);
	snprintf(path, sizeof(path), "%s/anim.cel", undo_fixture_dir());
	mu_check(save_the_cel(path) >= 0);
	mu_check(make_cel(9, 7, 20));
	mu_check(load_the_cel(path) >= 0);
	undo_clear_all();
	mu_check(cel_reads_from("anim.cel"));
	image_of(path, &user);
	mu_assert_int_eq(NFRAMES, user.frames);
	mu_check(memcmp(user.sum, anim.sum, sizeof(user.sum)) == 0);
	sig = cel_sig();

	mu_check(undo_push(UNDO_CEL) >= 0);
	image_of(path, &now);
	mu_check(now.file == user.file);
	mu_check(make_cel(9, 7, 20));
	after = cel_sig();
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == sig);
	mu_check(cel_reads_from("anim.cel")); /* linked to the unchanged user's file again */
	mu_check(!pj_exists(cel_fli_name));
	mu_check(cel_frames_match(&user, thecel->cd.cur_frame));
	mu_check(redo_perform() >= 0);
	mu_check(cel_sig() == after);
	mu_check(undo_perform() >= 0);
	mu_check(cel_sig() == sig);
	image_of(path, &now);
	mu_check(now.file == user.file);
}

/* Overwrite every file in the undo directory whose name ends in 'suffix'. */
static int damage_undo_files(const char* suffix)
{
	char dir[PATH_MAX];
	char path[PATH_MAX * 2];
	char** names;
	int i, entries;
	size_t sl = strlen(suffix);
	int count = 0;

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	if ((entries = undo_fixture_dir_names(dir, &names)) < 0) {
		return 0;
	}
	for (i = 0; i < entries; i++) {
		size_t n = strlen(names[i]);
		FILE* f;

		if (n < sl || strcmp(names[i] + n - sl, suffix) != 0) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		f = fopen(path, "wb");
		if (f != NULL) {
			fputs("not a cel file at all, just some bytes standing in for one", f);
			fclose(f);
			count++;
		}
	}
	undo_fixture_free_names(names, entries);
	return count;
}

/* The entry holds a one-frame cel and the current cel is animated; the
 * entry's 'damaged' file is spoiled, so its restore fails part way.  The
 * current cel and its files all stay; the dead entry is dropped. */
static void failed_restore_keeps_current_cel(const char* damaged)
{
	CelImage before, now;
	unsigned long sig, info;

	mu_check(begin());
	mu_check(make_cel(9, 7, 20));
	mu_check(undo_push(UNDO_CEL) >= 0);
	mu_check(make_anim_cel());
	mu_check(undo_stack_count() == 1);
	image_of(cel_fli_name, &before);
	mu_assert_int_eq(NFRAMES, before.frames);
	sig = cel_sig();
	/* The rollback may rewrite THECEL.TMP from a record written later: its
	 * header times are not the cel's state.  Make them differ every run. */
	mu_check(undo_fixture_age_flic(cel_name, 5));
	info = undo_fixture_flic_sum_untimed(cel_name);
	mu_check(damage_undo_files(damaged) == 1);

	mu_check(undo_perform() < Success);
	mu_check(undo_stack_count() == 0); /* the unrestorable entry is dropped */
	mu_check(redo_stack_count() == 0);
	mu_check(thecel != NULL);
	if (thecel == NULL) {
		return;
	}
	mu_check(cel_sig() == sig);
	image_of(cel_fli_name, &now);
	mu_check(now.file == before.file);
	mu_check(undo_fixture_flic_sum_untimed(cel_name) == info);
	check_anim_cel(&before, sig);
	mu_check(!pj_exists("=:THECEL.UHT") && !pj_exists("=:THECEL.UHF"));
}

MU_TEST(failed_cel_restore_bad_info_keeps_current_cel)
{
	failed_restore_keeps_current_cel(".tmp");
}

MU_TEST(failed_cel_restore_bad_image_keeps_current_cel)
{
	failed_restore_keeps_current_cel(".flc");
}

MU_TEST(failed_cel_restore_bad_raster_keeps_current_cel)
{
	failed_restore_keeps_current_cel(".pic");
}

/* ---- renders that use the cel move it on ---- */

extern Errcode twirl1(void* celcfit, int ix, int frames, int scale, Autoarg* aa);

typedef struct {
	Fcelpos pos;
	SHORT frame;
	unsigned long flic[NFRAMES];
} CelScene;

static void scene_of(CelScene* sc)
{
	int i, cur = undo_fixture_frame();

	memset(sc, 0, sizeof(*sc));
	get_fcelpos(thecel, &sc->pos);
	sc->frame = thecel->cd.cur_frame;
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		sc->flic[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(cur);
}

static bool same_scene(const CelScene* a, const CelScene* b)
{
	return memcmp(&a->pos, &b->pos, sizeof(a->pos)) == 0 && a->frame == b->frame &&
		   memcmp(a->flic, b->flic, sizeof(a->flic)) == 0;
}

/* An animated cel on frame 0 of the flic, its own frame 0, inks attached. */
static int begin_anim_paste(void)
{
	if (!begin()) {
		return 0;
	}
	if (vl.ink == NULL) {
		attatch_inks();
	}
	if (!make_anim_cel()) {
		return 0;
	}
	undo_fixture_seek(0);
	undo_clear_all();
	vs.paste_inc_cel = true;
	vs.multi = 0;
	return seek_fcel_frame(thecel, 0) >= Success;
}

/* Paste after dragging the cel by (12, 7); one step, then Undo/Redo/Undo
 * between the two scenes. */
static void paste_row(int frame_mode, CelScene* before, CelScene* after)
{
	Fcelpos pos0;

	mu_check(begin_anim_paste());
	vs.start_seg = 0;
	vs.stop_seg = 1;
	scene_of(before);
	get_fcelpos(thecel, &pos0);
	translate_flicel(thecel, 12, 7);
	mu_check(cel_paste_commit(&pos0, frame_mode) >= Success);
	mu_check(undo_stack_count() == 1);
	scene_of(after);
	mu_check(after->frame != before->frame); /* the paste moved the cel on */
	mu_check(undo_perform() >= 0);
	{
		CelScene now;

		scene_of(&now);
		mu_check(same_scene(&now, before));
		mu_check(redo_perform() >= 0);
		scene_of(&now);
		mu_check(same_scene(&now, after));
		mu_check(undo_perform() >= 0);
		scene_of(&now);
		mu_check(same_scene(&now, before));
	}
}

MU_TEST(undo_redo_cel_paste_restores_cel_position)
{
	CelScene before, after;
	Fcelpos now;

	paste_row(-1, &before, &after);
	get_fcelpos(thecel, &now);
	mu_check(memcmp(&now, &before.pos, sizeof(now)) == 0);
	mu_check(memcmp(&after.pos, &before.pos, sizeof(now)) != 0);
}

MU_TEST(undo_cel_paste_restores_cel_frame)
{
	CelScene before, after;

	paste_row(-1, &before, &after);
	mu_check(thecel->cd.cur_frame == before.frame);
}

/* Multi Paste, rendered over the segment as the multimenu's Render does. */
MU_TEST(undo_multi_paste_restores_cel_frame)
{
	CelScene before, after;

	paste_row(DOAUTO_FRAME, &before, &after);
	mu_check(thecel->cd.cur_frame == before.frame);
}

MU_TEST(undo_segment_cel_paste_restores_cel_frame)
{
	CelScene before, after;

	paste_row(DOAUTO_SEGMENT, &before, &after);
	mu_check(thecel->cd.cur_frame == before.frame);
}

/* Draw > Apply Ink with the cel (Tile) ink. */
MU_TEST(undo_cel_ink_apply_ink_restores_cel_frame)
{
	CelScene before, after, now;
	int oink = vs.ink_id;

	mu_check(begin_anim_paste());
	mu_check(id_set_curink(celt_INKID) >= Success);
	scene_of(&before);
	auto_set();
	id_set_curink(oink);
	mu_check(undo_stack_count() == 1);
	scene_of(&after);
	mu_check(after.frame != before.frame);
	mu_check(undo_perform() >= 0);
	scene_of(&now);
	mu_check(same_scene(&now, &before));
	mu_check(redo_perform() >= 0);
	scene_of(&now);
	mu_check(same_scene(&now, &after));
}

/* Optics with the cel as source, rendered over a segment from the editor. */
MU_TEST(undo_optics_render_with_cel_source_restores_cel_frame)
{
	CelScene before, after, now;
	Autoarg aa;
	Celcfit cfit;
	int osrc;

	mu_check(begin_anim_paste());
	vs.start_seg = 0;
	vs.stop_seg = 1;
	scene_of(&before);
	undo_modal_enter();
	get_a3d_state();
	osrc = vs.ado_source;
	vs.ado_source = OPS_THECEL;
	vs.move3.move.x = 9;
	init_celcfit(&cfit);
	memset(&aa, 0, sizeof(aa));
	aa.avec = twirl1;
	aa.avecdat = &cfit;
	aa.flags = a3d_get_auto_flags();
	make_rot_op();
	mu_check(noask_do_auto(&aa, DOAUTO_SEGMENT) >= Success);
	vs.ado_source = osrc;
	set_a3d_state();
	undo_modal_leave();
	mu_check(undo_stack_count() == 1);
	scene_of(&after);
	mu_check(after.frame != before.frame);
	mu_check(undo_perform() >= 0);
	scene_of(&now);
	mu_check(same_scene(&now, &before));
	mu_check(redo_perform() >= 0);
	scene_of(&now);
	mu_check(same_scene(&now, &after));
}

/* ---- sharing of held cel image copies ---- */

/* Set a file's modification time to 'sec' seconds and 0 ns. */
static int set_mtime(const char* path, time_t sec)
{
#ifdef _WIN32
	struct _utimbuf t;

	t.actime = t.modtime = sec;
	return _utime(path, &t);
#else
	struct utimbuf t;

	t.actime = t.modtime = sec;
	return utime(path, &t);
#endif
}

/* Rewrite the file at path in place with the same size; when 'change' is
 * set one byte in the middle differs. */
static int rewrite_file(const char* path, bool change)
{
	FILE* f;
	long size;
	unsigned char* buf;
	int ok;

	f = fopen(path, "rb");
	if (f == NULL) {
		return 0;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(size);
	ok = buf != NULL && fread(buf, 1, size, f) == (size_t)size;
	fclose(f);
	if (ok && change) {
		buf[size / 2] ^= 0x5a;
	}
	if (ok) {
		f = fopen(path, "wb");
		ok = f != NULL && fwrite(buf, 1, size, f) == (size_t)size;
		if (f != NULL) {
			fclose(f);
		}
	}
	free(buf);
	return ok;
}

/* The held image copies (cel_*.flc) in the undo directory, oldest name
 * first; returns how many, up to 2. */
static int held_cel_copies(char paths[2][PATH_MAX * 2])
{
	char dir[PATH_MAX];
	char** names;
	int i, entries;
	int count = 0;

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	if ((entries = undo_fixture_dir_names(dir, &names)) < 0) {
		return 0;
	}
	for (i = 0; i < entries; i++) {
		size_t n = strlen(names[i]);

		if (strncmp(names[i], "cel_", 4) == 0 && n > 4 && strcmp(names[i] + n - 4, ".flc") == 0) {
			if (count < 2) {
				snprintf(paths[count], sizeof(paths[count]), "%s/%s", dir, names[i]);
			}
			count++;
		}
	}
	undo_fixture_free_names(names, entries);
	if (count == 2 && strcmp(paths[0], paths[1]) > 0) {
		char t[PATH_MAX * 2];

		memcpy(t, paths[0], sizeof(t));
		memcpy(paths[0], paths[1], sizeof(t));
		memcpy(paths[1], t, sizeof(t));
	}
	return count;
}

/* A loaded cel's file is snapshotted, rewritten in place (bytes changed or
 * not) with its size, id and modification time kept, and snapshotted again. */
static void snapshot_rewritten_user_cel(bool change, char copies[2][PATH_MAX * 2], unsigned long* first,
										unsigned long* second)
{
	CelImage anim;
	unsigned long sig;
	char path[PATH_MAX];
	struct stat sb;

	mu_check(begin());
	anim_cel_baseline(&anim, &sig);
	snprintf(path, sizeof(path), "%s/anim.cel", undo_fixture_dir());
	mu_check(save_the_cel(path) >= 0);
	mu_check(make_cel(9, 7, 20));
	mu_check(load_the_cel(path) >= 0);
	undo_clear_all();
	mu_check(cel_reads_from("anim.cel"));
	mu_check(stat(path, &sb) == 0);
	mu_check(set_mtime(path, sb.st_mtime) == 0);
	*first = undo_fixture_file_sum(path);

	mu_check(undo_push(UNDO_CEL) >= 0);
	mu_check(rewrite_file(path, change));
	mu_check(set_mtime(path, sb.st_mtime) == 0);
	*second = undo_fixture_file_sum(path);
	mu_check(undo_push(UNDO_CEL) >= 0);
	mu_assert_int_eq(2, held_cel_copies(copies));
}

MU_TEST(cel_copies_with_same_metadata_but_different_bytes_are_not_shared)
{
	char copies[2][PATH_MAX * 2];
	unsigned long first, second;

	snapshot_rewritten_user_cel(true, copies, &first, &second);
	mu_check(first != second);
	mu_check(undo_fixture_file_sum(copies[0]) == first);
	mu_check(undo_fixture_file_sum(copies[1]) == second);
}

MU_TEST(identical_cel_images_still_share_one_copy)
{
	char copies[2][PATH_MAX * 2];
	unsigned long first, second;
	struct stat a, b;

	snapshot_rewritten_user_cel(false, copies, &first, &second);
	mu_check(first == second);
	mu_check(undo_fixture_file_sum(copies[0]) == first);
	mu_check(undo_fixture_file_sum(copies[1]) == first);
	mu_check(stat(copies[0], &a) == 0 && stat(copies[1], &b) == 0);
#ifndef _WIN32
	mu_check(a.st_ino == b.st_ino);
#endif
}

MU_TEST_SUITE(undo_cel_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_redo_cel_clip);
	MU_RUN_TEST(undo_redo_cel_get);
	MU_RUN_TEST(undo_redo_cel_get_from_no_cel);
	MU_RUN_TEST(undo_redo_cel_lasso);
	MU_RUN_TEST(undo_redo_cel_load);
	MU_RUN_TEST(undo_redo_cel_load_from_no_cel);
	MU_RUN_TEST(undo_redo_cel_delete);
	MU_RUN_TEST(undo_cel_is_not_recorded_while_cel_menu_is_open);
	MU_RUN_TEST(undo_redo_cel_position_move);
	MU_RUN_TEST(undo_redo_cel_position_turn);
	MU_RUN_TEST(undo_redo_cel_position_stretch);
	MU_RUN_TEST(undo_cel_capture_keeps_animated_cel_files);
	MU_RUN_TEST(undo_redo_cel_get_over_animated_cel);
	MU_RUN_TEST(undo_redo_delete_animated_cel);
	MU_RUN_TEST(undo_redo_animated_cel_on_later_frame);
	MU_RUN_TEST(undo_redo_loaded_animated_cel);
	MU_RUN_TEST(failed_cel_restore_bad_info_keeps_current_cel);
	MU_RUN_TEST(failed_cel_restore_bad_image_keeps_current_cel);
	MU_RUN_TEST(failed_cel_restore_bad_raster_keeps_current_cel);
	MU_RUN_TEST(undo_redo_cel_paste_restores_cel_position);
	MU_RUN_TEST(undo_cel_paste_restores_cel_frame);
	MU_RUN_TEST(undo_multi_paste_restores_cel_frame);
	MU_RUN_TEST(undo_segment_cel_paste_restores_cel_frame);
	MU_RUN_TEST(undo_cel_ink_apply_ink_restores_cel_frame);
	MU_RUN_TEST(undo_optics_render_with_cel_source_restores_cel_frame);
	MU_RUN_TEST(cel_copies_with_same_metadata_but_different_bytes_are_not_shared);
	MU_RUN_TEST(identical_cel_images_still_share_one_copy);
}

int main(void)
{
	MU_RUN_SUITE(undo_cel_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
