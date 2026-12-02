/* test_smode_direct.c - the true-colour view layer: the presentation loop
 * shows a view's direct picture where its window owns a picture-class pixel
 * whose index still equals ref, the palette colour where paint has changed
 * the index since, the UI colour over UI-class pixels, and leaves alone what
 * a menu covers.  The built-in renderer, the ref refreshes, the row
 * visibility the layer runs on and the screen save's flatten. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <poco/poco.h>

#include "errcodes.h"
#include "input.h"
#include "jimk.h"
#include "present.h"
#include "smode.h"
#include "tagrast.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "wndo.h"
#include "zoom.h"
#include "qpoco.h"
#include "pentools.h"
#include "picfile.h"
#include "timesels.h"

/*----------------------------------------------------------------------------
 * Unit: the composite rule on synthetic buffers
 *--------------------------------------------------------------------------*/

enum { SW = 24, SH = 10 }; /* the synthetic screen */

enum { VX = 4, VY = 2, VW = 12, VH = 6 }; /* the view on it */

static uint8_t s_index[SW * SH];
static uint8_t s_class[SW * SH];
static uint32_t s_out[SW * SH];
static uint32_t v_direct[VW * VH];
static uint8_t v_ref[VW * VH];
static uint8_t v_row[VW];
static uint8_t v_hidden[VH][VW]; /* non-zero: a menu owns the pixel */
static Pj_present_view uview;

#define OPAQUE 0xFF000000u

static void unit_visible_row(void* data, int vy, uint8_t* out)
{
	int x;

	(void)data;
	for (x = 0; x < VW; x++) {
		out[x] = (uint8_t)!v_hidden[vy][x];
	}
}

static void unit_setup(void)
{
	uint8_t pal[256 * 3];
	uint32_t ui[256];
	int i;

	for (i = 0; i < 256; i++) {
		pal[i * 3 + 0] = (uint8_t)i;
		pal[i * 3 + 1] = (uint8_t)(i * 5);
		pal[i * 3 + 2] = (uint8_t)(255 - i);
		ui[i] = 0x00102030u + (uint32_t)i;
	}
	pj_present_set_ui_refresh(NULL);
	pj_present_set_palette(0, 256, pal);
	pj_present_set_ui_table(ui);
	pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
	for (i = 0; i < SW * SH; i++) {
		s_index[i] = (uint8_t)(i * 7);
		s_class[i] = PJ_CLASS_PIC;
	}
	memset(v_hidden, 0, sizeof(v_hidden));
	for (i = 0; i < VW * VH; i++) {
		int x = VX + i % VW, y = VY + i / VW;

		v_ref[i] = s_index[y * SW + x];
		v_direct[i] = 0x00800000u | (uint32_t)i; /* in no palette entry */
	}
	memset(&uview, 0, sizeof(uview));
	uview.x = VX;
	uview.y = VY;
	uview.w = VW;
	uview.h = VH;
	uview.direct = v_direct;
	uview.ref = v_ref;
	uview.visible_row = unit_visible_row;
	uview.row = v_row;
	mu_check(pj_present_add_view(&uview) == 0);
}

static void unit_teardown(void)
{
	pj_present_remove_view(&uview);
	pj_present_set_ui_table(NULL);
}

static void unit_compose(void)
{
	pj_present_compose(s_out, SW, SW, SH, s_index, SW, s_class, SW);
}

static uint32_t table_rgb(int cls, int ix)
{
	return pj_present_table()[(cls << 8) | ix];
}

MU_TEST(view_pixel_equal_to_ref_presents_direct_colour)
{
	static const Pj_present_ring_px ring[2] = {{3, 1, 0x00FFFFFFu}, {VW + 2, 1, 0x00FFFFFFu}};
	long wrong = 0;
	int x, y;

	unit_compose();
	for (y = 0; y < SH; y++) {
		for (x = 0; x < SW; x++) {
			int in = x >= VX && x < VX + VW && y >= VY && y < VY + VH;
			uint32_t want = in ? (OPAQUE | v_direct[(y - VY) * VW + (x - VX)])
							   : table_rgb(PJ_CLASS_PIC, s_index[y * SW + x]);

			wrong += s_out[y * SW + x] != want;
		}
	}
	mu_assert_int_eq(0, wrong);

	/* the ring goes over direct; a ring pixel off the view is ignored */
	uview.ring = ring;
	uview.ring_count = 2;
	unit_compose();
	mu_check(s_out[(VY + 1) * SW + VX + 3] == 0xFFFFFFFFu);
	mu_check(s_out[(VY + 1) * SW + VX + 2] == (OPAQUE | v_direct[VW + 2]));
}

MU_TEST(view_pixel_differing_from_ref_presents_palette_colour)
{
	int at = (VY + 3) * SW + VX + 5;

	s_index[at] = (uint8_t)(s_index[at] + 1); /* painted since */
	unit_compose();
	mu_check(s_out[at] == table_rgb(PJ_CLASS_PIC, s_index[at]));
	/* its neighbours are still the picture */
	mu_check(s_out[at + 1] == (OPAQUE | v_direct[3 * VW + 6]));
	mu_check(s_out[at - 1] == (OPAQUE | v_direct[3 * VW + 4]));
	/* and back to the ref index, the picture again */
	s_index[at] = (uint8_t)(s_index[at] - 1);
	unit_compose();
	mu_check(s_out[at] == (OPAQUE | v_direct[3 * VW + 5]));
}

MU_TEST(ui_class_pixel_over_a_view_presents_ui_colour_whatever_its_index)
{
	int at = (VY + 1) * SW + VX + 2;
	int at2 = (VY + 1) * SW + VX + 3;

	/* index equal to ref, and not */
	s_class[at] = PJ_CLASS_UI;
	s_class[at2] = PJ_CLASS_UI;
	s_index[at2] = (uint8_t)(s_index[at2] + 9);
	unit_compose();
	mu_check(s_out[at] == table_rgb(PJ_CLASS_UI, s_index[at]));
	mu_check(s_out[at2] == table_rgb(PJ_CLASS_UI, s_index[at2]));
	mu_check(s_out[at] != (OPAQUE | v_direct[VW + 2]));
}

MU_TEST(view_layer_leaves_pixels_its_window_does_not_own)
{
	int at = (VY + 2) * SW + VX + 7;

	v_hidden[2][7] = 1;
	unit_compose();
	mu_check(s_out[at] == table_rgb(PJ_CLASS_PIC, s_index[at]));
	mu_check(s_out[at + 1] == (OPAQUE | v_direct[2 * VW + 8]));
}

/* The ring in the contrast colour: white over a dark picture, black over
 * a light one, chosen per pixel at compose time from direct; direct, the
 * index plane and ref are only read. */
MU_TEST(ring_colour_flips_to_black_over_a_light_picture)
{
	static const Pj_present_ring_px ring[3] = {{2, 1, PJ_PRESENT_RING_CONTRAST},
											   {3, 1, PJ_PRESENT_RING_CONTRAST},
											   {4, 1, PJ_PRESENT_RING_CONTRAST}};
	uint8_t index_before[SW * SH], ref_before[VW * VH];
	uint32_t direct_before[VW * VH];

	v_direct[VW + 2] = 0x202020u; /* dark */
	v_direct[VW + 3] = 0xE0E0E0u; /* light */
	v_direct[VW + 4] = 0x00FF00u; /* green is light too (luma 150) */
	memcpy(index_before, s_index, sizeof(s_index));
	memcpy(ref_before, v_ref, sizeof(v_ref));
	memcpy(direct_before, v_direct, sizeof(v_direct));
	uview.ring = ring;
	uview.ring_count = 3;
	unit_compose();
	mu_check(s_out[(VY + 1) * SW + VX + 2] == 0xFFFFFFFFu);
	mu_check(s_out[(VY + 1) * SW + VX + 3] == 0xFF000000u);
	mu_check(s_out[(VY + 1) * SW + VX + 4] == 0xFF000000u);
	/* the picture changes under a ring that stays: so does its colour */
	v_direct[VW + 2] = 0xF0F0F0u;
	v_direct[VW + 3] = 0x000080u;
	unit_compose();
	mu_check(s_out[(VY + 1) * SW + VX + 2] == 0xFF000000u);
	mu_check(s_out[(VY + 1) * SW + VX + 3] == 0xFFFFFFFFu);
	v_direct[VW + 2] = direct_before[VW + 2];
	v_direct[VW + 3] = direct_before[VW + 3];
	mu_check(memcmp(index_before, s_index, sizeof(s_index)) == 0);
	mu_check(memcmp(ref_before, v_ref, sizeof(v_ref)) == 0);
	mu_check(memcmp(direct_before, v_direct, sizeof(v_direct)) == 0);
	/* the threshold: luma 128 is light */
	mu_check(pj_present_ring_contrast(0x808080u) == 0x000000u);
	mu_check(pj_present_ring_contrast(0x7F7F7Fu) == 0xFFFFFFu);
	mu_check(pj_present_ring_contrast(0xFF000000u) == 0xFFFFFFu); /* alpha byte ignored */
	uview.ring = NULL;
	uview.ring_count = 0;
}

/* Move the view to x, y and make its ref the indices under it. */
static void move_view(int x, int y)
{
	int i, j;

	uview.x = x;
	uview.y = y;
	for (j = 0; j < VH; j++) {
		for (i = 0; i < VW; i++) {
			if (x + i >= 0 && x + i < SW && y + j >= 0 && y + j < SH) {
				v_ref[j * VW + i] = s_index[(y + j) * SW + x + i];
			}
		}
	}
}

MU_TEST(view_layer_clips_to_the_frame)
{
	/* a view partly off the frame shows the part on it */
	move_view(SW - 5, SH - 3);
	unit_compose();
	mu_check(s_out[(SH - 1) * SW + SW - 1] == (OPAQUE | v_direct[2 * VW + 4]));
	mu_check(s_out[(SH - 4) * SW + SW - 1] ==
			 table_rgb(PJ_CLASS_PIC, s_index[(SH - 4) * SW + SW - 1]));
	move_view(-3, -2);
	unit_compose();
	mu_check(s_out[0] == (OPAQUE | v_direct[2 * VW + 3]));
}

static void noop_layer(const Pj_present_frame* f, void* data)
{
	(void)f;
	(void)data;
}

/* The loop draws views first in its own pass; a view behind another layer
 * runs as an ordinary layer.  Both give the same picture. */
MU_TEST(view_layer_run_as_a_layer_gives_the_same_picture)
{
	static uint32_t fused[SW * SH];
	static const Pj_present_ring_px ring[1] = {{5, 4, 0x00FFFFFFu}};
	int at = (VY + 3) * SW + VX + 5;

	s_index[at] = (uint8_t)(s_index[at] + 1);
	s_class[(VY + 1) * SW + VX + 2] = PJ_CLASS_UI;
	v_hidden[2][7] = 1;
	uview.ring = ring;
	uview.ring_count = 1;
	unit_compose();
	memcpy(fused, s_out, sizeof(fused));
	pj_present_remove_view(&uview);
	mu_check(pj_present_add_view_layer(noop_layer, NULL) == 0);
	mu_check(pj_present_add_view(&uview) == 0);
	memset(s_out, 0, sizeof(s_out));
	unit_compose();
	pj_present_remove_view_layer(noop_layer, NULL);
	mu_check(memcmp(fused, s_out, sizeof(fused)) == 0);
	mu_check(s_out[(VY + 4) * SW + VX + 5] == 0xFFFFFFFFu);
}

enum { RING_N = 32 * 32 + 1 };
static Pj_present_ring_px cost_ring[RING_N];

static void cost_visible_row(void* data, int vy, uint8_t* out)
{
	(void)data;
	(void)vy;
	memset(out, 1, 1920);
}

/* Not a check: prints the cost of one 1920x1080 present with a view layer
 * covering the screen, without and with a brush ring, for the record. */
MU_TEST(present_cost_with_a_view_layer_at_1920x1080_is_reported)
{
	enum { CW = 1920, CH = 1080, N = 30 };

	uint8_t* ix = (uint8_t*)malloc((size_t)CW * CH);
	uint8_t* cl = (uint8_t*)malloc((size_t)CW * CH);
	uint8_t* ref = (uint8_t*)malloc((size_t)CW * CH);
	uint32_t* direct = (uint32_t*)malloc((size_t)CW * CH * sizeof(uint32_t));
	uint32_t* out = (uint32_t*)malloc((size_t)CW * CH * sizeof(uint32_t));
	static uint8_t row[CW];
	Pj_present_view big;
	clock_t t0, t1;
	size_t i;
	int n, pass;

	pj_present_remove_view(&uview);
	mu_check(ix != NULL && cl != NULL && ref != NULL && direct != NULL && out != NULL);
	if (ix != NULL && cl != NULL && ref != NULL && direct != NULL && out != NULL) {
		for (i = 0; i < (size_t)CW * CH; i++) {
			ix[i] = (uint8_t)(i * 31 >> 3);
			cl[i] = (uint8_t)((i >> 9) & 1);
			ref[i] = (uint8_t)(ix[i] ^ ((i >> 4) & 1)); /* half painted */
			direct[i] = (uint32_t)i;
		}
		memset(&big, 0, sizeof(big));
		big.w = CW;
		big.h = CH;
		big.direct = direct;
		big.ref = ref;
		big.row = row;
		big.visible_row = NULL;
		mu_check(pj_present_add_view(&big) == 0);
		for (pass = 0; pass < 4; pass++) {
			if (pass == 1) {
				/* the picture everywhere: nothing painted, no UI pixels */
				memcpy(ref, ix, (size_t)CW * CH);
				memset(cl, PJ_CLASS_PIC, (size_t)CW * CH);
			}
			if (pass == 2) {
				/* the window's visibility asked per row, as a view has it */
				big.visible_row = cost_visible_row;
			}
			if (pass == 3) {
				/* and a brush ring at its largest: every pixel of a 32 x 32
				 * brush plus the dot, in the contrast colour */
				for (i = 0; i < RING_N - 1; i++) {
					cost_ring[i].x = 900 + (int)(i % 32);
					cost_ring[i].y = 500 + (int)(i / 32);
					cost_ring[i].rgb = PJ_PRESENT_RING_CONTRAST;
				}
				cost_ring[RING_N - 1] = cost_ring[16 * 32 + 16];
				big.ring = cost_ring;
				big.ring_count = RING_N;
			}
			t0 = clock();
			for (n = 0; n < N; n++) {
				pj_present_compose(out, CW, CW, CH, ix, CW, cl, CW);
			}
			t1 = clock();
			printf("present 1920x1080 with class plane and a full-screen view layer, %s: %.2f ms\n",
				   pass == 0   ? "half painted, half UI"
				   : pass == 1 ? "all picture"
				   : pass == 2 ? "all picture, visible_row"
							   : "all picture, visible_row, 1025-pixel brush ring",
				   (double)(t1 - t0) * 1000.0 / CLOCKS_PER_SEC / N);
		}
		mu_check(out[0] == (OPAQUE | direct[0]));
		mu_check(out[516 * CW + 916] == (OPAQUE | pj_present_ring_contrast(direct[516 * CW + 916])));
		pj_present_remove_view(&big);
	}
	free(ix);
	free(cl);
	free(ref);
	free(direct);
	free(out);
}

MU_TEST_SUITE(direct_unit_suite)
{
	MU_SUITE_CONFIGURE(&unit_setup, &unit_teardown);
	MU_RUN_TEST(view_pixel_equal_to_ref_presents_direct_colour);
	MU_RUN_TEST(view_pixel_differing_from_ref_presents_palette_colour);
	MU_RUN_TEST(ui_class_pixel_over_a_view_presents_ui_colour_whatever_its_index);
	MU_RUN_TEST(view_layer_leaves_pixels_its_window_does_not_own);
	MU_RUN_TEST(ring_colour_flips_to_black_over_a_light_picture);
	MU_RUN_TEST(view_layer_clips_to_the_frame);
	MU_RUN_TEST(view_layer_run_as_a_layer_gives_the_same_picture);
	MU_RUN_TEST(present_cost_with_a_view_layer_at_1920x1080_is_reported);
}

/*----------------------------------------------------------------------------
 * Integration: a session with the texture view open
 *--------------------------------------------------------------------------*/

static Errcode body_begin;
static PocoActivation* act;
static void (*session_body)(PocoActivation* activation);

static int begin(void)
{
	if (undo_fixture_init(2) < 0) {
		return 0;
	}
	if (undo_init() < 0) {
		return 0;
	}
	undo_clear_all();
	undo_fixture_draw_pattern(7);
	return 1;
}

static void fixture_teardown(void)
{
	smode_set_runner(NULL, NULL);
	undo_cleanup();
	undo_fixture_cleanup();
}

static int write_file(const char* path, const char* text)
{
	FILE* f = fopen(path, "w");

	if (f == NULL) {
		return -1;
	}
	fputs(text, f);
	fclose(f);
	return 0;
}

#define DIRECT_SCRIPT                                         \
	"int start_layout, start_scale, zs, zx, zy, refreshes;\n" \
	"void mode_enter(void)\n{\n"                              \
	"\tModeSetLayout(start_layout);\n"                        \
	"\tModeSetTextureZoom(start_scale, 0, 0);\n"              \
	"}\n"                                                     \
	"void mode_menu(int id)\n{\n"                             \
	"\tif (id == 2) ModeSetTextureZoom(zs, zx, zy);\n"        \
	"\tif (id == 5) ModeRedraw(0);\n"                         \
	"}\n"                                                     \
	"void mode_refresh(int dirty)\n{\n"                       \
	"\trefreshes = refreshes + 1;\n"                          \
	"}\n"                                                     \
	"void main(void)\n{\n"                                    \
	"\tstart_layout = 1;\n"                                   \
	"\tstart_scale = 2;\n"                                    \
	"\tEnterMode(\"view\", 1);\n"                             \
	"}\n"

#define DIRECT_MU "Pull view\n{\n\"View\",100\n\t{\n\t\"Item\",101\n\t}\n}\n"

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	act = activation;
	session_body(activation);
	act = NULL;
	return Success;
}

static Errcode run_script(void (*body)(PocoActivation* activation))
{
	char path[1024];
	char mu[1024];

	session_body = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	snprintf(path, sizeof(path), "%s/view.poc", undo_fixture_dir());
	snprintf(mu, sizeof(mu), "%s/view.mu", undo_fixture_dir());
	if (write_file(path, DIRECT_SCRIPT) < 0 || write_file(mu, DIRECT_MU) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

static void set_global_int(const char* name, int v)
{
	PocoCallbackValue value = {0};

	value.kind = POCO_CALLBACK_VALUE_INT;
	value.value.int_value = v;
	poco_activation_set_global(act, name, value);
}

static Errcode begin_texture_session(int scale)
{
	set_global_int("start_layout", SMODE_LAYOUT_TEXTURE);
	set_global_int("start_scale", scale);
	body_begin = smode_begin(act);
	return body_begin;
}

static Wndo* texview(void)
{
	return smode_view_wndo(SMODE_VIEW_TEXTURE);
}

static Raster* scr(void)
{
	return (Raster*)vb.screen->viscel;
}

static UBYTE idx_at(int x, int y)
{
	return scr()->hw.bm.bp[0][(size_t)y * scr()->hw.bm.bpr + x];
}

static UBYTE cls_at(int x, int y)
{
	return pj_tagrast_class_plane(scr())[(size_t)y * scr()->hw.bm.bpr + x];
}

static uint32_t* screen_out;

/* Present the screen into screen_out, with no cursor sprite. */
static uint32_t* present_screen(void)
{
	Raster* s = scr();

	if (screen_out == NULL) {
		screen_out = (uint32_t*)malloc((size_t)s->width * s->height * sizeof(uint32_t));
		if (screen_out == NULL) {
			return NULL;
		}
	}
	pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
	pj_present_compose(screen_out, s->width, s->width, s->height, s->hw.bm.bp[0], (int)s->hw.bm.bpr,
					   pj_tagrast_class_plane(s), (int)s->hw.bm.bpr);
	return screen_out;
}

static uint32_t out_at(int x, int y)
{
	return screen_out[(size_t)y * scr()->width + x];
}

/* The texture view's window, ref and direct at view point x, y. */
static UBYTE view_index(int x, int y)
{
	return (UBYTE)pj_get_dot(texview(), x, y);
}

static UBYTE* vref;
static uint32_t* vdirect;

static bool get_buffers(void)
{
	return smode_view_buffers(SMODE_VIEW_TEXTURE, &vdirect, &vref) >= Success && vdirect != NULL &&
		   vref != NULL;
}

/* Pixels of the texture view where ref is not the window's index. */
static long ref_mismatches(void)
{
	Wndo* w = texview();
	long n = 0;
	int x, y;

	for (y = 0; y < w->height; y++) {
		for (x = 0; x < w->width; x++) {
			n += vref[(size_t)y * w->width + x] != view_index(x, y);
		}
	}
	return n;
}

/* View point of the top left of the fat pixel of texel tx, ty. */
static void texel_view_point(int tx, int ty, int* x, int* y)
{
	Rectangle* box = zoom_box_rect_for_test();

	*x = box->x + (tx - vl.zrect.x) * vs.zoomscale;
	*y = box->y + (ty - vl.zrect.y) * vs.zoomscale;
}

static struct {
	long wrong[4];
	bool ok[8];
	uint32_t got[4], want[4];
} seen;

/* A window over the view (as a menu is) is presented by the table even
 * where its index equals the view's ref under it. */
static void body_menu_over(PocoActivation* activation)
{
	WndoInit wi;
	Wndo* menu = NULL;
	Wndo* w;
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || (w = texview()) == NULL || !get_buffers()) {
		return;
	}
	for (x = 0; x < w->width * w->height; x++) {
		vdirect[x] = 0x00ABCDEFu;
	}
	memset(&wi, 0, sizeof(wi));
	wi.x = 20;
	wi.y = 16;
	wi.width = 40;
	wi.height = 24;
	wi.screen = vb.screen;
	if (open_wndo(&menu, &wi) < Success) {
		return;
	}
	pj_class_push(PJ_CLASS_PIC);
	pj_set_rast(menu, 0x33);
	pj_class_pop();
	for (y = wi.y; y < wi.y + wi.height; y++) {
		memset(vref + (size_t)y * w->width + wi.x, 0x33, (size_t)wi.width);
	}
	if (present_screen() == NULL) {
		close_wndo(menu);
		return;
	}
	for (y = 0; y < w->height; y++) {
		for (x = 0; x < w->width; x++) {
			bool under = x >= wi.x && x < wi.x + wi.width && y >= wi.y && y < wi.y + wi.height;
			uint32_t table = pj_present_table()[((cls_at(x, y) & 1) << 8) | idx_at(x, y)];

			if (under) {
				seen.wrong[0] += out_at(x, y) != table;
			} else if (cls_at(x, y) == PJ_CLASS_PIC &&
					   idx_at(x, y) == vref[(size_t)y * w->width + x]) {
				seen.wrong[1] += out_at(x, y) != (OPAQUE | 0x00ABCDEFu);
			}
		}
	}
	seen.ok[0] = idx_at(wi.x, wi.y) == 0x33;
	close_wndo(menu);
}

MU_TEST(pixel_under_a_menu_is_not_touched_by_the_view_layer)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_menu_over);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[0]);
	mu_assert_int_eq(0, seen.wrong[0]);
	mu_assert_int_eq(0, seen.wrong[1]);
}

/* A rubber band is drawn (in a UI scope) into the pencel and mirrored into
 * the view, then erased by writing back the saved pixels. */
static void body_rubber_band(PocoActivation* activation)
{
	Pixel saved[8];
	Wndo* w;
	int i, x, y, vx, vy;

	(void)activation;
	if (begin_texture_session(2) < Success || (w = texview()) == NULL || !get_buffers()) {
		return;
	}
	for (i = 0; i < w->width * w->height; i++) {
		vdirect[i] = 0x00123456u;
	}
	for (i = 0; i < 8; i++) {
		saved[i] = (Pixel)pj_get_dot(vb.pencel, 10 + i, 12);
	}
	pj_class_push(PJ_CLASS_UI);
	for (i = 0; i < 8; i++) {
		both_put_dot((Raster*)vb.pencel, saved[i], 10 + i, 12); /* same index, UI class */
	}
	pj_class_pop();
	present_screen();
	texel_view_point(13, 12, &vx, &vy);
	x = w->behind.x + vx;
	y = w->behind.y + vy;
	seen.ok[0] = cls_at(x, y) == PJ_CLASS_UI;
	seen.ok[1] = out_at(x, y) == pj_present_table()[256 + idx_at(x, y)];
	seen.ok[2] = out_at(x, y) != (OPAQUE | 0x00123456u);
	/* erased */
	for (i = 0; i < 8; i++) {
		both_put_dot((Raster*)vb.pencel, saved[i], 10 + i, 12);
	}
	present_screen();
	seen.ok[3] = cls_at(x, y) == PJ_CLASS_PIC;
	seen.wrong[0] = 0;
	for (y = 0; y < w->height; y++) {
		for (x = 0; x < w->width; x++) {
			if (wndo_dot_visible(w, (Coor)x, (Coor)y)) {
				seen.wrong[0] += out_at(w->behind.x + x, w->behind.y + y) != (OPAQUE | 0x00123456u);
			}
		}
	}
}

MU_TEST(rubber_band_drawn_and_erased_over_a_view_leaves_the_picture)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_rubber_band);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_check(seen.ok[2]);
	mu_check(seen.ok[3]);
	mu_assert_int_eq(0, seen.wrong[0]);
}

/* Paint during a tool (no refresh) shows through the palette; the refresh
 * after the tool returns makes the picture cover it again. */
static void body_paint(PocoActivation* activation)
{
	Wndo* w;
	int i, x, y, vx, vy;
	Pixel old, now;

	(void)activation;
	if (begin_texture_session(2) < Success || (w = texview()) == NULL || !get_buffers()) {
		return;
	}
	for (i = 0; i < w->width * w->height; i++) {
		vdirect[i] = 0x00654321u;
	}
	old = (Pixel)pj_get_dot(vb.pencel, 6, 5);
	now = (Pixel)(old + 17);
	smode_set_in_tool(true);
	both_put_dot((Raster*)vb.pencel, now, 6, 5);
	smode_invalidate(SMODE_DIRTY_PIXELS);
	smode_drain(); /* inside the tool: nothing happens */
	texel_view_point(6, 5, &vx, &vy);
	x = w->behind.x + vx;
	y = w->behind.y + vy;
	present_screen();
	seen.ok[0] = idx_at(x, y) == now && vref[(size_t)vy * w->width + vx] == old;
	seen.ok[1] = out_at(x, y) == pj_present_table()[now];
	seen.ok[2] = out_at(x + vs.zoomscale, y) == (OPAQUE | 0x00654321u); /* the next texel */
	smode_set_in_tool(false);
	smode_drain(); /* the tool returned */
	present_screen();
	seen.ok[3] = vref[(size_t)vy * w->width + vx] == now;
	seen.ok[4] = out_at(x, y) == (OPAQUE | vdirect[(size_t)vy * w->width + vx]);
	seen.ok[5] = out_at(x, y) == pj_present_table()[now]; /* built-in: through the palette */
	seen.wrong[0] = ref_mismatches();
}

MU_TEST(paint_in_progress_shows_through_and_ref_refresh_returns_the_picture)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_paint);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_check(seen.ok[2]);
	mu_check(seen.ok[3]);
	mu_check(seen.ok[4]);
	mu_check(seen.ok[5]);
	mu_assert_int_eq(0, seen.wrong[0]);
}

/* Scale 1: the texture is centred, with a surround. */
static void body_builtin(PocoActivation* activation)
{
	Rectangle* box;
	Wndo* w;
	int x, y;

	(void)activation;
	if (begin_texture_session(1) < Success || (w = texview()) == NULL || !get_buffers()) {
		return;
	}
	box = zoom_box_rect_for_test();
	seen.ok[0] = box->x > 0 && box->y > 0; /* there is a surround */
	for (x = 0; x < w->width * w->height; x++) {
		vdirect[x] = 0;
	}
	set_global_int("refreshes", 0);
	smode_dispatch_menu(5); /* ModeRedraw(0) */
	present_screen();
	for (y = 0; y < w->height; y++) {
		for (x = 0; x < w->width; x++) {
			bool in =
				x >= box->x && x < box->x + box->width && y >= box->y && y < box->y + box->height;
			uint32_t d = vdirect[(size_t)y * w->width + x];
			UBYTE ix = view_index(x, y);

			if (in) {
				seen.wrong[0] += (d & 0xFFFFFFu) != (pj_present_table()[ix] & 0xFFFFFFu);
			} else {
				seen.wrong[1] += (d & 0xFFFFFFu) != SMODE_SURROUND_RGB;
			}
			if (wndo_dot_visible(w, (Coor)x, (Coor)y)) {
				seen.wrong[2] += out_at(w->behind.x + x, w->behind.y + y) != (OPAQUE | d);
			}
		}
	}
	seen.wrong[3] = ref_mismatches();
}

MU_TEST(builtin_renderer_matches_palette_inside_and_surround_outside)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_builtin);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[0]);
	mu_assert_int_eq(0, seen.wrong[0]);
	mu_assert_int_eq(0, seen.wrong[1]);
	mu_assert_int_eq(0, seen.wrong[2]); /* the surround presents (48, 48, 48) */
	mu_assert_int_eq(0, seen.wrong[3]);
}

/* Make ref stale: paint the pencel and its mirror with no drain. */
static void stale_ref(int seed)
{
	smode_set_in_tool(true);
	both_put_dot((Raster*)vb.pencel, (Pixel)(pj_get_dot(vb.pencel, 8, 8) + 1 + seed), 8, 8);
	smode_set_in_tool(false);
}

static bool press_undo(void)
{
	bool used;

	icb.hitstate |= KEYHIT;
	icb.inkey = '\b';
	used = smode_keys();
	icb.hitstate &= ~KEYHIT;
	icb.inkey = 0;
	return used;
}

static void body_refresh(PocoActivation* activation)
{
	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL || !get_buffers()) {
		return;
	}
	seen.wrong[0] = ref_mismatches(); /* as it opens */

	/* pan and zoom */
	stale_ref(0);
	seen.ok[0] = ref_mismatches() > 0;
	set_global_int("zs", 3);
	set_global_int("zx", 5);
	set_global_int("zy", 4);
	smode_dispatch_menu(2);
	seen.ok[1] = vs.zoomscale == 3;
	get_buffers();
	seen.wrong[1] = ref_mismatches();

	/* undo: a stroke, then the stale paint, then the Undo key */
	start_line_undo();
	undo_fixture_draw_pattern(21);
	end_line_undo();
	zoom_it();
	stale_ref(1);
	seen.ok[2] = ref_mismatches() > 0;
	seen.ok[3] = press_undo();
	seen.wrong[2] = ref_mismatches();

	/* a frame change */
	stale_ref(2);
	seen.ok[4] = ref_mismatches() > 0;
	flxtime_data.seek_frame(1, flxtime_data.data);
	seen.ok[5] = undo_fixture_frame() == 1;
	seen.wrong[3] = ref_mismatches();
}

MU_TEST(ref_is_refreshed_after_pan_zoom_undo_and_frame_change)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_refresh);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(0, seen.wrong[0]);
	mu_check(seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_assert_int_eq(0, seen.wrong[1]);
	mu_check(seen.ok[2]);
	mu_check(seen.ok[3]);
	mu_assert_int_eq(0, seen.wrong[2]);
	mu_check(seen.ok[4]);
	mu_check(seen.ok[5]);
	mu_assert_int_eq(0, seen.wrong[3]);
}

/* save_pic() of the screen; its pixels (the last w * h bytes of the file). */
static UBYTE* saved_screen(void)
{
	char path[1024];
	Rcel* r = vb.screen->viscel;
	size_t n = (size_t)r->width * r->height;
	UBYTE* px;
	FILE* f;
	long len;

	snprintf(path, sizeof(path), "%s/direct.pic", undo_fixture_dir());
	if (Bytemap_bpr(r->width) != r->width || save_pic(path, r, 0, false) < Success) {
		return NULL;
	}
	if ((f = fopen(path, "rb")) == NULL) {
		return NULL;
	}
	px = malloc(n);
	if (px == NULL || fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < (long)n ||
		fseek(f, len - (long)n, SEEK_SET) != 0 || fread(px, 1, n, f) != n) {
		free(px);
		px = NULL;
	}
	fclose(f);
	remove(path);
	return px;
}

static int closest_index(uint32_t rgb, UBYTE ix)
{
	const uint32_t* t = pj_present_table();
	long best = -1;
	int i, besti = 0;

	if (((t[ix] ^ rgb) & 0xFFFFFFu) == 0) {
		return ix;
	}
	for (i = 0; i < 256; i++) {
		long dr = (long)((t[i] >> 16) & 0xFF) - (long)((rgb >> 16) & 0xFF);
		long dg = (long)((t[i] >> 8) & 0xFF) - (long)((rgb >> 8) & 0xFF);
		long db = (long)(t[i] & 0xFF) - (long)(rgb & 0xFF);
		long d = dr * dr + dg * dg + db * db;

		if (best < 0 || d < best) {
			best = d;
			besti = i;
		}
	}
	return besti;
}

static void body_flatten(PocoActivation* activation)
{
	Wndo* w;
	UBYTE* px;
	Rectangle* box;
	int x, y;

	(void)activation;
	if (begin_texture_session(1) < Success || (w = texview()) == NULL || !get_buffers()) {
		return;
	}
	box = zoom_box_rect_for_test();
	/* a picture colour inside the texture that is in no palette entry */
	for (y = box->y; y < box->y + 4; y++) {
		for (x = box->x; x < box->x + 4; x++) {
			vdirect[(size_t)y * w->width + x] = 0x00F0E1D2u;
		}
	}
	px = saved_screen();
	if (px == NULL) {
		return;
	}
	seen.ok[0] = true;
	for (y = 0; y < w->height; y++) {
		for (x = 0; x < w->width; x++) {
			int sx = w->behind.x + x, sy = w->behind.y + y;
			UBYTE ix = idx_at(sx, sy);
			UBYTE got = px[(size_t)sy * scr()->width + sx];

			if (!wndo_dot_visible(w, (Coor)x, (Coor)y) || cls_at(sx, sy) != PJ_CLASS_PIC ||
				ix != vref[(size_t)y * w->width + x]) {
				continue;
			}
			seen.wrong[0] += got != closest_index(vdirect[(size_t)y * w->width + x], ix);
			seen.wrong[1] += got != ix; /* how many were changed */
		}
	}
	/* the surround is the colour closest to the surround's */
	seen.got[0] = px[(size_t)(w->behind.y + box->y + 2) * scr()->width + w->behind.x + box->x - 3];
	seen.want[0] = (uint32_t)closest_index(SMODE_SURROUND_RGB, 0);
	seen.got[1] = px[(size_t)(w->behind.y + box->y) * scr()->width + w->behind.x + box->x];
	seen.want[1] =
		(uint32_t)closest_index(0x00F0E1D2u, idx_at(w->behind.x + box->x, w->behind.y + box->y));
	free(px);
}

MU_TEST(screen_save_flattens_view_picture_to_closest_indices)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_flatten);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[0]);
	mu_assert_int_eq(0, seen.wrong[0]);
	mu_check(seen.wrong[1] > 0);
	mu_assert_int_eq((int)seen.want[0], (int)seen.got[0]);
	mu_assert_int_eq((int)seen.want[1], (int)seen.got[1]);
}

/*----------------------------------------------------------------------------
 * wndo_visible_row
 *--------------------------------------------------------------------------*/

MU_TEST(wndo_visible_row_agrees_with_wndo_dot_visible)
{
	WndoInit wi;
	Wndo* under = NULL;
	Wndo* a = NULL;
	Wndo* b = NULL;
	UBYTE* row;
	long wrong = 0, hidden = 0;
	int x, y;

	mu_check(begin());
	memset(&wi, 0, sizeof(wi));
	wi.screen = vb.screen;
	wi.x = 10;
	wi.y = 8;
	wi.width = 120;
	wi.height = 80;
	mu_check(open_wndo(&under, &wi) >= Success);
	wi.x = 30;
	wi.y = 20;
	wi.width = 25;
	wi.height = 30;
	mu_check(open_wndo(&a, &wi) >= Success);
	wi.x = 100;
	wi.y = 60;
	wi.width = 60;
	wi.height = 40; /* partly off under's right and bottom */
	mu_check(open_wndo(&b, &wi) >= Success);
	if (under == NULL || a == NULL || b == NULL) {
		goto done;
	}
	row = malloc((size_t)under->width + 1);
	mu_check(row != NULL);
	if (row == NULL) {
		goto done;
	}
	for (y = -1; y <= under->height; y++) {
		row[under->width] = 0x5A;
		wndo_visible_row(under, (Coor)y, row);
		for (x = 0; x < under->width; x++) {
			bool want = wndo_dot_visible(under, (Coor)x, (Coor)y);

			wrong += (row[x] != 0) != want;
			hidden += !want;
		}
		wrong += row[under->width] != 0x5A; /* nothing past the row */
	}
	free(row);
	mu_assert_int_eq(0, wrong);
	mu_check(hidden > 2 * under->width); /* the two over it, and the rows off it */
done:
	if (b != NULL) {
		close_wndo(b);
	}
	if (a != NULL) {
		close_wndo(a);
	}
	if (under != NULL) {
		close_wndo(under);
	}
}

MU_TEST_SUITE(direct_fixture_suite)
{
	MU_SUITE_CONFIGURE(NULL, &fixture_teardown);
	MU_RUN_TEST(wndo_visible_row_agrees_with_wndo_dot_visible);
	MU_RUN_TEST(pixel_under_a_menu_is_not_touched_by_the_view_layer);
	MU_RUN_TEST(rubber_band_drawn_and_erased_over_a_view_leaves_the_picture);
	MU_RUN_TEST(paint_in_progress_shows_through_and_ref_refresh_returns_the_picture);
	MU_RUN_TEST(builtin_renderer_matches_palette_inside_and_surround_outside);
	MU_RUN_TEST(ref_is_refreshed_after_pan_zoom_undo_and_frame_change);
	MU_RUN_TEST(screen_save_flattens_view_picture_to_closest_indices);
}

int main(void)
{
	MU_RUN_SUITE(direct_unit_suite);
	MU_RUN_SUITE(direct_fixture_suite);
	MU_REPORT();
	free(screen_out);
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
