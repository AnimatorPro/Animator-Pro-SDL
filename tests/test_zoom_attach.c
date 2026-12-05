/* test_zoom_attach.c - zoom_attach_view / zoom_detach_view: the zoom mirror
 * pointed at a caller-owned window.
 *
 * The view is a plain UI-class Wndo opened over the 64x48 pencel, as the 2D
 * texture view is.  Attaching it must show the pencel scaled into the box,
 * mirror paint, map the mouse to texels, keep the user's zoom settings for
 * detach, refuse the zoom key and track what changed in the view.
 */
#include "minunit.h"

#include <string.h>

#include "brush.h"
#include "errcodes.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "pentools.h"
#include "rastcall.h"
#include "render.h"
#include "tagrast.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "undo_sites.h"
#include "wndo.h"
#include "zoom.h"

/* The view and the box inside it.  Box sizes are not multiples of 2 or 5,
 * so the right and bottom fat pixels are partial. */
#define VIEW_W 72
#define VIEW_H 52
#define BOX_X 3
#define BOX_Y 2
#define BOX_W 61
#define BOX_H 41

#define SENTINEL 0xFE

static Wndo* view;
static Pixel expect[VIEW_H][VIEW_W];

static void test_setup(void)
{
}

static void test_teardown(void)
{
	zoom_detach_view();
	if (view != NULL) {
		close_wndo(view);
		view = NULL;
	}
	undo_fixture_cleanup();
}

/* Fixture, pattern in the pencel and the view opened over the pencel. */
static int begin(void)
{
	WndoInit wi;

	if (undo_fixture_init(1) < 0) {
		return 0;
	}
	undo_fixture_draw_pattern(5);
	memset(&wi, 0, sizeof(wi));
	wi.width = VIEW_W;
	wi.height = VIEW_H;
	wi.x = vb.pencel->x - (VIEW_W - vb.pencel->width) / 2;
	wi.y = vb.pencel->y - (VIEW_H - vb.pencel->height) / 2;
	wi.screen = vb.screen;
	wi.flags = WNDO_UICLASS; /* the view's chrome is UI */
	if (open_wndo(&view, &wi) < Success) {
		return 0;
	}
	pj_set_rast(view, SENTINEL);
	return 1;
}

static Rectangle the_box(void)
{
	Rectangle b;

	b.x = BOX_X;
	b.y = BOX_Y;
	b.width = BOX_W;
	b.height = BOX_H;
	return b;
}

static Errcode attach_at(int scale, SHORT sx, SHORT sy)
{
	Rectangle b = the_box();

	return zoom_attach_view(view, &b, (SHORT)scale, sx, sy);
}

/* Expected view: the sentinel outside the box, the pencel scaled by
 * vs.zoomscale from vl.zrect inside it. */
static void expect_scaled_pencel(void)
{
	int s = vs.zoomscale;
	int wx, wy;

	for (wy = 0; wy < VIEW_H; wy++) {
		for (wx = 0; wx < VIEW_W; wx++) {
			if (wx >= BOX_X && wx < BOX_X + BOX_W && wy >= BOX_Y && wy < BOX_Y + BOX_H) {
				expect[wy][wx] = (Pixel)pj_get_dot(vb.pencel, vl.zrect.x + (wx - BOX_X) / s,
												   vl.zrect.y + (wy - BOX_Y) / s);
			} else {
				expect[wy][wx] = SENTINEL;
			}
		}
	}
}

static int mismatches(void)
{
	Pixel row[VIEW_W];
	int x, y, bad = 0;

	for (y = 0; y < VIEW_H; y++) {
		pj_get_hseg(view, row, 0, y, VIEW_W);
		for (x = 0; x < VIEW_W; x++) {
			if (row[x] != expect[y][x]) {
				if (bad < 4) {
					fprintf(stderr, "  scale %d: view (%d,%d) is %d, expected %d\n", vs.zoomscale,
							x, y, row[x], expect[y][x]);
				}
				++bad;
			}
		}
	}
	return bad;
}

/* Pixels whose class is wrong: PIC inside the box, UI outside it. */
static int class_mismatches(void)
{
	UBYTE cls[VIEW_W];
	int x, y, bad = 0;

	for (y = 0; y < VIEW_H; y++) {
		wndo_get_class_hseg(view, cls, 0, y, VIEW_W);
		for (x = 0; x < VIEW_W; x++) {
			bool in = x >= BOX_X && x < BOX_X + BOX_W && y >= BOX_Y && y < BOX_Y + BOX_H;
			if (cls[x] != (in ? PJ_CLASS_PIC : PJ_CLASS_UI)) {
				++bad;
			}
		}
	}
	return bad;
}

static bool rect_eq(const Rectangle* r, SHORT x, SHORT y, SHORT w, SHORT h)
{
	if (r->x == x && r->y == y && r->width == w && r->height == h) {
		return true;
	}
	fprintf(stderr, "  rect %d,%d %dx%d, expected %d,%d %dx%d\n", r->x, r->y, r->width, r->height,
			x, y, w, h);
	return false;
}

MU_TEST(attached_view_shows_pencel_scaled_at_1_2_and_5)
{
	static const int scales[] = {1, 2, 5};
	unsigned long pencel_sum;
	size_t k;

	mu_check(begin());
	pencel_sum = undo_fixture_checksum();
	for (k = 0; k < Array_els(scales); k++) {
		pj_set_rast(view, SENTINEL);
		mu_assert_int_eq(Success, attach_at(scales[k], 2, 3));
		mu_check(zoom_view_attached());
		mu_check(vl.zoomwndo == view);
		mu_check(vs.zoom_open);
		mu_assert_int_eq(scales[k], vs.zoomscale);
		mu_check(rect_eq(&vl.zrect, 2, 3, (SHORT)((BOX_W + scales[k] - 1) / scales[k]),
						 (SHORT)((BOX_H + scales[k] - 1) / scales[k])));
		expect_scaled_pencel();
		mu_assert_int_eq(0, mismatches());
		mu_assert_int_eq(0, class_mismatches());
		zoom_detach_view();
		mu_check(!zoom_view_attached());
	}
	mu_check(undo_fixture_checksum() == pencel_sum);
}

MU_TEST(attach_clips_source_rect_to_the_pencel)
{
	Rectangle big;

	mu_check(begin());

	/* past the right and bottom edges: moved back inside */
	mu_assert_int_eq(Success, attach_at(2, 50, 40));
	mu_check(rect_eq(&vl.zrect, 64 - 31, 48 - 21, 31, 21));
	zoom_detach_view();

	/* before the left and top edges */
	mu_assert_int_eq(Success, attach_at(5, -5, -9));
	mu_check(rect_eq(&vl.zrect, 0, 0, 13, 9));
	zoom_detach_view();

	/* a box bigger than the pencel at scale 1: the whole pencel, and the
	 * box shrinks to it so nothing is read past the pencel */
	big.x = 1;
	big.y = 1;
	big.width = VIEW_W - 2;
	big.height = VIEW_H - 2;
	mu_assert_int_eq(Success, zoom_attach_view(view, &big, 1, 4, 4));
	mu_check(rect_eq(&vl.zrect, 0, 0, 64, 48));
	mu_check(rect_eq(zoom_box_rect_for_test(), 1, 1, 64, 48));
	zoom_detach_view();

	/* bad arguments attach nothing */
	mu_assert_int_eq(Err_bad_input, attach_at(0, 0, 0));
	mu_assert_int_eq(Err_bad_input, attach_at(17, 0, 0));
	mu_assert_int_eq(Err_null_ref, zoom_attach_view(NULL, &big, 2, 0, 0));
	mu_check(!zoom_view_attached());
	mu_check(!zoom_disabled());

	/* one view at a time */
	mu_assert_int_eq(Success, attach_at(2, 0, 0));
	mu_assert_int_eq(Err_in_use, attach_at(3, 0, 0));
	mu_assert_int_eq(2, vs.zoomscale);
	zoom_detach_view();
	mu_check(!zoom_disabled());
}

MU_TEST(apply_on_pencel_is_mirrored_into_the_attached_view)
{
	static const int scales[] = {1, 2, 5};
	size_t k;

	mu_check(begin());
	mu_check(undo_init() >= Success);
	for (k = 0; k < Array_els(scales); k++) {
		Short_xy xys[2] = {{1, 2}, {62, 45}};
		unsigned long before;
		Rectangle d;

		undo_fixture_draw_pattern(5 + (int)k);
		pj_set_rast(view, SENTINEL);
		mu_assert_int_eq(Success, attach_at(scales[k], 2, 3));
		zoom_view_take_dirty(&d);

		id_set_curink(opq_INKID);
		vs.ccolor = (Pixel)(0x41 + k);
		vs.cycle_draw = 0;
		vs.use_brush = 1;
		set_brush_size(3);
		set_render_clip(NULL);
		before = undo_fixture_checksum();
		mu_check(line_apply(xys) >= Success);
		mu_check(undo_fixture_checksum() != before); /* the line is in the pencel */

		expect_scaled_pencel();
		mu_assert_int_eq(0, mismatches()); /* and in the view */
		mu_assert_int_eq(0, class_mismatches());
		mu_check(zoom_view_take_dirty(&d));
		zoom_detach_view();
	}
}

MU_TEST(view_procmouse_maps_view_pixels_to_texels_at_1_2_and_5)
{
	static const int scales[] = {1, 2, 5};
	size_t k;
	int bad = 0;

	mu_check(begin());
	vs.use_grid = 0;
	for (k = 0; k < Array_els(scales); k++) {
		int s = scales[k];
		int vx, vy;

		mu_assert_int_eq(Success, attach_at(s, 2, 3));
		for (vy = BOX_Y; vy < BOX_Y + BOX_H; vy += 3) {
			for (vx = BOX_X; vx < BOX_X + BOX_W; vx++) {
				/* view-relative mouse, as c_input hands it to procmouse */
				icb.mx = (SHORT)vx;
				icb.my = (SHORT)vy;
				icb.sx = (SHORT)(view->behind.x + vx);
				icb.sy = (SHORT)(view->behind.y + vy);
				icb.cx = icb.sx;
				icb.cy = icb.sy;
				zoom_view_procmouse();
				if (icb.mx != vl.zrect.x + (vx - BOX_X) / s ||
					icb.my != vl.zrect.y + (vy - BOX_Y) / s) {
					if (bad < 4) {
						fprintf(stderr, "  scale %d: view (%d,%d) -> %d,%d\n", s, vx, vy, icb.mx,
								icb.my);
					}
					++bad;
				}
				/* the cursor snaps to the fat pixel's top left */
				if (icb.cx != BOX_X + ((vx - BOX_X) / s) * s + icb.mset.oset.x) {
					++bad;
				}
			}
		}
		zoom_detach_view();
	}
	mu_assert_int_eq(0, bad);
}

typedef struct {
	BYTE open;
	SHORT scale, zcentx, zcenty;
	Rectangle zrect;
	Rectangle box;
	Wndo* zoomwndo;
} Zoom_state;

static void zoom_state(Zoom_state* z)
{
	memset(z, 0, sizeof(*z));
	z->open = vs.zoom_open;
	z->scale = vs.zoomscale;
	z->zcentx = vs.zcentx;
	z->zcenty = vs.zcenty;
	z->zrect = vl.zrect;
	z->box = *zoom_box_rect_for_test();
	z->zoomwndo = vl.zoomwndo;
}

/* Attach, change what a view session changes (scale, pan centre), detach. */
static void attach_pan_detach(void)
{
	attach_at(1, 5, 6);
	vs.zcentx = vs.zcenty = 0x1234; /* scroll_zoomwndo's save_zrectpos */
	zoom_detach_view();
}

MU_TEST(detach_then_rezoom_restores_user_zoomscale_and_zoom_open)
{
	Zoom_state before;
	Zoom_state after;

	mu_check(begin());

	/* user's zoom closed: stays closed */
	vs.zoom_open = 0;
	vl.zoomwndo = NULL;
	vs.zoomscale = 3;
	zoom_state(&before);
	attach_pan_detach();
	zoom_state(&after);
	mu_check(!after.open);
	mu_check(after.zoomwndo == NULL);
	mu_assert_int_eq(3, after.scale);
	mu_check(after.zcentx == before.zcentx && after.zcenty == before.zcenty);
	mu_check(!zoom_disabled());

	/* user's zoom window open (as startup opens a saved one) */
	vs.zoomscale = 4;
	vs.zcentx = vs.zcenty = 0x4000;
	vl.zwinw = 96;
	vl.zwinh = 64;
	vl.zwincent.x = 80;
	vl.zwincent.y = 60;
	vs.zoom_open = 1;
	init_zoom();
	zoom_state(&before);
	mu_check(before.open);
	mu_check(before.zoomwndo != NULL);

	attach_pan_detach();
	zoom_state(&after);
	mu_check(after.open);
	mu_check(after.zoomwndo != NULL && after.zoomwndo != view);
	mu_assert_int_eq(4, after.scale);
	mu_check(after.zcentx == 0x4000 && after.zcenty == 0x4000);
	mu_check(memcmp(&before.zrect, &after.zrect, sizeof(Rectangle)) == 0);
	mu_check(memcmp(&before.box, &after.box, sizeof(Rectangle)) == 0);
	mu_check(!zoom_disabled());

	/* inside a session's own unzoom/rezoom pair */
	unzoom();
	mu_check(!vs.zoom_open);
	attach_pan_detach();
	mu_check(!vs.zoom_open && vl.zoomwndo == NULL); /* the session's park holds */
	rezoom();
	zoom_state(&after);
	mu_check(after.open);
	mu_assert_int_eq(4, after.scale);
	mu_check(after.zcentx == 0x4000 && after.zcenty == 0x4000);
	mu_check(memcmp(&before.zrect, &after.zrect, sizeof(Rectangle)) == 0);
	mu_check(memcmp(&before.box, &after.box, sizeof(Rectangle)) == 0);

	close_zwinmenu();
}

MU_TEST(zoom_key_does_nothing_while_a_view_is_attached)
{
	Zoom_state before;
	Zoom_state after;

	mu_check(begin());
	mu_assert_int_eq(Success, attach_at(2, 4, 4));
	zoom_state(&before);
	expect_scaled_pencel();

	mu_check(zoom_disabled());
	ktoggle_zoom();
	toggle_zoom(NULL);
	go_zoom_settings();

	zoom_state(&after);
	mu_check(memcmp(&before, &after, sizeof(before)) == 0);
	mu_check(zoom_view_attached());
	mu_assert_int_eq(0, mismatches());
}

/* penwndo.c's pan loop calls zoom_handtool over the view.  With the zoom
 * box's next still the drag bar it would hand the closed zoom menu (NULL mw
 * and group) to button_keyhit; attach unlinks it. */
MU_TEST(pan_tool_over_the_view_does_not_touch_the_closed_zoom_menu)
{
	ULONG ohit = icb.hitstate;

	mu_check(begin());
	mu_assert_int_eq(Success, attach_at(2, 0, 0));
	icb.hitstate = MBRIGHT; /* cancel before the scroll loop */
	mu_assert_int_eq(Err_abort, zoom_handtool());
	icb.hitstate = ohit;
}

MU_TEST(mirror_writes_accumulate_one_dirty_rect_until_taken)
{
	Rectangle d;
	Pixel seg[8];
	SHORT zx, zy;
	int i;

	mu_check(begin());
	for (i = 0; i < 8; i++) {
		seg[i] = (Pixel)(0x50 + i);
	}
	mu_assert_int_eq(Success, attach_at(2, 4, 5));
	zx = vl.zrect.x;
	zy = vl.zrect.y;

	/* attaching drew the whole source rectangle */
	mu_check(zoom_view_take_dirty(&d));
	mu_check(rect_eq(&d, zx, zy, vl.zrect.width, vl.zrect.height));
	mu_check(!zoom_view_take_dirty(&d));
	mu_check(d.width == 0 && d.height == 0);

	/* a dot and an hseg: one bounding rectangle */
	upd_zoom_dot(0x11, zx + 1, zy + 2);
	zoom_put_hseg(NULL, seg, zx + 5, zy + 7, 3);
	mu_check(zoom_view_take_dirty(&d));
	mu_check(rect_eq(&d, zx + 1, zy + 2, 7, 6));
	mu_check(!zoom_view_take_dirty(&d));

	/* texels the view does not show changed all the same: the rectangle is
	 * clipped to the pencel, not to the source rectangle */
	upd_zoom_dot(0x11, vb.pencel->width - 1, vb.pencel->height - 1);
	mu_check(zoom_view_take_dirty(&d));
	mu_check(rect_eq(&d, vb.pencel->width - 1, vb.pencel->height - 1, 1, 1));
	upd_zoom_dot(0x11, vb.pencel->width, 0);
	upd_zoom_dot(0x11, -1, 0);
	mu_check(!zoom_view_take_dirty(&d));

	/* a vseg and a rect reaching off the pencel */
	zoom_put_vseg(NULL, seg, 3, -2, 5);
	rect_zoom_it(vb.pencel->width - 2, 4, 6, 2);
	mu_check(zoom_view_take_dirty(&d));
	mu_check(rect_eq(&d, 3, 0, vb.pencel->width - 3, 6));

	/* zoom_put_dot and zoom_blitrect from another raster */
	zoom_put_dot(NULL, 0x22, zx + 2, zy + 2);
	zoom_blitrect((Raster*)vb.pencel, 0, 0, zx + 4, zy + 4, 2, 2);
	mu_check(zoom_view_take_dirty(&d));
	mu_check(rect_eq(&d, zx + 2, zy + 2, 4, 4));

	/* zoom_it: everything */
	zoom_it();
	mu_check(zoom_view_take_dirty(&d));
	mu_check(rect_eq(&d, zx, zy, vl.zrect.width, vl.zrect.height));

	/* detached: nothing accumulates and nothing is left */
	upd_zoom_dot(0x11, zx + 1, zy + 1);
	zoom_detach_view();
	mu_check(!zoom_view_take_dirty(&d));
}

MU_TEST_SUITE(zoom_attach_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(attached_view_shows_pencel_scaled_at_1_2_and_5);
	MU_RUN_TEST(attach_clips_source_rect_to_the_pencel);
	MU_RUN_TEST(apply_on_pencel_is_mirrored_into_the_attached_view);
	MU_RUN_TEST(view_procmouse_maps_view_pixels_to_texels_at_1_2_and_5);
	MU_RUN_TEST(detach_then_rezoom_restores_user_zoomscale_and_zoom_open);
	MU_RUN_TEST(zoom_key_does_nothing_while_a_view_is_attached);
	MU_RUN_TEST(pan_tool_over_the_view_does_not_touch_the_closed_zoom_menu);
	MU_RUN_TEST(mirror_writes_accumulate_one_dirty_rect_until_taken);
}

int main(void)
{
	MU_RUN_SUITE(zoom_attach_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
