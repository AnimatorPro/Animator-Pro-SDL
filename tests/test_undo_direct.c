/* test_undo_direct.c - direct mutation sites: tools, Pic menu, cel, palette. */

#include "minunit.h"

#include <string.h>

#include "auto.h"
#include "celmenu.h"
#include "flicel.h"
#include "inks.h"
#include "pentools.h"
#include "poly.h"
#include "redo.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "undo_sites.h"
#include "vpsubs.h"
#include "gfx.h"
#include "rcel.h"
#include "textedit.h"

#define NFRAMES 2

static void test_setup(void)
{
}

static void test_teardown(void)
{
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
	if (vl.ink == NULL) {
		attatch_inks();
	}
	vs.multi = 0;
	vs.ccolor = 250;
	vl.undoit = stack_undo;
	return undo_init() >= 0;
}

enum { CHANGE_PIXELS = 1, CHANGE_CMAP = 2 };

static void change(int flags)
{
	int x, y;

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
}

/* Run op after the site's undo_begin, then undo and redo. */
static void check_row(void (*op)(void), int begin_here)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	if (begin_here) {
		mu_check(undo_begin(UNDO_FRAME) >= 0);
	}
	op();
	after = undo_fixture_checksum();
	mu_check(before != after);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

static void op_box(void)
{
	Rectangle r = {10, 10, 20, 20};

	box_apply(&r);
}

static void op_circle(void)
{
	Circle_p cp;

	cp.center.x = 30;
	cp.center.y = 30;
	cp.diam = 20;
	circle_apply(&cp);
}

static void op_line(void)
{
	Short_xy xys[2] = {{5, 5}, {50, 40}};

	line_apply(xys);
}

static void op_clear(void)
{
	clear_pic();
}

static void op_stroke(void)
{
	mu_check(start_line_undo() >= 0);
	change(CHANGE_PIXELS);
	end_line_undo();
}

/* A closed polygon of the given kind through finish_polyt, the common tail of
 * the polygon, star, petal, oval, spiral, shape and edit-poly tools. */
static void poly_op(int kind, int curve)
{
	free_polypoints(&working_poly);
	mu_check(make_sp_wpoly(&working_poly, 30, 30, 20, 0, 5, kind, 50));
	curveflag = (char)curve;
	finish_polyt(true, true);
	curveflag = 0;
}

#define BOX(name, op, here)           \
	MU_TEST(undo_redo_##name)         \
	{                                 \
		check_row(op, here);          \
	}

BOX(box, op_box, 0)
BOX(circle, op_circle, 0)
BOX(line, op_line, 0)
BOX(draw, op_stroke, 0)
BOX(streak, op_stroke, 0)
BOX(drizzle, op_stroke, 0)
BOX(spray, op_stroke, 0)
BOX(gel, op_stroke, 0)
BOX(clear, op_clear, 0)

static void op_poly(void)
{
	poly_op(WP_RPOLY, 0);
}
BOX(poly, op_poly, 0)

static void op_curve(void)
{
	poly_op(WP_RPOLY, 1);
}
BOX(curve, op_curve, 0)

static void op_shape(void)
{
	poly_op(WP_RPOLY, 0);
}
BOX(shape, op_shape, 0)

static void op_polygon(void)
{
	poly_op(WP_RPOLY, 0);
}
BOX(polygon, op_polygon, 0)

static void op_star(void)
{
	poly_op(WP_STAR, 0);
}
BOX(star, op_star, 0)

static void op_petal(void)
{
	poly_op(WP_PETAL, 0);
}
BOX(petal, op_petal, 0)

static void op_oval(void)
{
	poly_op(WP_ELLIPSE, 0);
}
BOX(oval, op_oval, 0)

static void op_spiral(void)
{
	poly_op(WP_RPOLY, 0);
}
BOX(spiral, op_spiral, 0)

/* ---- sites driven through their real post-input code ---- */

static Errcode mover_ok(Rcel* rc, bool fit_cel, bool one_color)
{
	(void)fit_cel;
	(void)one_color;
	rc->x += 20;
	rc->y += 12;
	return Success;
}

static Errcode mover_abort(Rcel* rc, bool fit_cel, bool one_color)
{
	(void)rc;
	(void)fit_cel;
	(void)one_color;
	return Err_abort;
}

static void move_or_copy_op(bool clear_move_out)
{
	Move_p mop;
	Rcel* clip = NULL;

	mop.orig.x = 2;
	mop.orig.y = 3;
	mop.orig.width = 12;
	mop.orig.height = 9;
	mu_check(clip_celrect(vb.pencel, &mop.orig, &clip) >= Success);
	mu_check(move_or_copy_commit(clip, &mop, clear_move_out, mover_ok) >= Success);
	pj_rcel_free(clip);
}

static void op_move(void)
{
	move_or_copy_op(true);
}
BOX(move, op_move, 0)

static void op_copy(void)
{
	move_or_copy_op(false);
}
BOX(copy, op_copy, 0)

MU_TEST(aborted_move_leaves_no_entry)
{
	Move_p mop;
	Rcel* clip = NULL;
	unsigned long before;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	mop.orig.x = 2;
	mop.orig.y = 3;
	mop.orig.width = 12;
	mop.orig.height = 9;
	mu_check(clip_celrect(vb.pencel, &mop.orig, &clip) >= Success);
	mu_check(move_or_copy_commit(clip, &mop, true, mover_abort) < Success);
	pj_rcel_free(clip);
	mu_check(undo_stack_count() == 0);
	mu_check(undo_fixture_checksum() == before);
}

static void op_separate(void)
{
	Rectangle r;
	UBYTE table[256];
	int i;

	r.x = 0;
	r.y = 0;
	r.width = UNDO_FIXTURE_WIDTH;
	r.height = UNDO_FIXTURE_HEIGHT;
	vs.sep_rgb = 0;
	for (i = 0; i < 256; i++) {
		table[i] = (UBYTE)i;
	}
	mu_check(sep_tool_commit(&r, table, 256) >= Success);
}
BOX(separate_tool, op_separate, 0)

static char title_text[] = "Undo\nredo";

static void op_titles(void)
{
	Text_file gf;

	clear_struct(&gf);
	gf.text_buf = title_text;
	gf.text_size = sizeof(title_text) - 1;
	gf.font = vb.screen->mufont;
	gf.twin.x = 4;
	gf.twin.y = 4;
	gf.twin.width = 50;
	gf.twin.height = 30;
	gf.ccolor = 250;
	gf.raster = (Raster*)vb.pencel;
	titles_paste(&gf);
}
BOX(text, op_titles, 0)
BOX(place_titles, op_titles, 0)

static void op_restore(void)
{
	restore_undoable();
}
BOX(restore, op_restore, 0)

static Errcode loader_ok(char* path)
{
	(void)path;
	undo_fixture_draw_pattern(4);
	return Success;
}

static Errcode loader_fail(char* path)
{
	(void)path;
	return Err_abort;
}

static void op_load_picture(void)
{
	mu_check(load_pic_undoable("pic", loader_ok) >= Success);
}
BOX(load_picture, op_load_picture, 0)

MU_TEST(failed_load_picture_leaves_no_entry)
{
	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(load_pic_undoable("pic", loader_fail) < Success);
	mu_check(undo_stack_count() == 0);
}

static void feel_stub(Button* m)
{
	(void)m;
	change(CHANGE_CMAP);
}

static void op_slider(void)
{
	pal_slider_run(NULL, feel_stub);
}
BOX(palette_slider, op_slider, 0)

static void op_right_click_copy(void)
{
	Rgb3 rgb = {11, 22, 33};

	palette_copy_color(&rgb, 5);
}
BOX(right_click_copy, op_right_click_copy, 0)

static void op_edit_poly(void)
{
	poly_op(WP_RPOLY, 0);
}
BOX(edit_poly, op_edit_poly, 0)

/* ---- the cel rows: frame pixels and cel position together ---- */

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

/* Frame pixels plus the cel position. */
static unsigned long state_sig(void)
{
	Fcelpos pos;
	const unsigned char* p = (const unsigned char*)&pos;
	unsigned long sum = undo_fixture_checksum();
	size_t i;

	memset(&pos, 0, sizeof(pos));
	get_fcelpos(thecel, &pos);
	for (i = 0; i < sizeof(pos); i++) {
		sum = sum * 33 + p[i];
	}
	return sum;
}

typedef void (*CelOp)(const Fcelpos* pos0);

static void cel_row(CelOp op, int frame_changes)
{
	Fcelpos pos0;
	unsigned long before, after, frame_before, frame_after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(make_cel(9, 7, 20));
	get_fcelpos(thecel, &pos0);
	before = state_sig();
	frame_before = undo_fixture_checksum();
	save_undo(); /* the interactive code does this when it starts */
	op(&pos0);
	after = state_sig();
	frame_after = undo_fixture_checksum();
	mu_check(before != after);
	mu_check((frame_before != frame_after) == (frame_changes != 0));
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(state_sig() == before);
	mu_check(undo_fixture_checksum() == frame_before);
	mu_check(redo_perform() >= 0);
	mu_check(state_sig() == after);
	mu_check(undo_fixture_checksum() == frame_after);
	mu_check(undo_perform() >= 0);
	mu_check(state_sig() == before);
}

static void shift_cel(const Fcelpos* pos0, int stretch, int turn)
{
	Fcelpos now = *pos0;

	if (stretch) {
		now.stretch.x += 11;
		now.stretch.y += 6;
	} else if (turn) {
		now.rotang.z += 300;
	} else {
		now.cent.x += 17;
		now.cent.y -= 5;
	}
	put_fcelpos(thecel, &now);
	refresh_flicel_pos(thecel);
}

static void op_cel_move(const Fcelpos* pos0)
{
	shift_cel(pos0, 0, 0);
	cel_move_done(pos0);
}

static void op_cel_stretch(const Fcelpos* pos0)
{
	shift_cel(pos0, 1, 0);
	cel_render_done(pos0);
}

static void op_cel_turn(const Fcelpos* pos0)
{
	shift_cel(pos0, 0, 1);
	cel_render_done(pos0);
}

static void op_cel_paste(const Fcelpos* pos0)
{
	(void)pos0;
	mu_check(cel_paste_render() >= Success);
}

MU_TEST(undo_redo_cel_move)
{
	cel_row(op_cel_move, 0);
}

MU_TEST(undo_redo_cel_stretch)
{
	cel_row(op_cel_stretch, 1);
}

MU_TEST(undo_redo_cel_turn)
{
	cel_row(op_cel_turn, 1);
}

MU_TEST(undo_redo_cel_paste)
{
	cel_row(op_cel_paste, 1);
}

MU_TEST(aborted_cel_move_leaves_no_entry)
{
	Fcelpos pos0;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(make_cel(9, 7, 20));
	get_fcelpos(thecel, &pos0);
	/* the cel did not move: nothing to undo */
	cel_move_done(&pos0);
	mu_check(undo_stack_count() == 0);
}

/* Stretch or Turn that ends with the cel where it started still renders the
 * cel into the frame, so it is still one undo step. */
static void unchanged_render_row(void)
{
	Fcelpos pos0;
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(make_cel(9, 7, 20));
	get_fcelpos(thecel, &pos0);
	before = state_sig();
	save_undo();
	cel_render_done(&pos0);
	after = state_sig();
	mu_check(before != after);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(state_sig() == before);
	mu_check(redo_perform() >= 0);
	mu_check(state_sig() == after);
}

MU_TEST(undo_redo_cel_stretch_unchanged_position)
{
	unchanged_render_row();
}

MU_TEST(undo_redo_cel_turn_unchanged_position)
{
	unchanged_render_row();
}

/* A palette op pushes onto the global stack, unless a modal editor with its
 * own undo is open. */
static void palette_op_pushes(unsigned expected)
{
	unsigned long before;

	undo_fixture_draw_pattern(2);
	before = undo_fixture_checksum();
	pal_slider_run(NULL, feel_stub);
	mu_check(undo_fixture_checksum() != before);
	mu_check(undo_stack_count() == expected);
	save_undo();
}

MU_TEST(palette_op_in_cel_menu_pushes_nothing)
{
	Celmu_cb dummy;

	mu_check(begin());
	memset(&dummy, 0, sizeof(dummy));
	cmcb = &dummy;
	mu_check(undo_global_suspended());
	palette_op_pushes(0);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	mu_check(undo_stack_count() == 0);
	cmcb = NULL;
	mu_check(!undo_global_suspended());
	palette_op_pushes(1);
}

MU_TEST(palette_op_in_tween_pushes_nothing)
{
	mu_check(begin());
	undo_modal_enter(); /* what tween_menu does */
	mu_check(undo_global_suspended());
	palette_op_pushes(0);
	undo_modal_leave();
	mu_check(!undo_global_suspended());
	palette_op_pushes(1);
}

MU_TEST(palette_op_in_optics_and_text_editor_pushes_nothing)
{
	mu_check(begin());
	undo_modal_enter(); /* optics */
	undo_modal_enter(); /* text editor, nested */
	palette_op_pushes(0);
	undo_modal_leave();
	palette_op_pushes(0);
	undo_modal_leave();
	palette_op_pushes(1);
}

MU_TEST(palette_menu_undo_uses_stack)
{
	unsigned long before;

	mu_check(begin());
	undo_fixture_draw_pattern(2);
	before = undo_fixture_checksum();
	mu_check(vl.undoit == stack_undo);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	change(CHANGE_CMAP);
	mu_check(undo_fixture_checksum() != before);
	/* the palette menu's Undo button dispatches through vl.undoit */
	menu_doundo();
	mu_check(undo_fixture_checksum() == before);
	mu_check(undo_stack_count() == 0);
	/* the exit re-sync is a plain save_undo and pushes nothing */
	save_undo();
	mu_check(undo_stack_count() == 0);
}

/* A failed operation inside a modal editor (nothing was pushed) must not pop
 * the older entry that is on the stack. */
MU_TEST(failed_op_while_suspended_keeps_older_entry)
{
	Celmu_cb dummy;
	Move_p mop;
	Rcel* clip = NULL;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	mu_check(undo_begin(UNDO_FRAME) >= Success);
	mu_check(undo_stack_count() == 1);
	memset(&dummy, 0, sizeof(dummy));
	cmcb = &dummy;
	mu_check(load_pic_undoable("pic", loader_fail) < Success);
	mu_check(undo_stack_count() == 1);
	mop.orig.x = 2;
	mop.orig.y = 3;
	mop.orig.width = 12;
	mop.orig.height = 9;
	mu_check(clip_celrect(vb.pencel, &mop.orig, &clip) >= Success);
	mu_check(move_or_copy_commit(clip, &mop, true, mover_abort) < Success);
	pj_rcel_free(clip);
	mu_check(undo_stack_count() == 1);
	cmcb = NULL;
}

static Errcode plain_effect(void* data, int ix, int intween, int scale, Autoarg* aa)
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

/* A plain single-frame effect (no AUTO_EDITOR_RENDER), like a palette
 * operation, stays out of the global stack inside a modal editor. */
MU_TEST(single_frame_effect_in_modal_editor_pushes_nothing)
{
	Autoarg aa;
	unsigned long before;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	memset(&aa, 0, sizeof(aa));
	aa.avec = plain_effect;
	undo_modal_enter();
	mu_check(noask_do_auto(&aa, DOAUTO_FRAME) >= Success);
	undo_modal_leave();
	mu_check(undo_fixture_checksum() != before);
	mu_check(undo_stack_count() == 0);
}

MU_TEST_SUITE(undo_direct_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_redo_box);
	MU_RUN_TEST(undo_redo_circle);
	MU_RUN_TEST(undo_redo_line);
	MU_RUN_TEST(undo_redo_draw);
	MU_RUN_TEST(undo_redo_streak);
	MU_RUN_TEST(undo_redo_drizzle);
	MU_RUN_TEST(undo_redo_spray);
	MU_RUN_TEST(undo_redo_gel);
	MU_RUN_TEST(undo_redo_clear);
	MU_RUN_TEST(undo_redo_poly);
	MU_RUN_TEST(undo_redo_curve);
	MU_RUN_TEST(undo_redo_shape);
	MU_RUN_TEST(undo_redo_polygon);
	MU_RUN_TEST(undo_redo_star);
	MU_RUN_TEST(undo_redo_petal);
	MU_RUN_TEST(undo_redo_oval);
	MU_RUN_TEST(undo_redo_spiral);
	MU_RUN_TEST(undo_redo_move);
	MU_RUN_TEST(undo_redo_copy);
	MU_RUN_TEST(undo_redo_separate_tool);
	MU_RUN_TEST(undo_redo_text);
	MU_RUN_TEST(undo_redo_place_titles);
	MU_RUN_TEST(undo_redo_restore);
	MU_RUN_TEST(undo_redo_load_picture);
	MU_RUN_TEST(undo_redo_cel_paste);
	MU_RUN_TEST(aborted_move_leaves_no_entry);
	MU_RUN_TEST(failed_load_picture_leaves_no_entry);
	MU_RUN_TEST(undo_redo_palette_slider);
	MU_RUN_TEST(undo_redo_right_click_copy);
	MU_RUN_TEST(undo_redo_edit_poly);
	MU_RUN_TEST(undo_redo_cel_move);
	MU_RUN_TEST(undo_redo_cel_stretch);
	MU_RUN_TEST(undo_redo_cel_turn);
	MU_RUN_TEST(aborted_cel_move_leaves_no_entry);
	MU_RUN_TEST(palette_menu_undo_uses_stack);
	MU_RUN_TEST(undo_redo_cel_stretch_unchanged_position);
	MU_RUN_TEST(undo_redo_cel_turn_unchanged_position);
	MU_RUN_TEST(palette_op_in_cel_menu_pushes_nothing);
	MU_RUN_TEST(palette_op_in_tween_pushes_nothing);
	MU_RUN_TEST(palette_op_in_optics_and_text_editor_pushes_nothing);
	MU_RUN_TEST(failed_op_while_suspended_keeps_older_entry);
	MU_RUN_TEST(single_frame_effect_in_modal_editor_pushes_nothing);
}

int main(void)
{
	MU_RUN_SUITE(undo_direct_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
