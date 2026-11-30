/* test_undo_range.c - Segment and All range operations are undoable. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "a3d.h"
#include "aaconfig.h"
#include "celmenu.h"
#include "tween.h"
#include "timemenu.h"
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

#define NFRAMES 5

static void test_setup(void)
{
}

/* Which suspension check_range_row runs under. */
enum { HOLD_NONE, HOLD_MODAL, HOLD_CELMENU };
static int g_hold = HOLD_NONE;
static Celmu_cb g_cmdummy;

static void apply_hold(void)
{
	if (g_hold == HOLD_MODAL) {
		undo_modal_enter();
	} else if (g_hold == HOLD_CELMENU) {
		cmcb = &g_cmdummy;
	}
}

/* Leave the editor again: Undo and Redo do nothing while it is open. */
static void release_hold(void)
{
	if (g_hold == HOLD_MODAL) {
		undo_modal_leave();
	} else if (g_hold == HOLD_CELMENU) {
		cmcb = NULL;
	}
}

static void test_teardown(void)
{
	int i;

	for (i = 0; i < 4; i++) {
		undo_modal_leave();
	}
	cmcb = NULL;
	g_hold = HOLD_NONE;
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
	return undo_init() >= 0;
}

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

static void read_sums(unsigned long* sums, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		undo_fixture_seek(i);
		sums[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(0);
}

static int same(const unsigned long* a, const unsigned long* b, int n)
{
	return memcmp(a, b, n * sizeof(*a)) == 0;
}

/* What the effect does to each frame it visits. */
enum { CHANGE_PIXELS = 1, CHANGE_CMAP = 2, ABORT_AT_2 = 4 };

static Errcode mutate(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	int flags = *(int*)data;
	int x, y;
	(void)ix;
	(void)intween;
	(void)scale;

	if ((flags & ABORT_AT_2) && aa->cur_frame == 2) {
		return Err_abort;
	}
	if (flags & CHANGE_PIXELS) {
		for (y = 0; y < 10; y++) {
			for (x = 0; x < 10; x++) {
				pj_put_dot(vb.pencel, (Pixel)(200 + x), x, y);
			}
		}
	}
	if (flags & CHANGE_CMAP) {
		for (x = 1; x < 40; x++) {
			vb.pencel->cmap->ctab[x].r ^= 0x55;
			vb.pencel->cmap->ctab[x].g += 9;
		}
	}
	return Success;
}

static Errcode run_range(int flags, int mode)
{
	Autoarg aa;

	memset(&aa, 0, sizeof(aa));
	aa.avec = mutate;
	aa.avecdat = &flags;
	return noask_do_auto(&aa, mode);
}

/* Run an effect over a range, undo it, redo it: every frame must match. */
static void check_range_row(int flags, int mode, int seg_start, int seg_stop)
{
	unsigned long before[NFRAMES], after[NFRAMES], now[NFRAMES];
	int i, changed = 0;

	mu_check(begin());
	paint_frames(before);
	apply_hold();
	vs.start_seg = seg_start;
	vs.stop_seg = seg_stop;
	mu_check(run_range(flags, mode) >= 0);
	mu_check(undo_fixture_frame_count() == NFRAMES);
	read_sums(after, NFRAMES);
	for (i = 0; i < NFRAMES; i++) {
		changed += before[i] != after[i];
	}
	mu_check(changed > 0);
	mu_check(undo_stack_count() == 1);
	release_hold();

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame_count() == NFRAMES);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 1);

	mu_check(redo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, after, NFRAMES));
}

#define ALL_ROW(name, flags)                                       \
	MU_TEST(undo_redo_##name)                                      \
	{                                                              \
		check_range_row(flags, DOAUTO_ALL, 0, 0);                  \
	}

/* Each of these ends in noask_do_auto(DOAUTO_ALL) or the time-mode variant;
 * the stand-in effect drives that shared path. */
ALL_ROW(effect_all_frames, CHANGE_PIXELS)
ALL_ROW(one_palette, CHANGE_CMAP)
ALL_ROW(trails, CHANGE_PIXELS)
ALL_ROW(blue_numbers, CHANGE_PIXELS)
ALL_ROW(cel_overlay_render, CHANGE_PIXELS)
ALL_ROW(tween_render_range, CHANGE_PIXELS | CHANGE_CMAP)
ALL_ROW(optics_render_range, CHANGE_PIXELS)
ALL_ROW(titles_render_range, CHANGE_PIXELS)

MU_TEST(undo_redo_effect_segment)
{
	check_range_row(CHANGE_PIXELS, DOAUTO_SEGMENT, 1, 3);
}

MU_TEST(undo_redo_segment_wrapping_frame_zero)
{
	/* a segment that includes frame 0 rewrites the ring frame */
	check_range_row(CHANGE_PIXELS, DOAUTO_SEGMENT, 0, 2);
}

MU_TEST(undo_redo_segment_reversed)
{
	check_range_row(CHANGE_PIXELS, DOAUTO_SEGMENT, 4, 2);
}

MU_TEST(aborted_all_frames_leaves_no_entry)
{
	unsigned long before[NFRAMES], now[NFRAMES];

	mu_check(begin());
	paint_frames(before);
	mu_check(run_range(CHANGE_PIXELS | ABORT_AT_2, DOAUTO_ALL) < 0);
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
}

MU_TEST(aborted_segment_leaves_no_entry)
{
	unsigned long before[NFRAMES], now[NFRAMES];

	mu_check(begin());
	paint_frames(before);
	vs.start_seg = 0;
	vs.stop_seg = 4;
	run_range(CHANGE_PIXELS | ABORT_AT_2, DOAUTO_SEGMENT);
	mu_check(undo_stack_count() == 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
}

/* #144: pj_delete/pj_rename must resolve =: and <: names. */
static int literal_file_exists(const char* name)
{
	struct stat st;

	return stat(name, &st) == 0;
}

MU_TEST(all_frames_leaves_no_literal_temp_drive_file)
{
	unsigned long before[NFRAMES];
	char real[512];
	XFILE* xf = NULL;

	mu_check(begin());
	paint_frames(before);
	mu_check(run_range(CHANGE_PIXELS, DOAUTO_ALL) >= 0);

	mu_check(!literal_file_exists("=:AATEMP.FLX"));
	mu_check(!literal_file_exists("<:AATEMP3.FLX"));
	mu_check(!literal_file_exists("=:AATEMP3.FLX"));
	snprintf(real, sizeof(real), "%s/AATEMP3.FLX", vconfg.temp_path);
	mu_check(!literal_file_exists(real));
	snprintf(real, sizeof(real), "%s/AATEMP.FLX", vconfg.temp_path);
	mu_check(literal_file_exists(real));
	mu_check(xffopen(tflxname, &xf, XREADONLY) >= Success);
	xffclose(&xf);
}

MU_TEST(pj_rename_resolves_temp_drive_names)
{
	XFILE* xf = NULL;
	char real[512];

	mu_check(begin());
	mu_check(xffopen("=:RENSRC.TMP", &xf, XREADWRITE_CLOBBER) >= Success);
	xffclose(&xf);
	mu_check(pj_rename("=:RENSRC.TMP", "<:RENDST.TMP") >= Success);
	mu_check(!literal_file_exists("=:RENSRC.TMP"));
	mu_check(!literal_file_exists("<:RENDST.TMP"));
	snprintf(real, sizeof(real), "%s/RENDST.TMP", vconfg.temp_path);
	mu_check(literal_file_exists(real));
	mu_check(pj_delete("=:RENDST.TMP") >= Success);
	mu_check(!literal_file_exists(real));
}

/* Add one real overlay (a changed rectangle) to frame 'ix'. */
static int add_real_overlay(int ix)
{
	Rectangle r;
	Fli_frame* cbuf = NULL;
	int x, y, ok;
	LONG size;

	undo_fixture_seek(ix);
	r.x = r.y = 0;
	r.width = vb.pencel->width < 16 ? vb.pencel->width : 16;
	r.height = vb.pencel->height < 16 ? vb.pencel->height : 16;
	save_undo(); /* undof = frame as it is */
	for (y = 0; y < r.height; y++) {
		for (x = 0; x < r.width; x++) {
			pj_put_dot(vb.pencel, (Pixel)(250 - x), x, y);
		}
	}
	if (pj_fli_cel_alloc_cbuf(&cbuf, vb.pencel) < Success) {
		return 0;
	}
	size = pj_fli_comp_rect(cbuf, undof, vb.pencel, &r, 0, COMP_DELTA_FRAME, pj_fli_comp_ani);
	ok = size >= 0 && add_flx_olayrec(NULL, 0, &r, cbuf, ix) >= Success;
	pj_free(cbuf);
	pj_rcel_copy(undof, vb.pencel); /* put the frame back as it was */
	dirty_frame = 0;
	undo_fixture_seek(0);
	return ok;
}

static int frame_has_overlay(int ix)
{
	return flix.overlays != NULL && ix < flix.overlays_in_table && flix.overlays[ix] != NULL;
}

/* The merge turns pending sprite stamps into frame data.  Undo returns the
 * flic as it was before the merge with no stamps pending (the Sprite tool is
 * gone by then); Redo bakes them in again. */
static void merge_overlay_row(void)
{
	unsigned long clean[NFRAMES], before[NFRAMES], after[NFRAMES], now[NFRAMES];

	mu_check(begin());
	paint_frames(clean);
	apply_hold();
	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frame_count + 1) >= Success);
	mu_check(add_real_overlay(1));
	mu_check(frame_has_overlay(1));
	read_sums(before, NFRAMES); /* the flic with its overlay showing */
	mu_check(before[1] != clean[1]);
	mu_check(auto_merge_overlays() >= Success);
	mu_check(undo_stack_count() == 1);
	mu_check(!frame_has_overlay(1));
	read_sums(after, NFRAMES);
	mu_check(same(after, before, NFRAMES));
	release_hold();
	mu_check(undo_perform() >= 0);
	mu_check(flix.overlays == NULL);
	read_sums(now, NFRAMES);
	mu_check(same(now, clean, NFRAMES)); /* no stamps left showing */
	mu_check(redo_perform() >= 0);
	mu_check(flix.overlays == NULL);
	read_sums(now, NFRAMES);
	mu_check(same(now, after, NFRAMES));
	mu_check(now[1] != clean[1]); /* the overlay is baked into the frame */
}

MU_TEST(undo_redo_cel_overlay_merge)
{
	merge_overlay_row();
}

MU_TEST(undo_redo_cel_overlay_merge_removes_stamps)
{
	merge_overlay_row();
}

/* The Frames panel disables Insert/Delete/xN/count while flix.overlays is set
 * (tmu_disables).  After the Sprite tool closes, Undo of its merge must not
 * bring the overlay table back. */
MU_TEST(undo_cel_overlay_merge_reenables_frame_buttons)
{
	unsigned long clean[NFRAMES];

	mu_check(begin());
	paint_frames(clean);
	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frame_count + 1) >= Success);
	mu_check(add_real_overlay(2));
	mu_check(auto_merge_overlays() >= Success);
	free_flx_overlays(&flix); /* exit_paint_ctool */
	mu_check(undo_perform() >= 0);
	mu_check(flix.overlays == NULL);
	mu_check(flix.overlays_in_table == 0);
	mu_check(redo_perform() >= 0);
	mu_check(flix.overlays == NULL);
	mu_check(undo_perform() >= 0);
	mu_check(flix.overlays == NULL);
}

/* render_overlay's non-opaque path: overlays set aside, the stamps rendered
 * into every frame by do_auto, then a fresh empty table. */
static Errcode render_saved_olays(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	Flxfile tmp;
	(void)ix;
	(void)intween;
	(void)scale;

	memset(&tmp, 0, sizeof(tmp));
	tmp.overlays = data;
	tmp.overlays_in_table = flix.hdr.frame_count + 1;
	unfli_flx_overlay(&tmp, vb.pencel,
					  aa->cur_frame == 0 ? flix.hdr.frame_count : aa->cur_frame);
	return Success;
}

static void sprite_render_row(bool opaque, unsigned long* clean, unsigned long* after,
							  unsigned long* undone, unsigned long* redone)
{
	mu_check(begin());
	paint_frames(clean);
	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frame_count + 1) >= Success);
	mu_check(add_real_overlay(1));
	mu_check(add_real_overlay(3));
	if (opaque) {
		mu_check(auto_merge_overlays() >= Success);
	} else {
		Autoarg aa;
		Flx_overlay** olays = flix.overlays;
		SHORT count = flix.overlays_in_table;

		memset(&aa, 0, sizeof(aa));
		aa.avec = render_saved_olays;
		aa.avecdat = olays;
		flix.overlays = NULL;
		flix.overlays_in_table = 0;
		mu_check(noask_do_auto(&aa, DOAUTO_ALL) >= Success);
		flix.overlays = olays;
		flix.overlays_in_table = count;
	}
	mu_check(alloc_flx_olaytab(&flix, flix.hdr.frames_in_table) >= Success); /* apa_realloc */
	free_flx_overlays(&flix);                                                  /* exit tool */
	mu_check(undo_stack_count() == 1);
	read_sums(after, NFRAMES);
	mu_check(undo_perform() >= 0);
	mu_check(flix.overlays == NULL);
	read_sums(undone, NFRAMES);
	mu_check(redo_perform() >= 0);
	mu_check(flix.overlays == NULL);
	read_sums(redone, NFRAMES);
	undo_cleanup();
	undo_fixture_cleanup();
}

MU_TEST(opaque_and_non_opaque_sprite_render_undo_alike)
{
	unsigned long c1[NFRAMES], a1[NFRAMES], u1[NFRAMES], r1[NFRAMES];
	unsigned long c2[NFRAMES], a2[NFRAMES], u2[NFRAMES], r2[NFRAMES];

	sprite_render_row(true, c1, a1, u1, r1);
	sprite_render_row(false, c2, a2, u2, r2);
	mu_check(same(c1, c2, NFRAMES));
	mu_check(same(a1, a2, NFRAMES)); /* both renders give the same frames */
	mu_check(a1[1] != c1[1] && a1[3] != c1[3]);
	mu_check(same(u1, c1, NFRAMES));
	mu_check(same(u2, c2, NFRAMES));
	mu_check(same(r1, a1, NFRAMES));
	mu_check(same(r2, a2, NFRAMES));
}

MU_TEST(undo_redo_cel_overlay_merge_in_cel_menu)
{
	g_hold = HOLD_CELMENU;
	merge_overlay_row();
}

MU_TEST(undo_redo_cel_overlay_render_in_cel_menu)
{
	g_hold = HOLD_CELMENU;
	check_range_row(CHANGE_PIXELS, DOAUTO_ALL, 0, 0);
}

/* A range effect that comes with no editor flag (time-mode ops, cel-menu
 * range paste) still pushes its one Flic step inside a modal editor. */
MU_TEST(range_effect_in_modal_editor_pushes_one_flic_step)
{
	g_hold = HOLD_MODAL;
	check_range_row(CHANGE_PIXELS, DOAUTO_ALL, 0, 0);
	undo_cleanup();
	undo_fixture_cleanup();
	check_range_row(CHANGE_PIXELS, DOAUTO_SEGMENT, 1, 3);
	undo_cleanup();
	undo_fixture_cleanup();
	g_hold = HOLD_CELMENU;
	cmcb = NULL;
	check_range_row(CHANGE_PIXELS, DOAUTO_ALL, 0, 0);
	undo_cleanup();
	undo_fixture_cleanup();
	check_range_row(CHANGE_PIXELS, DOAUTO_SEGMENT, 1, 3);
}

MU_TEST(insert_frames_in_modal_editor_is_undoable)
{
	unsigned long before[NFRAMES], now[NFRAMES];

	mu_check(begin());
	paint_frames(before);
	undo_modal_enter();
	mu_check(insert_after_current(2) >= Success);
	mu_check(undo_fixture_frame_count() == NFRAMES + 2);
	mu_check(undo_stack_count() == 1);
	undo_modal_leave();
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame_count() == NFRAMES);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
}

MU_TEST(speed_in_modal_editor_is_undoable)
{
	LONG speed;

	mu_check(begin());
	speed = flix.hdr.speed;
	undo_modal_enter();
	mu_check(undo_push(UNDO_SPEED) >= Success); /* feel_speed_sl's push */
	flix.hdr.speed = speed + 25;
	mu_check(undo_stack_count() == 1);
	undo_modal_leave();
	mu_check(undo_perform() >= 0);
	mu_check(flix.hdr.speed == speed);
}

/* Render what the tween editor's Render does, inside the editor. */
static void tween_render_row(int mode)
{
	unsigned long before[NFRAMES], after[NFRAMES], now[NFRAMES];
	Tween_state ts;
	Tween1_data twda;
	Autoarg aa;
	int i, changed = 0;

	mu_check(begin());
	paint_frames(before);
	vs.start_seg = 1;
	vs.stop_seg = 3;
	vs.fillp = 1;
	vs.ccolor = 250;
	init_tween_state(&ts);
	make_sp_wpoly(&ts.p0, 20, 20, 10, 0, 5, 0, 50);
	make_sp_wpoly(&ts.p1, 60, 40, 15, 0, 5, 0, 50);
	undo_modal_enter();
	tween_render_autoarg(&aa, &twda, &ts);
	mu_check(noask_do_auto(&aa, mode) >= Success);
	undo_modal_leave();
	trash_tween_state(&ts);
	read_sums(after, NFRAMES);
	for (i = 0; i < NFRAMES; i++) {
		changed += before[i] != after[i];
	}
	mu_check(changed > 0);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
	mu_check(redo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, after, NFRAMES));
}

MU_TEST(undo_redo_tween_render_in_tween_editor_frame)
{
	tween_render_row(DOAUTO_FRAME);
}

MU_TEST(undo_redo_tween_render_in_tween_editor_segment)
{
	tween_render_row(DOAUTO_SEGMENT);
}

MU_TEST(undo_redo_tween_render_in_tween_editor_all)
{
	tween_render_row(DOAUTO_ALL);
}

extern Errcode twirl1(void* celcfit, int ix, int frames, int scale, Autoarg* aa);

/* What mauto_ado does: the optics auto path, inside the optics editor. */
static void optics_render_row(int mode)
{
	unsigned long before[NFRAMES], after[NFRAMES], now[NFRAMES];
	Autoarg aa;
	Celcfit cfit;
	int i, changed = 0;

	mu_check(begin());
	paint_frames(before);
	vs.start_seg = 1;
	vs.stop_seg = 3;
	undo_modal_enter();
	get_a3d_state();
	vs.ado_source = OPS_SCREEN;
	vs.move3.move.x = 9;
	init_celcfit(&cfit);
	memset(&aa, 0, sizeof(aa));
	aa.avec = twirl1;
	aa.avecdat = &cfit;
	aa.flags = a3d_get_auto_flags();
	make_rot_op();
	mu_check(noask_do_auto(&aa, mode) >= Success);
	set_a3d_state();
	undo_modal_leave();
	read_sums(after, NFRAMES);
	for (i = 0; i < NFRAMES; i++) {
		changed += before[i] != after[i];
	}
	mu_check(changed > 0);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
	mu_check(redo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, after, NFRAMES));
}

MU_TEST(undo_redo_optics_render_in_optics_editor_frame)
{
	optics_render_row(DOAUTO_FRAME);
}

MU_TEST(undo_redo_optics_render_in_optics_editor_all)
{
	optics_render_row(DOAUTO_ALL);
}

/* Tween Trails, kept: one undo step that takes the trails off again. */
MU_TEST(tween_trails_kept_is_one_step)
{
	unsigned long before, after;
	Tween_state ts;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	vs.ccolor = 250;
	init_tween_state(&ts);
	make_sp_wpoly(&ts.p0, 20, 20, 10, 0, 5, 0, 50);
	make_sp_wpoly(&ts.p1, 60, 40, 15, 0, 5, 0, 50);
	undo_modal_enter();
	mu_check(tween_trails_commit());
	mu_check(tween_trail_frame(&ts, 6) >= Success);
	undo_modal_leave();
	trash_tween_state(&ts);
	after = undo_fixture_checksum();
	mu_check(after != before);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

/* Trails thrown away: the frame is back and nothing is on the stack, and a
 * discard that never pushed does not pop an older entry. */
MU_TEST(tween_trails_discarded_leaves_no_entry)
{
	unsigned long before;
	Tween_state ts;
	bool pushed;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	vs.ccolor = 250;
	init_tween_state(&ts);
	make_sp_wpoly(&ts.p0, 20, 20, 10, 0, 5, 0, 50);
	make_sp_wpoly(&ts.p1, 60, 40, 15, 0, 5, 0, 50);
	undo_modal_enter();
	pushed = tween_trails_commit();
	mu_check(pushed);
	mu_check(tween_trail_frame(&ts, 6) >= Success);
	mu_check(undo_fixture_checksum() != before);
	tween_trails_discard(pushed);
	mu_check(undo_fixture_checksum() == before);
	mu_check(undo_stack_count() == 0);

	/* an older entry survives a discard of a push that did not happen */
	mu_check(undo_begin(UNDO_TIME_SEGMENT) >= Success);
	mu_check(undo_stack_count() == 1);
	undo_run_enter();
	pushed = tween_trails_commit();
	mu_check(!pushed);
	tween_trails_discard(pushed);
	undo_run_leave();
	mu_check(undo_stack_count() == 1);
	undo_modal_leave();
	trash_tween_state(&ts);
}

/* Colour fitting of the first overlay frame happens before the commit; the
 * snapshot must still be the frame as the user left it. */
MU_TEST(undo_redo_overlay_commit_after_cfit_keeps_before)
{
	unsigned long before[NFRAMES], dirty0, now[NFRAMES];
	Cmap* other = NULL;
	Cmap* fit = NULL;
	int i;

	mu_check(begin());
	paint_frames(before);
	undo_fixture_draw_pattern(77); /* dirty, unsaved frame 0 */
	dirty0 = undo_fixture_checksum();
	mu_check(dirty_frame);
	mu_check(pj_cmap_alloc(&other, COLORS) >= Success);
	mu_check(pj_cmap_alloc(&fit, COLORS) >= Success);
	for (i = 0; i < COLORS; i++) {
		other->ctab[i].r = (UBYTE)(255 - i);
		other->ctab[i].g = (UBYTE)(i * 3);
		other->ctab[i].b = (UBYTE)(i * 7);
	}
	overlay_fit_cmap(0, 3, other, fit);
	mu_check(undo_fixture_checksum() != dirty0); /* pencel was refitted */
	overlay_commit_undo();
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	undo_fixture_seek(0);
	now[0] = undo_fixture_checksum();
	mu_check(now[0] == dirty0);
	pj_cmap_free(other);
	pj_cmap_free(fit);
}

MU_TEST(aborted_segment_keeps_redo_history)
{
	unsigned long before[NFRAMES];

	mu_check(begin());
	paint_frames(before);
	mu_check(undo_push(UNDO_TIME_SEGMENT) >= Success);
	mu_check(undo_perform() >= 0);
	mu_check(redo_stack_count() == 1);
	vs.start_seg = 0;
	vs.stop_seg = 4;
	run_range(CHANGE_PIXELS | ABORT_AT_2, DOAUTO_SEGMENT);
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 1);
	/* a completed one still discards it */
	mu_check(run_range(CHANGE_PIXELS, DOAUTO_SEGMENT) >= 0);
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 0);
}

/* The commit point of the composite overlay load: one entry, undoable. */
MU_TEST(undo_redo_composite_overlay_load)
{
	unsigned long before[NFRAMES], after[NFRAMES], now[NFRAMES];

	mu_check(begin());
	paint_frames(before);
	overlay_commit_undo();
	mu_check(undo_stack_count() == 1);
	undo_fixture_seek(1);
	undo_fixture_draw_pattern(99);
	undo_fixture_seek(0);
	read_sums(after, NFRAMES);
	mu_check(undo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
	mu_check(redo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, after, NFRAMES));
}

MU_TEST(undo_redo_join)
{
	unsigned long before[NFRAMES], now[NFRAMES];
	char path[512];
	Errcode err;

	mu_check(begin());
	paint_frames(before);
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

	err = render_composite(false);
	mu_check(err >= Success);
	mu_check(undo_fixture_frame_count() == 2 * NFRAMES);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame_count() == NFRAMES);
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_frame_count() == 2 * NFRAMES);

	free_fcel(&ccb.fcela);
	free_fcel(&ccb.fcelb);
	pj_freez(&ccb.tflxpath);
}

/* ---- Repeat (the Redo-draw of the last freehand stroke) ---- */

/* Record a short freehand stroke as the tool would, 'spray' adding the blob
 * counts a spray stroke saves after each point. */
static int record_stroke(int kind)
{
	Pos_p p;
	Spray_redo sr;
	int i;

	if (start_save_redo_points() < Success) {
		return 0;
	}
	for (i = 0; i < 8; i++) {
		p.x = 5 + i * 3;
		p.y = 5 + i * 2;
		p.pressure = 255;
		save_redo_point(&p);
		if (kind == REDO_SPRAY) {
			sr.count = 4;
			save_spray_redo(&sr);
		}
	}
	end_save_redo_points();
	if (kind == REDO_SPRAY) {
		return save_redo_spray() >= Success;
	}
	if (kind == REDO_GEL) {
		return save_redo_gel() >= Success;
	}
	return save_redo_draw(DT_DRAW) >= Success;
}

static Errcode repeat_avec(void* r, int ix, int intween, int scale, Autoarg* aa)
{
	(void)ix;
	(void)intween;
	(void)scale;
	(void)aa;
	return _redo_draw(r);
}

static int begin_repeat(int kind)
{
	(void)kind;
	if (!begin()) {
		return 0;
	}
	vs.multi = 0;
	vs.ccolor = 250;
	return 1;
}

/* Repeat on one frame (Multi off): one entry; one Undo restores the frame. */
static void repeat_single_row(int kind)
{
	unsigned long before, after;

	mu_check(begin_repeat(kind));
	undo_fixture_draw_pattern(1);
	mu_check(record_stroke(kind));
	before = undo_fixture_checksum();
	do_auto_redo(false);
	after = undo_fixture_checksum();
	mu_check(after != before);
	mu_assert_int_eq(1, (int)undo_stack_count());
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_assert_int_eq(0, (int)undo_stack_count());
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

MU_TEST(repeat_draw_single_frame_is_one_step)
{
	repeat_single_row(REDO_DRAW);
}

/* Repeat over a time range, from frame 1: one entry; one Undo puts every
 * frame back. */
static void repeat_range_row(int kind, int mode)
{
	unsigned long before[NFRAMES], after[NFRAMES], now[NFRAMES];
	Autoarg aa;
	int i, changed = 0;

	mu_check(begin_repeat(kind));
	paint_frames(before);
	undo_fixture_seek(1);
	mu_check(record_stroke(kind));
	vs.start_seg = 0;
	vs.stop_seg = 3;
	memset(&aa, 0, sizeof(aa));
	aa.avec = repeat_avec;
	aa.avecdat = &vs.redo;
	aa.flags = AUTO_PUSHINKS | AUTO_HIDEMP | AUTO_UNZOOM; /* do_auto_redo's */
	mu_check(noask_do_auto(&aa, mode) >= Success);
	mu_assert_int_eq(1, (int)undo_stack_count());
	read_sums(after, NFRAMES);
	for (i = 0; i < NFRAMES; i++) {
		changed += after[i] != before[i];
	}
	mu_check(changed >= 2);
	undo_fixture_seek(1);
	mu_check(undo_perform() >= 0);
	mu_assert_int_eq(0, (int)undo_stack_count());
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
	mu_check(redo_perform() >= 0);
	read_sums(now, NFRAMES);
	mu_check(same(now, after, NFRAMES));
}

MU_TEST(repeat_draw_segment_is_one_step_and_undo_restores_all_frames)
{
	repeat_range_row(REDO_DRAW, DOAUTO_SEGMENT);
}

MU_TEST(repeat_draw_all_is_one_step_and_undo_restores_all_frames)
{
	repeat_range_row(REDO_DRAW, DOAUTO_ALL);
}

MU_TEST(repeat_spray_and_gel_are_one_step)
{
	repeat_single_row(REDO_SPRAY);
	undo_cleanup();
	undo_fixture_cleanup();
	repeat_single_row(REDO_GEL);
	undo_cleanup();
	undo_fixture_cleanup();
	repeat_range_row(REDO_SPRAY, DOAUTO_SEGMENT);
	undo_cleanup();
	undo_fixture_cleanup();
	repeat_range_row(REDO_GEL, DOAUTO_ALL);
}

/* The multimenu's Preview of a Repeat (dopreview; run here read-only, which
 * is the same pass without the wait for a click) changes no history. */
MU_TEST(repeat_draw_preview_pushes_nothing_and_keeps_redo)
{
	unsigned long before[NFRAMES], now[NFRAMES];
	Autoarg aa;

	mu_check(begin_repeat(REDO_DRAW));
	paint_frames(before);
	undo_fixture_seek(1);
	mu_check(undo_begin(UNDO_FRAME) >= Success);
	undo_fixture_draw_pattern(40);
	mu_check(undo_perform() >= 0); /* one entry on the redo stack */
	mu_assert_int_eq(1, (int)redo_stack_count());
	mu_check(record_stroke(REDO_DRAW));
	vs.start_seg = 0;
	vs.stop_seg = 3;
	memset(&aa, 0, sizeof(aa));
	aa.avec = repeat_avec;
	aa.avecdat = &vs.redo;
	aa.flags = AUTO_PUSHINKS | AUTO_HIDEMP | AUTO_UNZOOM | AUTO_READONLY;
	mu_check(noask_do_auto(&aa, DOAUTO_SEGMENT) >= Success);
	mu_assert_int_eq(0, (int)undo_stack_count());
	mu_assert_int_eq(1, (int)redo_stack_count());
	read_sums(now, NFRAMES);
	mu_check(same(now, before, NFRAMES));
}

MU_TEST_SUITE(undo_range_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_redo_effect_all_frames);
	MU_RUN_TEST(repeat_draw_single_frame_is_one_step);
	MU_RUN_TEST(repeat_draw_segment_is_one_step_and_undo_restores_all_frames);
	MU_RUN_TEST(repeat_draw_all_is_one_step_and_undo_restores_all_frames);
	MU_RUN_TEST(repeat_spray_and_gel_are_one_step);
	MU_RUN_TEST(repeat_draw_preview_pushes_nothing_and_keeps_redo);
	MU_RUN_TEST(undo_redo_effect_segment);
	MU_RUN_TEST(undo_redo_segment_wrapping_frame_zero);
	MU_RUN_TEST(undo_redo_segment_reversed);
	MU_RUN_TEST(aborted_all_frames_leaves_no_entry);
	MU_RUN_TEST(aborted_segment_leaves_no_entry);
	MU_RUN_TEST(all_frames_leaves_no_literal_temp_drive_file);
	MU_RUN_TEST(pj_rename_resolves_temp_drive_names);
	MU_RUN_TEST(undo_redo_one_palette);
	MU_RUN_TEST(undo_redo_trails);
	MU_RUN_TEST(undo_redo_blue_numbers);
	MU_RUN_TEST(undo_redo_cel_overlay_render);
	MU_RUN_TEST(undo_redo_cel_overlay_merge);
	MU_RUN_TEST(undo_redo_cel_overlay_merge_removes_stamps);
	MU_RUN_TEST(undo_cel_overlay_merge_reenables_frame_buttons);
	MU_RUN_TEST(opaque_and_non_opaque_sprite_render_undo_alike);
	MU_RUN_TEST(undo_redo_overlay_commit_after_cfit_keeps_before);
	MU_RUN_TEST(aborted_segment_keeps_redo_history);
	MU_RUN_TEST(undo_redo_tween_render_range);
	MU_RUN_TEST(undo_redo_optics_render_range);
	MU_RUN_TEST(undo_redo_titles_render_range);
	MU_RUN_TEST(undo_redo_composite_overlay_load);
	MU_RUN_TEST(undo_redo_join);
	MU_RUN_TEST(undo_redo_cel_overlay_merge_in_cel_menu);
	MU_RUN_TEST(undo_redo_cel_overlay_render_in_cel_menu);
	MU_RUN_TEST(range_effect_in_modal_editor_pushes_one_flic_step);
	MU_RUN_TEST(insert_frames_in_modal_editor_is_undoable);
	MU_RUN_TEST(speed_in_modal_editor_is_undoable);
	MU_RUN_TEST(undo_redo_tween_render_in_tween_editor_frame);
	MU_RUN_TEST(undo_redo_tween_render_in_tween_editor_segment);
	MU_RUN_TEST(undo_redo_tween_render_in_tween_editor_all);
	MU_RUN_TEST(undo_redo_optics_render_in_optics_editor_frame);
	MU_RUN_TEST(undo_redo_optics_render_in_optics_editor_all);
	MU_RUN_TEST(tween_trails_kept_is_one_step);
	MU_RUN_TEST(tween_trails_discarded_leaves_no_entry);
}

int main(void)
{
	MU_RUN_SUITE(undo_range_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
