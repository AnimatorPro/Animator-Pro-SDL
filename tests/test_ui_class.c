/* test_ui_class.c - the tagged screen, window backing store and class
 * scopes of the window library.
 *
 * The application core runs on the SDL dummy driver (undo_fixture).  Its
 * screen raster is tagged, so every write also writes a class: UI in a
 * window opened with WNDO_UICLASS (menus, the wait box), PIC in any other
 * window, unless the caller has a class scope open.  Window backing store is
 * tagged as well, so classes go with the pixels when a window opens, moves,
 * hides and closes.
 *
 * The menu colours are fixed at 251-255 and presented from the UI table:
 * the picture palette with 251-255 replaced by the configured menu colours
 * and 250 following the current colour.  No palette search, no override of
 * the picture's 251-255, no menu redraw on a palette change.
 *
 * Swatches inside menus (mini palette, inkwells, current colour box,
 * cluster bars, palette editor cells, colour grid, browse thumbnails, the
 * zoom window's picture area) are drawn in a PIC scope, so they present
 * the picture's colours, 250-255 included; their frames and marks stay UI.
 *
 * Menu colours drawn over the picture (rubber bands, marquees, the cut
 * cursor, the cel outline, the flic border, the mask display, the image of
 * a cursor that draws itself) are drawn in a UI scope, so they present the
 * configured menu colours whatever the palette; erasing them puts the
 * picture's pixels back in PIC class.
 *
 * The standard cursor is a sprite that the presentation step draws last,
 * through the UI table; it is never in the screen's planes.
 */

#define INPUT_INTERNALS

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "browse.h"
#include "brush.h"
#include "cmap.h"
#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "idriver.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "marqi.h"
#include "mask.h"
#include "menus.h"
#include "palmenu.h"
#include "pentools.h"
#include "picfile.h"
#ifdef WITH_POCO
#include "pocolib.h"
#endif
#include "poly.h"
#include "polyrub.h"
#include "pjbasics.h"
#include "present.h"
#include "rastcall.h"
#include "rastcurs.h"
#include "rastext.h"
#include "rcel.h"
#include "softmenu.h"
#include "tagrast.h"
#include "vpsubs.h"
#include "wndo.h"
#include "zoom.h"

#include "composit.h" /* after jimk.h: it needs its types */

#include "golden_frame.h"
#ifdef WITH_POCO
extern Poco_lib po_smode_lib; /* the Script Mode library (pocosmode.c) */
#endif
#include "undo_fixture.h"

static Raster* scr(void)
{
	return (Raster*)vb.screen->viscel;
}

static const UBYTE* class_plane(void)
{
	return pj_tagrast_class_plane(scr());
}

static UBYTE cls_at(int x, int y)
{
	return class_plane()[(size_t)y * scr()->hw.bm.bpr + x];
}

static UBYTE idx_at(int x, int y)
{
	return scr()->hw.bm.bp[0][(size_t)y * scr()->hw.bm.bpr + x];
}

/* Pixels of the rectangle whose class is not cls. */
static long wrong_class(int x, int y, int w, int h, UBYTE cls)
{
	long n = 0;
	int i, j;

	for (j = y; j < y + h; j++) {
		for (i = x; i < x + w; i++) {
			if (cls_at(i, j) != cls) {
				n++;
			}
		}
	}
	return n;
}

static bool in_rect(int x, int y, const Rectangle* r)
{
	return x >= r->x && x < r->x + r->width && y >= r->y && y < r->y + r->height;
}

/* A copy of both planes of the screen. */
typedef struct {
	UBYTE* idx;
	UBYTE* cls;
} Snap;

static void snap_take(Snap* s)
{
	Raster* r = scr();
	size_t n = (size_t)r->hw.bm.bpr * r->height;

	s->idx = malloc(n);
	s->cls = malloc(n);
	memcpy(s->idx, r->hw.bm.bp[0], n);
	memcpy(s->cls, class_plane(), n);
}

/* Pixels inside only (when not NULL) and outside skip (when not NULL)
 * whose index or class differs from s. */
static long snap_diff_in(const Snap* s, const Rectangle* only, const Rectangle* skip)
{
	Raster* r = scr();
	LONG bpr = r->hw.bm.bpr;
	long n = 0;
	int x, y;

	for (y = 0; y < r->height; y++) {
		for (x = 0; x < r->width; x++) {
			size_t o = (size_t)y * bpr + x;

			if ((only != NULL && !in_rect(x, y, only)) || (skip != NULL && in_rect(x, y, skip))) {
				continue;
			}
			if (s->idx[o] != r->hw.bm.bp[0][o] || s->cls[o] != class_plane()[o]) {
				n++;
			}
		}
	}
	return n;
}

/* Pixels outside skip (when not NULL) whose index or class differs from s. */
static long snap_diff(const Snap* s, const Rectangle* skip)
{
	return snap_diff_in(s, NULL, skip);
}

static void snap_free(Snap* s)
{
	free(s->idx);
	free(s->cls);
	s->idx = s->cls = NULL;
}

/* A striped picture on the root window, with a UI-class band drawn under a
 * caller's scope (as a rubber band would be). */
static void draw_picture(void)
{
	Wndo* root = &vb.screen->wndo;
	int y;

	for (y = 0; y < root->height; y++) {
		pj_set_hline(root, (Pixel)(y & 0x7f), 0, y, root->width);
	}
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(root, 251, 0, 30, root->width, 3);
	pj_class_pop();
}

/* True when the presented picture table holds the picture's palette. */
static bool presented_is_picture_palette(void)
{
	const uint32_t* table = pj_present_table();
	const Rgb3* ctab = vb.pencel->cmap->ctab;
	int i;

	for (i = 0; i < COLORS; i++) {
		if (((table[i] >> 16) & 0xFF) != ctab[i].r || ((table[i] >> 8) & 0xFF) != ctab[i].g ||
			(table[i] & 0xFF) != ctab[i].b) {
			return false;
		}
	}
	return true;
}

static int begin(void)
{
	if (undo_fixture_init(1) < 0) {
		return 0;
	}
	/* The fixture reloads the picture's palette into the cmap without
	 * presenting it, so an earlier test's palette would still be the one
	 * presented. */
	if (vb.screen->wndo.cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, vb.screen->wndo.cmap);
	}
	see_cmap();
	pj_set_rast(&vb.screen->wndo, 0);
	if (PENWNDO != &vb.screen->wndo) {
		pj_set_rast(PENWNDO, 0);
	}
	return pj_class_current() == PJ_CLASS_PIC && class_plane() != NULL &&
		   presented_is_picture_palette();
}

/*--------------------------------------------------------------*/
/* Test menus.                                                  */
/*--------------------------------------------------------------*/

enum { SWATCH = 10 };

static int with_swatch;

/* A frame, the five menu colours, some text, and (with_swatch) a swatch
 * of picture colour 7 at the top right drawn in a PIC scope. */
static void test_seebg(Menuwndo* m)
{
	Raster* r = (Raster*)&m->w;
	Wscreen* ws = vb.screen;
	int w = m->w.width, h = m->w.height;
	int i;

	pj_set_rast(r, ws->SGREY);
	pj_set_rect(r, ws->SWHITE, 0, 0, w, 1);
	pj_set_rect(r, ws->SWHITE, 0, h - 1, w, 1);
	pj_set_rect(r, ws->SWHITE, 0, 0, 1, h);
	pj_set_rect(r, ws->SWHITE, w - 1, 0, 1, h);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		pj_set_rect(r, ws->mc_colors[i], 4 + i * 12, 4, 10, 10);
	}
	gftext(r, ws->mufont, "Menu", 4, 18, ws->SBRIGHT, TM_MASK1, 0);
	if (with_swatch) {
		pj_class_push(PJ_CLASS_PIC);
		pj_set_rect(r, 7, w - SWATCH - 4, 4, SWATCH, SWATCH);
		pj_class_pop();
	}
}

static Menuhdr menu_a = MENU_INIT0(100, 40, 20, 20, 0, PANELMENU, NULL, NULL, NULL, test_seebg,
								   NULL, NULL, 0, 0, NULL, NULL, NULL);
static Menuhdr menu_b = MENU_INIT0(100, 40, 70, 40, 0, PANELMENU, NULL, NULL, NULL, test_seebg,
								   NULL, NULL, 0, 0, NULL, NULL, NULL);

static Rectangle rect_of(Menuhdr* m)
{
	Rectangle r;

	r.x = m->mw->w.x;
	r.y = m->mw->w.y;
	r.width = m->mw->w.W_xmax - m->mw->w.x;
	r.height = m->mw->w.W_ymax - m->mw->w.y;
	return r;
}

static Rectangle swatch_of(Menuhdr* m)
{
	Rectangle r = rect_of(m);

	r.x += r.width - SWATCH - 4;
	r.y += 4;
	r.width = SWATCH;
	r.height = SWATCH;
	return r;
}

/* Screen pixels of menu m's rectangle that are not UI, outside its swatch
 * (when it has one), or not PIC, inside it. */
static long menu_class_errors(Menuhdr* m)
{
	Rectangle r = rect_of(m), sw = swatch_of(m);
	long n = 0;
	int x, y;

	for (y = r.y; y < r.y + r.height; y++) {
		for (x = r.x; x < r.x + r.width; x++) {
			UBYTE want = with_swatch && in_rect(x, y, &sw) ? PJ_CLASS_PIC : PJ_CLASS_UI;

			if (cls_at(x, y) != want) {
				n++;
			}
		}
	}
	return n;
}

static int redraw_count;

static void count_seebg(Menuwndo* m)
{
	++redraw_count;
	test_seebg(m);
}

static Menuhdr menu_c = MENU_INIT0(100, 40, 30, 30, 0, PANELMENU, NULL, NULL, NULL, count_seebg,
								   NULL, NULL, 0, 0, NULL, NULL, NULL);

static Rgb3 saved_ideals[NUM_MUCOLORS];
static bool ideals_saved;

/*--------------------------------------------------------------*/
/* Tests.                                                       */
/*--------------------------------------------------------------*/

static USHORT pencel_flags;
static bool pencel_flags_saved;

/* A palette-like menu: the mini palette, the current colour box, a cluster
 * bar and the palette editor's colour cells (pal_pal_sel itself, which the
 * cell drawing code draws on whatever button it is given). */
static Button t_mode_sel = MB_INIT1(&pal_pal_sel, NOCHILD, 15, 9, 109, 3, NOTEXT, NOSEE, NOFEEL,
									NOOPT, &vs.use_bun, 1, NOKEY, MB_B_GHILITE);
static Button t_clu_sel = MB_INIT1(&t_mode_sel, NOCHILD, 85, 10, 126, 14, NOTEXT, see_cluster,
								   NOFEEL, NOOPT, NOGROUP, 0, NOKEY, 0);
static Button t_cco_sel = MB_INIT1(&t_clu_sel, NOCHILD, 11, 11, 306, 2, NOTEXT, ccolor_box, NOFEEL,
								   NOOPT, NOGROUP, 0, NOKEY, 0);
static Button t_minipal_sel = MB_INIT1(&t_cco_sel, &minipal_sel, 92, 9, 8, 14, NOTEXT,
									   hang_children, NOFEEL, NOOPT, NOGROUP, 0, NOKEY, 0);
static Menuhdr pal_test_menu = MENU_INIT0(320, 97, 0, 103, 0, PANELMENU, &t_minipal_sel, NULL, NULL,
										  seebg_white, NULL, NULL, 0, 0, NULL, NULL, NULL);

static Button t_grid_sel = MB_INIT1(NONEXT, NOCHILD, 66, 66, 2, 2, NOTEXT, cgr_see_palette, NOFEEL,
									NOOPT, NOGROUP, 0, NOKEY, 0);
static Menuhdr grid_test_menu = MENU_INIT0(70, 70, 10, 10, 0, PANELMENU, &t_grid_sel, NULL, NULL,
										   seebg_white, NULL, NULL, 0, 0, NULL, NULL, NULL);

static Menuhdr thumb_test_menu = MENU_INIT0(80, 60, 10, 10, 0, PANELMENU, NULL, NULL, NULL,
											seebg_white, NULL, NULL, 0, 0, NULL, NULL, NULL);

static void remove_driver(void);
static void tcurs_end(void);
static Menuhdr test_pull; /* the "home" pull-down, loaded by a test */

/* Runs after every test, also one that failed part way, so that a failure
 * leaves no window open and no scope pushed for the tests after it. */
static void teardown(void)
{
	Menuhdr* menus[6] = {&menu_c,        &menu_b,         &menu_a,
						 &pal_test_menu, &grid_test_menu, &thumb_test_menu};
	int i;

	remove_driver();
	tcurs_end();
	for (i = 0; i < PJ_CLASS_STACK_MAX; i++) {
		pj_class_pop();
	}
	if (thecel != NULL) {
		free_the_cel();
	}
	if (mask_rast != NULL) {
		free_the_mask();
	}
	if (vb.screen != NULL) {
		cleanup_wait_wndo(vb.screen);
	}
	disable_textboxes();
	for (i = 0; i < 6; i++) {
		if (menus[i]->mw != NULL || menus[i]->group != NULL) {
			close_menu(menus[i]);
		}
	}
	if (vl.zoomwndo != NULL) {
		close_zwinmenu();
	}
	if (test_pull.mw != NULL) {
		close_menu(&test_pull);
	}
	if (test_pull.mbs != NULL) {
		smu_free_pull(&test_pull);
		memset(&test_pull, 0, sizeof(test_pull));
	}
	menu_a.x = 20;
	menu_a.y = 20;
	menu_b.x = 70;
	menu_b.y = 40;
	if (pencel_flags_saved) {
		PENWNDO->flags = pencel_flags;
		pencel_flags_saved = false;
	}
	with_swatch = 0;
	if (ideals_saved && vb.screen != NULL) {
		set_new_mucolors(saved_ideals, vb.screen);
		ideals_saved = false;
	}
	undo_fixture_cleanup();
}

MU_TEST(menu_window_pixels_are_ui_class)
{
	Rectangle r;

	mu_check(begin());
	with_swatch = 0;
	draw_picture();
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	mu_check(menu_a.mw->w.flags & WNDO_UICLASS);
	r = rect_of(&menu_a);
	/* The whole menu, frame, fills and text, is UI; the band outside it
	 * stays UI and the rest of the picture PIC. */
	mu_check(menu_class_errors(&menu_a) == 0);
	mu_check(wrong_class(0, 30, r.x, 3, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(0, 0, r.x, 30, PJ_CLASS_PIC) == 0);
	/* Indices are what the menu drew. */
	mu_check(idx_at(r.x, r.y) == vb.screen->SWHITE);
	mu_check(idx_at(r.x + 2, r.y + 2) == vb.screen->SGREY);
	/* Drawing into it again, outside any redraw, is UI too, and leaves
	 * the current class as it was. */
	pj_set_rect(&menu_a.mw->w, 3, 1, 1, 5, 5);
	mu_check(wrong_class(r.x + 1, r.y + 1, 5, 5, PJ_CLASS_UI) == 0);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	close_menu(&menu_a);
}

static Errcode put_wait_box(char* text, ...)
{
	va_list args;
	Errcode err;

	/* justify_line writes into the string it is given. */
	static char wait_str[] = "Wait";

	va_start(args, text);
	err = va_wait_wndo(vb.screen, wait_str, NULL, text, args);
	va_end(args);
	return err;
}

MU_TEST(wait_box_pixels_are_ui_class)
{
	static char text[] = "working";
	Wndo* w;
	Rectangle r;
	Snap before;

	mu_check(begin());
	draw_picture();
	snap_take(&before);
	enable_textboxes();
	mu_check(put_wait_box(text) >= 0);
	w = vb.screen->wait_box;
	mu_check(w != NULL);
	if (w != NULL) {
		mu_check(w->flags & WNDO_UICLASS);
		r.x = w->x;
		r.y = w->y;
		r.width = w->width;
		r.height = w->height;
		mu_check(wrong_class(r.x, r.y, r.width, r.height, PJ_CLASS_UI) == 0);
		mu_check(snap_diff(&before, &r) == 0);
		cleanup_wait_wndo(vb.screen);
		mu_check(snap_diff(&before, NULL) == 0);
	}
	disable_textboxes();
	snap_free(&before);
}

MU_TEST(pencel_pixels_are_pic_class)
{
	Wndo* pen = PENWNDO;
	Rectangle r;

	mu_check(begin());
	mu_check(pen != &vb.screen->wndo); /* the pencel is a window of its own */
	r.x = pen->x;
	r.y = pen->y;
	r.width = pen->width;
	r.height = pen->height;
	/* The pencel carries WNDO_MUCOLORS while the flic border is up; that is
	 * not the UI flag. */
	pencel_flags = pen->flags; /* restored by teardown */
	pencel_flags_saved = true;
	pen->flags |= WNDO_MUCOLORS;
	mu_check(!(pen->flags & WNDO_UICLASS));
	/* Make the area UI first so the test sees the pencel's writes. */
	pj_class_push(PJ_CLASS_UI);
	pj_set_rast(pen, 9);
	pj_class_pop();
	mu_check(wrong_class(r.x, r.y, r.width, r.height, PJ_CLASS_UI) == 0);
	pj_set_rast(pen, 5);
	mu_check(wrong_class(r.x, r.y, r.width, r.height, PJ_CLASS_PIC) == 0);
	mu_check(idx_at(r.x, r.y) == 5);
	/* Each kind of write. */
	pj_class_push(PJ_CLASS_UI);
	pj_set_rast(pen, 9);
	pj_class_pop();
	pj_put_dot(pen, 1, 0, 0);
	pj_set_hline(pen, 2, 0, 2, 8);
	pj_set_vline(pen, 3, 10, 0, 6);
	gftext(pen, vb.screen->mufont, "AB", 12, 8, 4, TM_MASK1, 0);
	mu_check(cls_at(r.x, r.y) == PJ_CLASS_PIC && cls_at(r.x + 1, r.y) == PJ_CLASS_UI);
	mu_check(wrong_class(r.x, r.y + 2, 8, 1, PJ_CLASS_PIC) == 0);
	mu_check(wrong_class(r.x + 10, r.y, 1, 6, PJ_CLASS_PIC) == 0);
	mu_check(wrong_class(r.x + 12, r.y + 8, 16, 8, PJ_CLASS_PIC) > 0);
}

MU_TEST(closing_a_menu_restores_the_classes_under_it)
{
	Snap before;

	mu_check(begin());
	with_swatch = 1;
	draw_picture();
	snap_take(&before);
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	mu_check(open_menu(vb.screen, &menu_b, NULL, NULL) >= 0);
	mu_check(menu_class_errors(&menu_b) == 0);
	/* Close the top one, then the bottom one: everything is as before,
	 * the UI band that was under the menus included. */
	close_menu(&menu_b);
	mu_check(menu_class_errors(&menu_a) == 0);
	close_menu(&menu_a);
	mu_check(snap_diff(&before, NULL) == 0);
	/* Closed in the other order. */
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	mu_check(open_menu(vb.screen, &menu_b, NULL, NULL) >= 0);
	close_menu(&menu_a);
	mu_check(menu_class_errors(&menu_b) == 0);
	close_menu(&menu_b);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
}

MU_TEST(moving_a_menu_carries_its_classes)
{
	Snap before;
	Rectangle newpos, now;

	mu_check(begin());
	with_swatch = 1;
	draw_picture();
	snap_take(&before);
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	mu_check(menu_class_errors(&menu_a) == 0);
	/* Move it over the UI band and away from its first place: the menu's
	 * UI pixels and its PIC swatch go with it, and its old place is the
	 * picture again. */
	copy_rectfields(&menu_a.mw->w, &newpos);
	newpos.x += 90;
	newpos.y = 10;
	reposit_wndo(&menu_a.mw->w, &newpos, NULL);
	now = rect_of(&menu_a);
	mu_check(now.x == newpos.x && now.y == newpos.y);
	mu_check(menu_class_errors(&menu_a) == 0);
	mu_check(idx_at(swatch_of(&menu_a).x, swatch_of(&menu_a).y) == 7);
	mu_check(snap_diff(&before, &now) == 0);
	/* Hidden and shown again. */
	hide_menu(&menu_a);
	mu_check(snap_diff(&before, NULL) == 0);
	mu_check(show_menu(&menu_a) >= 0);
	mu_check(menu_class_errors(&menu_a) == 0);
	close_menu(&menu_a);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
}

MU_TEST(picture_drawn_behind_a_menu_is_pic_class_when_revealed)
{
	Wndo* pen = PENWNDO;
	Wndo* root = &vb.screen->wndo;
	Menuhdr* m = &menu_b;
	Rectangle r;
	Snap before;
	int px, py, rx, ry;

	mu_check(begin());
	with_swatch = 0;
	draw_picture();
	snap_take(&before);
	/* Put the menu over the corner of the pencel and over the root. */
	m->x = pen->x + pen->width - 20;
	m->y = pen->y + pen->height - 10;
	mu_check(open_menu(vb.screen, m, NULL, NULL) >= 0);
	r = rect_of(m);
	mu_check(menu_class_errors(m) == 0);
	/* Draw picture pixels into the pencel and the root where the menu
	 * covers them: they go into the menu's backing store, so the screen
	 * still shows the menu. */
	px = pen->width - 10;
	py = pen->height - 4;
	rx = r.x + r.width - 8;
	ry = r.y + r.height - 6;
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(root, 9, rx, ry, 4, 4); /* make them UI first */
	pj_set_rect(pen, 9, px, py, 4, 4);
	pj_class_pop();
	pj_set_rect(pen, 200, px, py, 4, 4);
	pj_set_rect(root, 201, rx, ry, 4, 4);
	mu_check(menu_class_errors(m) == 0);
	mu_check(idx_at(pen->x + px, pen->y + py) != 200);
	close_menu(m);
	mu_check(idx_at(pen->x + px, pen->y + py) == 200);
	mu_check(wrong_class(pen->x + px, pen->y + py, 4, 4, PJ_CLASS_PIC) == 0);
	mu_check(idx_at(rx, ry) == 201);
	mu_check(wrong_class(rx, ry, 4, 4, PJ_CLASS_PIC) == 0);
	/* Nothing else changed: just the two 4x4 squares. */
	mu_check(snap_diff(&before, NULL) == 2 * 4 * 4);
	snap_free(&before);
}

MU_TEST(caller_scope_overrides_window_class)
{
	Wndo* pen = PENWNDO;
	Rectangle sw;

	mu_check(begin());
	/* A PIC scope inside a UI window: the menu's swatch. */
	with_swatch = 1;
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	sw = swatch_of(&menu_a);
	mu_check(wrong_class(sw.x, sw.y, sw.width, sw.height, PJ_CLASS_PIC) == 0);
	mu_check(menu_class_errors(&menu_a) == 0);
	/* A UI scope over a PIC window: marks on the picture. */
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(pen, 251, 0, 0, 6, 2);
	pj_class_pop();
	mu_check(wrong_class(pen->x, pen->y, 6, 2, PJ_CLASS_UI) == 0);
	/* Nested scopes: the innermost caller wins, and a pop restores the
	 * outer one, not the window's default. */
	pj_class_push(PJ_CLASS_PIC);
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(&menu_a.mw->w, 1, 2, 2, 2, 2);
	pj_class_pop();
	pj_set_rect(&menu_a.mw->w, 1, 6, 2, 2, 2);
	pj_class_pop();
	mu_check(wrong_class(rect_of(&menu_a).x + 2, rect_of(&menu_a).y + 2, 2, 2, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(rect_of(&menu_a).x + 6, rect_of(&menu_a).y + 2, 2, 2, PJ_CLASS_PIC) == 0);
	/* With no scope open the windows' own classes apply again. */
	pj_set_rect(&menu_a.mw->w, 1, 10, 2, 2, 2);
	pj_set_rect(pen, 4, 0, 0, 2, 2);
	mu_check(wrong_class(rect_of(&menu_a).x + 10, rect_of(&menu_a).y + 2, 2, 2, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(pen->x, pen->y, 2, 2, PJ_CLASS_PIC) == 0);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	close_menu(&menu_a);
}

MU_TEST(cursor_save_under_restores_the_classes_under_it)
{
	Rectangle r;

	mu_check(begin());
	with_swatch = 1;
	draw_picture();
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	r = rect_of(&menu_a);
	/* Over the menu's edge and its picture-colour swatch, then away. */
	icb.cx = r.x + 2;
	icb.cy = r.y + 2;
	show_rastcursor(&menu_cursor.hdr);
	hide_rastcursor(&menu_cursor.hdr);
	icb.cx = swatch_of(&menu_a).x + 2;
	icb.cy = swatch_of(&menu_a).y + 2;
	show_rastcursor(&menu_cursor.hdr);
	hide_rastcursor(&menu_cursor.hdr);
	mu_check(menu_class_errors(&menu_a) == 0);
}

/* Pixels whose index is the same as in s but whose class is not: a draw
 * that left a pixel alone must leave its class alone too. */
static long untouched_class_changes(const Snap* s)
{
	Raster* r = scr();
	LONG bpr = r->hw.bm.bpr;
	long n = 0;
	int x, y;

	for (y = 0; y < r->height; y++) {
		for (x = 0; x < r->width; x++) {
			size_t o = (size_t)y * bpr + x;

			if (s->idx[o] == r->hw.bm.bp[0][o] && s->cls[o] != class_plane()[o]) {
				n++;
			}
		}
	}
	return n;
}

/* While a brush cursor is up over a menu's edge, the menu pixels it does
 * not cover keep their class (no box of picture colours around the brush),
 * and the cursor image's clear pixels leave the picture PIC. */
MU_TEST(brush_cursor_changes_no_class_where_it_draws_nothing)
{
	Rastcursor* rc = &pen_cursor;
	Rectangle r;
	Snap before;
	int size;

	mu_check(begin());
	with_swatch = 1;
	draw_picture();
	if (rc->cel == NULL) {
		mu_check(init_cursors() >= Success);
	}
	mu_check(rc->cel != NULL && vl.brush != NULL);
	if (rc->cel == NULL || vl.brush == NULL) {
		return;
	}
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	r = rect_of(&menu_a);
	vl.hide_brush = 0;
	vs.zoom_open = 0;
	for (size = 0; size <= 30; size += 10) {
		vs.use_brush = size > 0;
		set_brush_size(size);
		icb.cx = (SHORT)(r.x + r.width / 2);
		icb.cy = (SHORT)(r.y - 3);
		snap_take(&before);
		rc->hdr.showit(&rc->hdr);
		mu_check(untouched_class_changes(&before) == 0);
		rc->hdr.hideit(&rc->hdr);
		mu_check(snap_diff(&before, NULL) == 0);
		snap_free(&before);
	}
	vs.use_brush = 0;
	set_brush_size(0);
	close_menu(&menu_a);
}

/* A brush bigger than the cursor cel is saved under separately (ubrush);
 * hiding it must put back the classes under it, not make them PIC. */
MU_TEST(large_brush_save_under_restores_the_classes_under_it)
{
	Rastcursor* rc = &pen_cursor;
	Rectangle r;
	Snap before;
	int size;

	mu_check(begin());
	with_swatch = 1;
	draw_picture();
	if (rc->cel == NULL) {
		mu_check(init_cursors() >= Success);
	}
	mu_check(rc->cel != NULL && vl.brush != NULL);
	if (rc->cel == NULL || vl.brush == NULL) {
		return;
	}
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	r = rect_of(&menu_a);
	vs.use_brush = 1;
	vl.hide_brush = 0;
	vs.zoom_open = 0;
	for (size = 12; size <= 30; size += 9) {
		set_brush_size(size);
		/* just above the menu, so the brush reaches over its top edge */
		icb.cx = (SHORT)(r.x + r.width / 2);
		icb.cy = (SHORT)(r.y - 3);
		snap_take(&before);
		rc->hdr.showit(&rc->hdr);
		rc->hdr.hideit(&rc->hdr);
		mu_check(menu_class_errors(&menu_a) == 0);
		mu_check(snap_diff(&before, NULL) == 0);
		snap_free(&before);
	}
	vs.use_brush = 0;
	set_brush_size(0);
	close_menu(&menu_a);
}

MU_TEST(legacy_goldens_unchanged_by_tagged_screen)
{
	Rcel* vis = vb.screen->viscel;
	GoldenFrame f;
	long ui_pixels = 0, mismatches = 0;
	int x, y, i;

	mu_check(begin());
	/* A palette that is not the default one, so the menu colours are not
	 * at 251-255 by accident. */
	for (i = 0; i < COLORS; i++) {
		vis->cmap->ctab[i].r = (UBYTE)(i * 3 + 11);
		vis->cmap->ctab[i].g = (UBYTE)(255 - i);
		vis->cmap->ctab[i].b = (UBYTE)(i * 7 + 2);
	}
	pj_cmap_load(vis, vis->cmap);
	with_swatch = 1;
	draw_picture();
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	/* The presented frame is the palette lookup of the index plane, except
	 * for UI pixels at 250-255: those show the current colour and the
	 * configured menu colours. */
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (y = 0; y < f.height; y++) {
		for (x = 0; x < f.width; x++) {
			const Rgb3* c = &vis->cmap->ctab[idx_at(x, y)];
			const unsigned char* p = f.rgb + ((size_t)y * f.width + x) * 3;

			if (cls_at(x, y) == PJ_CLASS_UI && idx_at(x, y) >= FIRST_MUCOLOR) {
				c = &vb.screen->mc_ideals[idx_at(x, y) - FIRST_MUCOLOR];
			} else if (cls_at(x, y) == PJ_CLASS_UI && idx_at(x, y) == CURS_CCOLOR) {
				c = &vis->cmap->ctab[(Pixel)vs.ccolor];
			}
			ui_pixels += cls_at(x, y) == PJ_CLASS_UI;
			if (p[0] != c->r || p[1] != c->g || p[2] != c->b) {
				mismatches++;
			}
		}
	}
	mu_check(ui_pixels > 0);
	mu_check(mismatches == 0);
	golden_frame_free(&f);
	close_menu(&menu_a);
}

/*--------------------------------------------------------------*/
/* Fixed menu colours.                                          */
/*--------------------------------------------------------------*/

static void save_ideals(void)
{
	memcpy(saved_ideals, vb.screen->mc_ideals, sizeof(saved_ideals));
	ideals_saved = true;
}

/* Loads ctab as the picture's palette, as Animator does. */
static void use_palette(const Rgb3* ctab)
{
	memcpy(vb.pencel->cmap->ctab, ctab, COLORS * sizeof(Rgb3));
	if (vb.screen->wndo.cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, vb.screen->wndo.cmap);
	}
	see_cmap();
}

static Rgb3 pal[COLORS];

static void black_palette(void)
{
	memset(pal, 0, sizeof(pal));
	use_palette(pal);
}

static bool rgb_eq(uint32_t c, const Rgb3* rgb)
{
	return ((c >> 16) & 0xFF) == rgb->r && ((c >> 8) & 0xFF) == rgb->g && (c & 0xFF) == rgb->b;
}

static const unsigned char* frame_px(const GoldenFrame* f, int x, int y)
{
	return f->rgb + ((size_t)y * f->width + x) * 3;
}

static bool frame_has_rgb(const GoldenFrame* f, const Rectangle* r, const Rgb3* c)
{
	int x, y;

	for (y = r->y; y < r->y + r->height; y++) {
		for (x = r->x; x < r->x + r->width; x++) {
			const unsigned char* p = frame_px(f, x, y);

			if (p[0] == c->r && p[1] == c->g && p[2] == c->b) {
				return true;
			}
		}
	}
	return false;
}

MU_TEST(menu_presents_configured_rgb_under_all_black_palette)
{
	const Rgb3* ideals;
	const uint32_t* table;
	GoldenFrame f;
	Rectangle r;
	Rgb3 black = {0, 0, 0};
	int i;

	mu_check(begin());
	ideals = vb.screen->mc_ideals;
	black_palette();
	with_swatch = 0;
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(vb.screen->mc_colors[i] == FIRST_MUCOLOR + i);
	}
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	r = rect_of(&menu_a);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(frame_has_rgb(&f, &r, &ideals[i]));
	}
	/* The picture's palette is untouched: its 251-255 are still black. */
	table = pj_present_table();
	for (i = FIRST_MUCOLOR; i < FIRST_MUCOLOR + NUM_MUCOLORS; i++) {
		mu_check(rgb_eq(table[i], &black));
		mu_check(rgb_eq(table[256 + i], &ideals[i - FIRST_MUCOLOR]));
	}
	golden_frame_free(&f);
	close_menu(&menu_a);
}

MU_TEST(pic_pixel_253_shows_palette_colour_with_menu_up)
{
	Wndo* pen = PENWNDO;
	Rgb3 mine = {10, 200, 30};
	GoldenFrame f;
	Rectangle r;
	const unsigned char* p;

	mu_check(begin());
	/* So poor a palette that the old code overrode 251-255. */
	memset(pal, 0, sizeof(pal));
	pal[253] = mine;
	use_palette(pal);
	pj_set_rect(pen, 253, 0, 0, 4, 4);
	menu_a.x = vb.screen->wndo.width - 110;
	menu_a.y = vb.screen->wndo.height - 50;
	with_swatch = 0;
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	r = rect_of(&menu_a);
	mu_check(!in_rect(pen->x, pen->y, &r));
	mu_check(cls_at(pen->x, pen->y) == PJ_CLASS_PIC);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	p = frame_px(&f, pen->x, pen->y);
	mu_check(p[0] == mine.r && p[1] == mine.g && p[2] == mine.b);
	/* And the menu is still in the menu colours. */
	mu_check(frame_has_rgb(&f, &r, &vb.screen->mc_ideals[MC_WHITE]));
	golden_frame_free(&f);
	close_menu(&menu_a);
}

MU_TEST(palette_change_redraws_no_menu_window)
{
	GoldenFrame f;
	SHORT csetid;
	int i;

	mu_check(begin());
	pj_get_default_cmap(vb.pencel->cmap);
	memcpy(pal, vb.pencel->cmap->ctab, sizeof(pal));
	use_palette(pal);
	with_swatch = 0;
	mu_check(open_menu(vb.screen, &menu_c, NULL, NULL) >= 0);
	csetid = vb.screen->mc_csetid;
	redraw_count = 0;
	/* Palettes that move every closest colour, then back. */
	black_palette();
	check_waitasks();
	for (i = 0; i < COLORS; i++) {
		pal[i].r = (UBYTE)i;
		pal[i].g = (UBYTE)(255 - i);
		pal[i].b = (UBYTE)(i * 7);
	}
	use_palette(pal);
	check_waitasks();
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	golden_frame_free(&f);
	check_waitasks();
	mu_check(redraw_count == 0);
	mu_check(vb.screen->mc_csetid == csetid);
	close_menu(&menu_c);
}

MU_TEST(changing_menu_colours_updates_ui_table_and_bumps_csetid)
{
	Rgb3 mine[NUM_MUCOLORS] = {
		{1, 2, 3}, {40, 50, 60}, {100, 110, 120}, {200, 210, 220}, {250, 5, 9},
	};
	const uint32_t* table;
	GoldenFrame f;
	Rectangle r;
	SHORT csetid;
	int i;

	mu_check(begin());
	save_ideals();
	black_palette();
	with_swatch = 0;
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	csetid = vb.screen->mc_csetid;
	set_new_mucolors(mine, vb.screen);
	mu_check(vb.screen->mc_csetid != csetid);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(vb.screen->mc_colors[i] == FIRST_MUCOLOR + i);
		mu_check(memcmp(&vb.screen->mc_ideals[i], &mine[i], sizeof(Rgb3)) == 0);
	}
	/* The table is refilled at once, before anything is presented. */
	table = pj_present_table();
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(rgb_eq(table[256 + FIRST_MUCOLOR + i], &mine[i]));
		mu_check(rgb_eq(table[FIRST_MUCOLOR + i], &pal[FIRST_MUCOLOR + i]));
	}
	/* The open menu shows the new colours without being redrawn. */
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	r = rect_of(&menu_a);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(frame_has_rgb(&f, &r, &mine[i]));
	}
	golden_frame_free(&f);
	/* A palette change is not a menu-colour change. */
	csetid = vb.screen->mc_csetid;
	pal[3].r = 77;
	use_palette(pal);
	mu_check(vb.screen->mc_csetid == csetid);
	close_menu(&menu_a);
}

MU_TEST(ui_table_250_follows_current_colour)
{
	Rgb3 ideals[NUM_MUCOLORS] = {
		{1, 2, 3}, {40, 50, 60}, {100, 110, 120}, {200, 210, 220}, {250, 5, 9},
	};
	uint32_t pic[256], ui[256];
	const uint32_t* table;
	GoldenFrame f;
	SHORT occolor;
	int i;

	for (i = 0; i < 256; i++) {
		pic[i] = 0xFF000000u | ((uint32_t)i << 16) | ((uint32_t)(i ^ 0x55) << 8) |
				 (uint32_t)(255 - i);
	}
	mc_build_ui_table(pic, ideals, 17, ui);
	for (i = 0; i < 256; i++) {
		if (i == CURS_CCOLOR) {
			mu_check((ui[i] & 0xFFFFFFu) == (pic[17] & 0xFFFFFFu));
		} else if (i >= FIRST_MUCOLOR && i < FIRST_MUCOLOR + NUM_MUCOLORS) {
			mu_check(rgb_eq(ui[i], &ideals[i - FIRST_MUCOLOR]));
		} else {
			mu_check((ui[i] & 0xFFFFFFu) == (pic[i] & 0xFFFFFFu));
		}
	}
	mc_build_ui_table(pic, ideals, 200, ui);
	mu_check((ui[CURS_CCOLOR] & 0xFFFFFFu) == (pic[200] & 0xFFFFFFu));

	/* In the application: the presented table follows vs.ccolor. */
	mu_check(begin());
	for (i = 0; i < COLORS; i++) {
		pal[i].r = (UBYTE)i;
		pal[i].g = (UBYTE)(i * 3);
		pal[i].b = (UBYTE)(255 - i);
	}
	use_palette(pal);
	occolor = vs.ccolor;
	vs.ccolor = 33;
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	golden_frame_free(&f);
	table = pj_present_table();
	mu_check(rgb_eq(table[256 + CURS_CCOLOR], &pal[33]));
	vs.ccolor = 90;
	mu_check(golden_capture_screen(&f) == 0);
	golden_frame_free(&f);
	mu_check(rgb_eq(table[256 + CURS_CCOLOR], &pal[90]));
	vs.ccolor = occolor;
}

/* The lookup scripts saw: plain closest for each menu colour. */
static void plain_closest(const Cmap* cmap, const Rgb3* ideals, Pixel* out)
{
	int i;

	for (i = 0; i < NUM_MUCOLORS; i++) {
		out[i] = (Pixel)closestc(&ideals[i], cmap->ctab, cmap->num_colors);
	}
}

MU_TEST(mc_legacy_indices_plain_closest_when_distinct)
{
	Cmap* cmap = NULL;
	Pixel got[NUM_MUCOLORS], want[NUM_MUCOLORS];
	const Rgb3* ideals;
	int i;

	mu_check(begin());
	ideals = vb.screen->mc_ideals;
	mu_check(pj_cmap_alloc(&cmap, COLORS) >= Success);
	pj_get_default_cmap(cmap);
	/* Move the menu colours away from 251-255 so "closest" is not trivial. */
	for (i = FIRST_MUCOLOR; i < COLORS; i++) {
		cmap->ctab[i].r = cmap->ctab[i].g = cmap->ctab[i].b = 7;
	}
	for (i = 0; i < NUM_MUCOLORS; i++) {
		cmap->ctab[20 + 3 * i] = ideals[i];
	}
	plain_closest(cmap, ideals, want);
	mc_legacy_indices(cmap, ideals, got);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(got[i] == want[i]);
		mu_check(got[i] < FIRST_MUCOLOR);
	}
	pj_cmap_free(cmap);
}

MU_TEST(mc_legacy_indices_forced_unique_when_not_distinct)
{
	Cmap* cmap = NULL;
	Pixel got[NUM_MUCOLORS], want[NUM_MUCOLORS];
	UBYTE ignore[NUM_MUCOLORS];
	const Rgb3* ideals;
	int i, j;

	mu_check(begin());
	ideals = vb.screen->mc_ideals;
	mu_check(pj_cmap_alloc(&cmap, COLORS) >= Success);
	/* A grey ramp too dark for the light menu colours to be told apart. */
	for (i = 0; i < COLORS; i++) {
		cmap->ctab[i].r = cmap->ctab[i].g = cmap->ctab[i].b = (UBYTE)(i / 8);
	}
	plain_closest(cmap, ideals, want);
	mu_check(want[MC_WHITE] == want[MC_BRIGHT]); /* not distinct */
	for (i = 0; i < NUM_MUCOLORS; i++) {
		Rgb3 c = ideals[i];

		want[i] = (Pixel)closestc_excl(&c, cmap->ctab, cmap->num_colors, ignore, i);
		ignore[i] = want[i];
	}
	mc_legacy_indices(cmap, ideals, got);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(got[i] == want[i]);
		for (j = 0; j < i; j++) {
			mu_check(got[i] != got[j]);
		}
	}
	pj_cmap_free(cmap);
}

MU_TEST(one_palette_keeps_slots_251_255_for_picture_colours)
{
	Wndo* pen = PENWNDO;
	Rgb3 black = {0, 0, 0};
	int i, x, y;

	mu_check(begin());
	/* A picture of four colours, none of them a menu colour. */
	memset(pal, 0, sizeof(pal));
	pal[1].r = 200;
	pal[2].g = 90;
	pal[3].b = 160;
	use_palette(pal);
	for (y = 0; y < pen->height; y++) {
		for (x = 0; x < pen->width; x++) {
			pj_put_dot(pen, (Pixel)((x + y) & 3), x, y);
		}
	}
	save_undo();
	one_palette();
	/* The built palette has its four colours packed at the start and the
	 * rest unused; nothing was put at 251-255 for the menus. */
	for (i = FIRST_MUCOLOR; i < FIRST_MUCOLOR + NUM_MUCOLORS; i++) {
		mu_check(memcmp(&vb.pencel->cmap->ctab[i], &black, sizeof(Rgb3)) == 0);
	}
}

/*--------------------------------------------------------------*/
/* Picture colours inside menus.                                */
/*--------------------------------------------------------------*/

/* A palette whose entries all differ from each other and from the menu
 * colours, loaded as the picture's.  A swatch presented through the UI
 * table then shows a different RGB from one presented through the
 * picture's palette, for every index 250-255. */
static bool distinct_palette(void)
{
	int i, j;

	for (i = 0; i < COLORS; i++) {
		pal[i].r = (UBYTE)i;
		pal[i].g = (UBYTE)(255 - i);
		pal[i].b = (UBYTE)((i * 37) & 0xFF);
	}
	use_palette(pal);
	for (i = CURS_CCOLOR; i < COLORS; i++) {
		for (j = 0; j < NUM_MUCOLORS; j++) {
			if (memcmp(&pal[i], &vb.screen->mc_ideals[j], sizeof(Rgb3)) == 0) {
				return false;
			}
		}
	}
	return true;
}

/* b's rectangle on the screen. */
static Rectangle button_rect(Button* b)
{
	Rectangle r;

	r.x = b->root->w.x + b->x;
	r.y = b->root->w.y + b->y;
	r.width = b->width;
	r.height = b->height;
	return r;
}

static long count_rgb(const GoldenFrame* f, const Rectangle* r, const Rgb3* c)
{
	long n = 0;
	int x, y;

	for (y = r->y; y < r->y + r->height; y++) {
		for (x = r->x; x < r->x + r->width; x++) {
			const unsigned char* p = frame_px(f, x, y);

			if (p[0] == c->r && p[1] == c->g && p[2] == c->b) {
				n++;
			}
		}
	}
	return n;
}

static bool is_menu_index(UBYTE ix)
{
	return ix >= FIRST_MUCOLOR && ix < FIRST_MUCOLOR + NUM_MUCOLORS;
}

/* Pixels of r that are UI class with an index that is not a menu colour:
 * a picture colour drawn outside a PIC scope. */
static long ui_non_menu(const Rectangle* r)
{
	long n = 0;
	int x, y;

	for (y = r->y; y < r->y + r->height; y++) {
		for (x = r->x; x < r->x + r->width; x++) {
			if (cls_at(x, y) == PJ_CLASS_UI && !is_menu_index(idx_at(x, y))) {
				n++;
			}
		}
	}
	return n;
}

/* Pixels of r whose presented RGB is not the picture palette's entry for
 * their index, among the PIC pixels. */
static long pic_rgb_mismatches(const GoldenFrame* f, const Rectangle* r)
{
	long n = 0;
	int x, y;

	for (y = r->y; y < r->y + r->height; y++) {
		for (x = r->x; x < r->x + r->width; x++) {
			const Rgb3* c = &pal[idx_at(x, y)];
			const unsigned char* p = frame_px(f, x, y);

			if (cls_at(x, y) == PJ_CLASS_PIC && (p[0] != c->r || p[1] != c->g || p[2] != c->b)) {
				n++;
			}
		}
	}
	return n;
}

/* Inks 250-255, then the current colour twice; bundle 0 is 250-255 with
 * the current colour in it, bundle 1 empty. */
static int open_pal_test_menu(Pixel ccolor)
{
	int i;

	for (i = 0; i < 6; i++) {
		vs.inks[i] = (Pixel)(CURS_CCOLOR + i);
		vs.buns[0].bundle[i] = (UBYTE)(CURS_CCOLOR + i);
	}
	vs.inks[6] = vs.inks[7] = ccolor;
	vs.buns[0].bun_count = 6;
	vs.buns[1].bun_count = 0;
	vs.use_bun = 0;
	vs.ccolor = ccolor;
	scale_powell_palette(&vb.screen->menu_scale);
	return open_menu(vb.screen, &pal_test_menu, NULL, NULL) >= 0;
}

static Button* inkwell(int i)
{
	Button* b = minipal_sel.children;

	while (b != NULL && b->identity != i) {
		b = b->next;
	}
	return b;
}

MU_TEST(mini_palette_swatches_present_picture_colours_250_to_255)
{
	GoldenFrame f;
	Rectangle r;
	int i;

	mu_check(begin());
	mu_check(distinct_palette());
	mu_check(open_pal_test_menu(3));
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (i = 0; i < 6; i++) {
		mu_check(inkwell(i) != NULL);
		if (inkwell(i) == NULL) {
			continue;
		}
		r = button_rect(inkwell(i));
		/* Most of the inside is the ink's own colour. */
		mu_check(count_rgb(&f, &r, &pal[CURS_CCOLOR + i]) >=
				 (long)(r.width - 2) * (r.height - 2) / 2);
		mu_check(ui_non_menu(&r) == 0);
		mu_check(pic_rgb_mismatches(&f, &r) == 0);
	}
	golden_frame_free(&f);
}

MU_TEST(palette_editor_cells_present_picture_colours_250_to_255)
{
	GoldenFrame f;
	Rectangle r;
	long before[6];
	int i;

	mu_check(begin());
	mu_check(distinct_palette());
	mu_check(open_pal_test_menu(3));
	r = button_rect(&pal_pal_sel);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (i = 0; i < 6; i++) {
		before[i] = count_rgb(&f, &r, &pal[CURS_CCOLOR + i]);
		mu_check(before[i] >= 20);
	}
	mu_check(ui_non_menu(&r) == 0);
	mu_check(pic_rgb_mismatches(&f, &r) == 0);
	golden_frame_free(&f);
	/* Switching to the empty bundle takes the bright frames off 250-255:
	 * the edges they covered are redrawn in the cells' colours. */
	change_cluster_mode(&t_mode_sel);
	mu_check(vs.use_bun == 1);
	mu_check(golden_capture_screen(&f) == 0);
	for (i = 0; i < 6; i++) {
		mu_check(count_rgb(&f, &r, &pal[CURS_CCOLOR + i]) > before[i]);
	}
	mu_check(ui_non_menu(&r) == 0);
	mu_check(pic_rgb_mismatches(&f, &r) == 0);
	golden_frame_free(&f);
}

MU_TEST(cluster_box_presents_picture_colours)
{
	GoldenFrame f;
	Rectangle r;
	int i;

	mu_check(begin());
	mu_check(distinct_palette());
	mu_check(open_pal_test_menu(3));
	r = button_rect(&t_clu_sel);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (i = 0; i < 6; i++) {
		mu_check(count_rgb(&f, &r, &pal[CURS_CCOLOR + i]) >= (long)(r.height - 2) * 4);
	}
	mu_check(ui_non_menu(&r) == 0);
	mu_check(pic_rgb_mismatches(&f, &r) == 0);
	golden_frame_free(&f);
}

MU_TEST(inkwell_and_current_colour_box_present_picture_colours)
{
	static const Pixel ccolors[2] = {252, 254};
	GoldenFrame f;
	Rectangle r;
	int i;

	for (i = 0; i < 2; i++) {
		Pixel cc = ccolors[i];

		mu_check(begin());
		mu_check(distinct_palette());
		mu_check(open_pal_test_menu(cc));
		memset(&f, 0, sizeof(f));
		mu_check(golden_capture_screen(&f) == 0);
		/* The current colour box. */
		r = button_rect(&t_cco_sel);
		mu_check(count_rgb(&f, &r, &pal[cc]) >= (long)(r.width - 2) * (r.height - 2));
		mu_check(ui_non_menu(&r) == 0);
		/* The inkwell holding the current colour. */
		r = button_rect(inkwell(6));
		mu_check(count_rgb(&f, &r, &pal[cc]) >= (long)(r.width - 2) * (r.height - 2) / 2);
		mu_check(ui_non_menu(&r) == 0);
		mu_check(pic_rgb_mismatches(&f, &r) == 0);
		golden_frame_free(&f);
		close_menu(&pal_test_menu);
		undo_fixture_cleanup();
	}
}

MU_TEST(swatch_frame_stays_ui_class)
{
	const Rgb3* ideals;
	GoldenFrame f;
	Rectangle r;
	int i;

	mu_check(begin());
	ideals = vb.screen->mc_ideals;
	mu_check(distinct_palette());
	mu_check(open_pal_test_menu(252));
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	/* Inkwell frames: grey, red round the current colour. */
	for (i = 0; i < 7; i++) {
		r = button_rect(inkwell(i));
		mu_check(cls_at(r.x + r.width / 2, r.y) == PJ_CLASS_UI);
		mu_check(cls_at(r.x + r.width / 2, r.y + r.height / 2) == PJ_CLASS_PIC);
	}
	r = button_rect(inkwell(0));
	mu_check(count_rgb(&f, &r, &ideals[MC_GREY]) > 0);
	r = button_rect(inkwell(6));
	mu_check(count_rgb(&f, &r, &ideals[MC_RED]) > 0);
	/* The current colour box's grey frame. */
	r = button_rect(&t_cco_sel);
	mu_check(cls_at(r.x, r.y + r.height / 2) == PJ_CLASS_UI);
	mu_check(idx_at(r.x, r.y + r.height / 2) == vb.screen->SGREY);
	mu_check(cls_at(r.x + r.width / 2, r.y + r.height / 2) == PJ_CLASS_PIC);
	/* The cluster bar's frame and its mark on the current colour. */
	r = button_rect(&t_clu_sel);
	mu_check(cls_at(r.x, r.y + r.height / 2) == PJ_CLASS_UI);
	mu_check(count_rgb(&f, &r, &ideals[MC_BRIGHT]) > 0);
	mu_check(count_rgb(&f, &r, &ideals[MC_BLACK]) > 0);
	/* The palette cells: red frame round the current colour, bright frames
	 * round the bundle, all UI. */
	r = button_rect(&pal_pal_sel);
	mu_check(count_rgb(&f, &r, &ideals[MC_RED]) > 0);
	mu_check(count_rgb(&f, &r, &ideals[MC_BRIGHT]) > 0);
	mu_check(ui_non_menu(&r) == 0);
	golden_frame_free(&f);
}

MU_TEST(colour_grid_presents_picture_colours_250_to_255)
{
	GoldenFrame f;
	Rectangle r;
	int i;

	mu_check(begin());
	mu_check(distinct_palette());
	vs.ccolor = 3;
	mu_check(open_menu(vb.screen, &grid_test_menu, NULL, NULL) >= 0);
	r = button_rect(&t_grid_sel);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (i = CURS_CCOLOR; i < COLORS; i++) {
		mu_check(count_rgb(&f, &r, &pal[i]) >= 4);
	}
	mu_check(cls_at(r.x, r.y) == PJ_CLASS_UI); /* grey frame */
	mu_check(ui_non_menu(&r) == 0);
	mu_check(pic_rgb_mismatches(&f, &r) == 0);
	golden_frame_free(&f);
}

MU_TEST(browse_thumbnails_are_pic_class)
{
	char path[512];
	Wndo* w;
	Rectangle act, r;
	GoldenFrame f;

	mu_check(begin());
	undo_fixture_draw_pattern(3);
	snprintf(path, sizeof(path), "%s/thumb.flc", undo_fixture_dir());
	mu_check(sv_fli(path) >= Success);
	mu_check(distinct_palette());
	mu_check(open_menu(vb.screen, &thumb_test_menu, NULL, NULL) >= 0);
	w = &thumb_test_menu.mw->w;
	memset(&act, 0, sizeof(act));
	mu_check(postage_stamp((Raster*)w, path, 4, 4, 66, 42, &act) >= Success);
	mu_check(act.width > 0 && act.height > 0);
	r.x = w->x + act.x;
	r.y = w->y + act.y;
	r.width = act.width;
	r.height = act.height;
	mu_check(wrong_class(r.x, r.y, r.width, r.height, PJ_CLASS_PIC) == 0);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	mu_check(pic_rgb_mismatches(&f, &r) == 0);
	golden_frame_free(&f);
	/* The menu round it is still UI. */
	mu_check(cls_at(w->x + 1, w->y + 1) == PJ_CLASS_UI);
	mu_check(cls_at(w->x + w->width - 2, w->y + w->height - 2) == PJ_CLASS_UI);
}

MU_TEST(zoom_window_picture_area_is_pic_class_and_its_title_ui_class)
{
	Wndo* pen = PENWNDO;
	Wndo* zw;
	Rectangle* box;
	Rectangle r;
	GoldenFrame f;
	int i, y, zx, zy, s;

	mu_check(begin());
	mu_check(distinct_palette());
	for (y = 0; y < pen->height; y++) {
		pj_set_hline(pen, (Pixel)(CURS_CCOLOR + (y / 2) % 6), 0, y, pen->width);
	}
	vs.zoom_open = 1;
	init_zoom();
	mu_check(vl.zoomwndo != NULL);
	if (vl.zoomwndo == NULL) {
		return;
	}
	zw = vl.zoomwndo;
	mu_check(zw->flags & WNDO_UICLASS);
	box = zoom_box_rect_for_test();
	mu_check(box->y > 0); /* bordered, with a title bar */
	r.x = zw->x + box->x;
	r.y = zw->y + box->y;
	r.width = box->width;
	r.height = box->height;
	mu_check(wrong_class(r.x, r.y, r.width, r.height, PJ_CLASS_PIC) == 0);
	/* Title bar and border are UI. */
	mu_check(wrong_class(zw->x, zw->y, zw->width, box->y, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(zw->x, zw->y, box->x, zw->height, PJ_CLASS_UI) == 0);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (i = 0; i < 6; i++) {
		mu_check(count_rgb(&f, &r, &pal[CURS_CCOLOR + i]) > 0);
	}
	mu_check(pic_rgb_mismatches(&f, &r) == 0);
	golden_frame_free(&f);

	/* The mirrors of picture writes: PIC, unless the caller opened a scope
	 * (a rubber band in the zoom window is drawn in a UI one). */
	s = vs.zoomscale;
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(zw, 9, box->x, box->y, 4 * s, 4 * s); /* make it UI first */
	pj_class_pop();
	vl.zrect.x = vl.zrect.y = 0;
	zx = r.x + s;
	zy = r.y + s;
	zoom_put_dot(NULL, 253, 1, 1);
	mu_check(idx_at(zx, zy) == 253);
	mu_check(wrong_class(zx, zy, s, s, PJ_CLASS_PIC) == 0);
	pj_class_push(PJ_CLASS_UI);
	zoom_put_dot(NULL, 251, 2, 1);
	pj_class_pop();
	mu_check(idx_at(zx + s, zy) == 251);
	mu_check(wrong_class(zx + s, zy, s, s, PJ_CLASS_UI) == 0);
	{
		Pixel seg[3] = {250, 252, 254};

		zoom_put_hseg(NULL, seg, 0, 2, 3);
		mu_check(wrong_class(r.x, r.y + 2 * s, 3 * s, s, PJ_CLASS_PIC) == 0);
		pj_class_push(PJ_CLASS_UI);
		zoom_put_vseg(NULL, seg, 0, 0, 2);
		pj_class_pop();
		mu_check(wrong_class(r.x, r.y, s, 2 * s, PJ_CLASS_UI) == 0);
	}
	/* Redrawn from the picture: PIC again, even under a caller's UI scope
	 * (the erase of a rubber band). */
	pj_class_push(PJ_CLASS_UI);
	rect_zoom_it(0, 0, 4, 4);
	pj_class_pop();
	mu_check(wrong_class(r.x, r.y, 4 * s, 4 * s, PJ_CLASS_PIC) == 0);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	close_zwinmenu();
}

MU_TEST(class_push_default_keeps_a_callers_scope)
{
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	pj_class_push_default(PJ_CLASS_UI);
	mu_check(pj_class_current() == PJ_CLASS_UI);
	pj_class_pop();
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	pj_class_push(PJ_CLASS_UI);
	pj_class_push_default(PJ_CLASS_PIC);
	mu_check(pj_class_current() == PJ_CLASS_UI);
	pj_class_push(PJ_CLASS_PIC); /* an explicit push still wins */
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	pj_class_pop();
	pj_class_pop();
	mu_check(pj_class_current() == PJ_CLASS_UI);
	pj_class_pop();
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/*--------------------------------------------------------------*/
/* Menu colours over the picture.                               */
/*--------------------------------------------------------------*/

/* Scripted input, in pencel coordinates.  Each step is fed by one call of
 * the input driver; its probe (when not NULL) runs first, so it sees the
 * screen as the previous steps left it. */
typedef struct {
	SHORT x, y;
	LONG buttons;
	void (*probe)(void);
} Input_step;

static const Input_step *script, *script_end;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver script_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static Mouset saved_mset;
static procmouse_func saved_procmouse;
static bool driver_installed;

static Errcode script_input(Idriver* idr)
{
	if (script < script_end) {
		const Input_step* s = script++;

		if (s->probe != NULL) {
			s->probe();
		}
		idr->pos[0] = PENWNDO->x + s->x;
		idr->pos[1] = PENWNDO->y + s->y;
		idr->buttons = s->buttons;
	}
	return Success;
}

static Idr_library script_lib = {NULL, NULL, script_input, NULL};

/* Replace the input driver with one that plays steps, starting held at
 * x,y with no buttons, mouse coordinates relative to the pencel. */
static void install_driver(SHORT x, SHORT y, const Input_step* steps, int count)
{
	int i;

	memset(&script_drv, 0, sizeof(script_drv));
	script_drv.lib = &script_lib;
	script_drv.channel_count = 2;
	script_drv.does_keys = 1;
	script_drv.pos = drv_pos;
	script_drv.min = drv_min;
	script_drv.max = drv_max;
	script_drv.clipmax = drv_clipmax;
	script_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	drv_pos[0] = PENWNDO->x + x;
	drv_pos[1] = PENWNDO->y + y;
	saved_drv = icb.idriver;
	saved_mset = icb.mset;
	saved_procmouse = icb.procmouse;
	icb.idriver = &script_drv;
	icb.procmouse = NULL;
	icb.mset.oset.x = PENWNDO->x;
	icb.mset.oset.y = PENWNDO->y;
	driver_installed = true;
	script = NULL;
	script_end = NULL;
	check_input(ANY_INPUT);
	script = steps;
	script_end = steps + count;
}

static void remove_driver(void)
{
	int i;

	if (!driver_installed) {
		return;
	}
	icb.idriver = saved_drv;
	icb.mset = saved_mset;
	icb.procmouse = saved_procmouse;
	for (i = 0; i < 2; i++) {
		icb.p[i] = saved_p[i];
		icb.q[i] = saved_q[i];
	}
	driver_installed = false;
}

/* Picture stripes 248-255 over the whole pencel, so a menu colour index
 * is also a picture colour under the band. */
static void stripe_pencel(void)
{
	Wndo* pen = PENWNDO;
	int y;

	for (y = 0; y < pen->height; y++) {
		pj_set_hline(pen, (Pixel)(248 + (y & 7)), 0, y, pen->width);
	}
	save_undo();
}

/* Screen pixels of the pencel-relative row segment that are UI class
 * with a menu-colour index. */
static long ui_menu_in(int x, int y, int w, int h)
{
	long n = 0;
	int i, j;

	x += PENWNDO->x;
	y += PENWNDO->y;
	for (j = y; j < y + h; j++) {
		for (i = x; i < x + w; i++) {
			if (cls_at(i, j) == PJ_CLASS_UI && is_menu_index(idx_at(i, j))) {
				n++;
			}
		}
	}
	return n;
}

static long probe_ui;      /* ui_menu_in of the band's edges at the probe */
static long probe_white;   /* presented menu-white pixels on the band */
static long probe_bad;     /* UI pixels with a picture index at the probe */
static int probe_runs;

/* Rubber box from (5,5) to (40,30): its top and left edges. */
static void probe_box(void)
{
	Rectangle top;
	GoldenFrame f;

	probe_runs++;
	probe_ui = ui_menu_in(5, 5, 30, 1) + ui_menu_in(5, 5, 1, 20);
	top.x = PENWNDO->x + 5;
	top.y = PENWNDO->y + 5;
	top.width = 30;
	top.height = 1;
	probe_bad = ui_non_menu(&top);
	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) == 0) {
		probe_white = count_rgb(&f, &top, &vb.screen->mc_ideals[MC_WHITE]);
		golden_frame_free(&f);
	}
}

static const Input_step box_steps[] = {
	{40, 30, 0, NULL},     {40, 30, 0, NULL},     {40, 30, 0, NULL},
	{40, 30, 0, probe_box}, {40, 30, MBPEN, NULL},
};

static void reset_probe(void)
{
	probe_ui = probe_white = probe_bad = 0;
	probe_runs = 0;
}

MU_TEST(rubber_band_is_visible_over_a_palette_with_no_light_colours)
{
	Rectangle r;
	Errcode err;

	mu_check(begin());
	black_palette();
	pj_set_rast(PENWNDO, 0);
	save_undo();
	reset_probe();
	install_driver(5, 5, box_steps, (int)(sizeof(box_steps) / sizeof(box_steps[0])));
	err = get_rub_rect(&r);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(probe_bad == 0);
	/* Black picture, black palette: menu white can only come from the
	 * UI table. */
	mu_check(probe_white > 0);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

MU_TEST(rubber_band_erase_restores_pic_class_and_index)
{
	static const Input_step abort_steps[] = {
		{40, 30, 0, NULL},     {40, 30, 0, NULL},       {40, 30, 0, NULL},
		{40, 30, 0, probe_box}, {40, 30, MBRIGHT, NULL},
	};
	Rectangle r;
	Snap before;
	Errcode err;

	mu_check(begin());
	stripe_pencel();
	snap_take(&before);
	reset_probe();
	install_driver(5, 5, box_steps, (int)(sizeof(box_steps) / sizeof(box_steps[0])));
	err = get_rub_rect(&r);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(snap_diff(&before, NULL) == 0);

	/* Aborted, and a solid band in the current colour: PIC. */
	reset_probe();
	install_driver(5, 5, abort_steps, (int)(sizeof(abort_steps) / sizeof(abort_steps[0])));
	err = get_rub_rect(&r);
	remove_driver();
	mu_check(err == Err_abort);
	mu_check(probe_ui > 0);
	mu_check(snap_diff(&before, NULL) == 0);

	vs.ccolor = 7;
	reset_probe();
	install_driver(5, 5, box_steps, (int)(sizeof(box_steps) / sizeof(box_steps[0])));
	err = get_srub_rect(&r);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_ui == 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

MU_TEST(marquee_in_zoom_window_is_ui_class_over_pic_pixels)
{
	Wndo* zw;
	Rectangle* box;
	Rectangle band;
	Marqihdr mh;
	int s, x, zx, zy;
	long zoom_ui = 0, zoom_pic = 0;

	mu_check(begin());
	mu_check(distinct_palette());
	stripe_pencel();
	vs.zoom_open = 1;
	init_zoom();
	mu_check(vl.zoomwndo != NULL);
	if (vl.zoomwndo == NULL) {
		return;
	}
	zw = vl.zoomwndo;
	box = zoom_box_rect_for_test();
	s = vs.zoomscale;
	vl.zrect.x = vl.zrect.y = 0;
	zoom_it();
	zx = zw->x + box->x;
	zy = zw->y + box->y;
	mu_check(wrong_class(zx, zy, 8 * s, 8 * s, PJ_CLASS_PIC) == 0);

	/* A marquee drawn into both windows (the checks below see it in each). */
	vinit_marqihdr(&mh, 1, 1);
	band.x = 1;
	band.y = 2;
	band.width = 6;
	band.height = 4;
	marqi_rect(&mh, &band);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	for (x = 1; x < 7; x++) {
		if (cls_at(zx + x * s, zy + 2 * s) == PJ_CLASS_UI && is_menu_index(idx_at(zx + x * s, zy + 2 * s))) {
			zoom_ui++;
		}
	}
	mu_check(zoom_ui == 6);
	mu_check(ui_menu_in(1, 2, 6, 1) == 6);
	/* Off the band the zoom window is still picture. */
	mu_check(wrong_class(zx, zy, 8 * s, 2 * s, PJ_CLASS_PIC) == 0);

	/* Erased from the undo buffer: PIC in both windows again. */
	cline_frame(band.x, band.y, band.x + band.width - 1, band.y + band.height - 1, undo_marqidot,
				&mh);
	mu_check(ui_menu_in(band.x, band.y, band.width, band.height) == 0);
	mu_check(wrong_class(zx, zy, 8 * s, 8 * s, PJ_CLASS_PIC) == 0);

	/* A marquee in the current colour stays PIC. */
	vs.ccolor = 9;
	vinit_marqihdr(&mh, 0, 1);
	marqi_rect(&mh, &band);
	for (x = 1; x < 7; x++) {
		if (cls_at(zx + x * s, zy + 2 * s) == PJ_CLASS_PIC && idx_at(zx + x * s, zy + 2 * s) == 9) {
			zoom_pic++;
		}
	}
	mu_check(zoom_pic == 6);
	mu_check(ui_menu_in(band.x, band.y, band.width, band.height) == 0);
	close_zwinmenu();
}

/* The point marks of rub_poly_points are drawn UI into the pencel and
 * reach the zoom window only through rect_zoom_it, a copy of the pencel:
 * the copy carries the pencel's classes, so the marks are UI there too
 * and the picture round them PIC. */
MU_TEST(poly_point_marks_in_zoom_window_are_ui_class)
{
	Wndo* pen = PENWNDO;
	Wndo* zw;
	Rectangle* box;
	LLpoint pts[2];
	Poly poly;
	int s, i, x, y, zx, zy;
	long ui = 0, mismatched = 0;

	mu_check(begin());
	mu_check(distinct_palette());
	stripe_pencel();
	vs.zoom_open = 1;
	init_zoom();
	mu_check(vl.zoomwndo != NULL);
	if (vl.zoomwndo == NULL) {
		return;
	}
	zw = vl.zoomwndo;
	box = zoom_box_rect_for_test();
	s = vs.zoomscale;
	vl.zrect.x = vl.zrect.y = 0;
	zoom_it();
	zx = zw->x + box->x;
	zy = zw->y + box->y;
	mu_check(box->width >= 16 * s && box->height >= 10 * s);

	pts[0].x = 4;
	pts[0].y = 4;
	pts[1].x = 11;
	pts[1].y = 6;
	pts[0].z = pts[1].z = 0;
	pts[0].next = &pts[1];
	pts[1].next = &pts[0];
	poly.pt_count = 2;
	poly.clipped_list = pts;
	poly.reserved = poly.polymagic = 0;
	rub_poly_points(&poly, false, 9, 9, 253, 251);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	/* The marks sit on the pencel outside the zoom window. */
	mu_check(pen->x + 16 <= zw->x || pen->y + 10 <= zw->y || zw->x + zw->width <= pen->x);
	for (i = 0; i < 2; i++) {
		for (y = pts[i].y - 2; y <= pts[i].y + 2; y++) {
			for (x = pts[i].x - 2; x <= pts[i].x + 2; x++) {
				UBYTE c = cls_at(pen->x + x, pen->y + y);

				if (c == PJ_CLASS_UI) {
					ui++;
				}
				if (wrong_class(zx + x * s, zy + y * s, s, s, c) != 0 ||
					idx_at(zx + x * s, zy + y * s) != idx_at(pen->x + x, pen->y + y)) {
					mismatched++;
				}
			}
		}
	}
	mu_check(ui > 0);
	mu_check(mismatched == 0);
	/* The stripes off the marks are picture in the zoom window. */
	mu_check(wrong_class(zx, zy, 16 * s, 2 * s, PJ_CLASS_PIC) == 0);

	/* Undrawn from the undo buffer: PIC in both windows again. */
	for (i = 0; i < 2; i++) {
		zoom_undo_rect(pts[i].x - 2, pts[i].y - 2, 5, 5);
	}
	mu_check(wrong_class(zx, zy, 16 * s, 10 * s, PJ_CLASS_PIC) == 0);
	mu_check(wrong_class(pen->x, pen->y, 16, 10, PJ_CLASS_PIC) == 0);
	close_zwinmenu();
}

/* The interactive rubber lines of the sites that draw in menu colours over
 * the picture, driven by scripted input: while they show, the screen holds
 * UI pixels and every one is a menu colour; when they end, the picture is
 * back as it was, index and class. */
/* Screen pixels in area (the whole screen when NULL) and outside skip
 * (when not NULL) that are UI class, and among them those whose index is
 * not a menu colour. */
static void screen_ui(const Rectangle* area, const Rectangle* skip, long* ui, long* bad)
{
	Raster* r = scr();
	int x, y;

	*ui = *bad = 0;
	for (y = 0; y < r->height; y++) {
		for (x = 0; x < r->width; x++) {
			if ((area != NULL && !in_rect(x, y, area)) || (skip != NULL && in_rect(x, y, skip)) ||
				cls_at(x, y) != PJ_CLASS_UI) {
				continue;
			}
			(*ui)++;
			if (!is_menu_index(idx_at(x, y))) {
				(*bad)++;
			}
		}
	}
}

static const Rectangle* probe_area; /* NULL: the whole screen */
static Rectangle pencel_area;

/* The pencel's screen rectangle: the rubber lines' own pixels, not the
 * top-text window with their coordinates. */
static const Rectangle* pencel_rect(void)
{
	pencel_area.x = PENWNDO->x;
	pencel_area.y = PENWNDO->y;
	pencel_area.width = PENWNDO->width;
	pencel_area.height = PENWNDO->height;
	return &pencel_area;
}

static void probe_screen(void)
{
	probe_runs++;
	screen_ui(probe_area, NULL, &probe_ui, &probe_bad);
}

static const Input_step rub_steps[] = {
	{40, 30, 0, NULL},        {40, 30, 0, NULL},      {40, 30, 0, NULL},
	{40, 30, 0, probe_screen}, {40, 30, MBPEN, NULL},
};

static void begin_rub(Snap* before, SHORT x, SHORT y)
{
	stripe_pencel();
	snap_take(before);
	reset_probe();
	probe_area = pencel_rect();
	install_driver(x, y, rub_steps, (int)(sizeof(rub_steps) / sizeof(rub_steps[0])));
}

/* celpull.c qmirror_cel */
MU_TEST(mirror_axis_rubber_line_is_ui_class_and_erases_clean)
{
	Short_xy ends[2];
	Snap before;
	Errcode err;

	mu_check(begin());
	begin_rub(&before, 5, 5);
	err = get_rub_axis(ends, swhite, sblack, PJ_CLASS_UI);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(probe_bad == 0);
	/* The axis runs to the window's edges; this fixture's pencel is smaller
	 * than the screen, so only the pencel is compared. */
	mu_check(snap_diff_in(&before, pencel_rect(), NULL) == 0);
	snap_free(&before);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/* polyrub.c rub_sz_polys */
MU_TEST(size_polys_rubber_circle_is_ui_class_and_erases_clean)
{
	Short_xy cent;
	SHORT diam;
	Snap before;
	Errcode err;

	mu_check(begin());
	begin_rub(&before, 30, 24); /* a circle inside the pencel */
	err = get_rub_circle(&cent, &diam, vb.screen->SWHITE, PJ_CLASS_UI);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(probe_bad == 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/* This fixture's pencel is smaller than the screen.  A rubber line to the
 * window's edges and a rubber circle bigger than the pencel reach past it:
 * they draw inside the pencel only, so the whole screen is as it was when
 * they end (they left marquee dots around the pencel). */
MU_TEST(rubber_axis_past_a_small_pencel_leaves_the_screen_as_it_was)
{
	Short_xy ends[2];
	Snap before;
	Errcode err;

	mu_check(begin());
	begin_rub(&before, 5, 5);
	err = get_rub_axis(ends, swhite, sblack, PJ_CLASS_UI);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
}

MU_TEST(rubber_circle_bigger_than_the_pencel_leaves_the_screen_as_it_was)
{
	Short_xy cent;
	SHORT diam;
	Snap before;
	Errcode err;

	mu_check(begin());
	begin_rub(&before, 5, 5); /* radius about 43: past every edge */
	err = get_rub_circle(&cent, &diam, vb.screen->SWHITE, PJ_CLASS_UI);
	remove_driver();
	mu_check(err >= Success);
	mu_check(diam / 2 > UNDO_FIXTURE_HEIGHT / 2);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
}

/* tween.c tti_link */
MU_TEST(tween_link_rubber_vertex_is_ui_class_and_erases_clean)
{
	Short_xy p0, p1;
	Snap before;
	Errcode err;

	mu_check(begin());
	begin_rub(&before, 5, 5);
	p0.x = 5;
	p0.y = 5;
	err = rubba_vertex(&p0, &p1, &p0, NULL, vb.screen->SBRIGHT, PJ_CLASS_UI);
	remove_driver();
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(probe_bad == 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/* flicel.c lasso_cel: the outline drawn while the pen is down. */
MU_TEST(lasso_rubber_shape_is_ui_class_and_erases_clean)
{
	static const Input_step lasso_steps[] = {
		{5, 5, MBPEN, NULL},   {20, 10, MBPEN, NULL},        {40, 30, MBPEN, NULL},
		{10, 30, MBPEN, NULL}, {10, 30, MBPEN, probe_screen}, {10, 30, 0, NULL},
	};
	Poly shape;
	Snap before;
	Errcode err;

	mu_check(begin());
	stripe_pencel();
	snap_take(&before);
	reset_probe();
	probe_area = pencel_rect();
	clear_struct(&shape);
	install_driver(5, 5, lasso_steps, (int)(sizeof(lasso_steps) / sizeof(lasso_steps[0])));
	err = get_rub_shape(&shape, swhite, sblack, PJ_CLASS_UI);
	remove_driver();
	mu_check(err >= Success);
	mu_check(shape.pt_count >= 3);
	free_polypoints(&shape);
	mu_check(probe_runs == 1);
	mu_check(probe_ui > 0);
	mu_check(probe_bad == 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/* wndo.c marqmove_wndo: the box that follows the mouse while a window is
 * moved (pocouser.c's drag box is drawn the same way). */
MU_TEST(window_move_box_is_ui_class_and_the_window_lands_ui)
{
	Rectangle was, now;
	Snap before;
	long ui, bad;
	bool moved;

	mu_check(begin());
	stripe_pencel();
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	was = rect_of(&menu_a);
	snap_take(&before);
	reset_probe();
	probe_area = NULL;
	install_driver(5, 5, rub_steps, (int)(sizeof(rub_steps) / sizeof(rub_steps[0])));
	moved = marqmove_wndo(&menu_a.mw->w, NULL);
	remove_driver();
	mu_check(moved);
	mu_check(probe_runs == 1);
	/* The window is hidden while its box moves: the box is the only UI. */
	mu_check(probe_ui > 0);
	mu_check(probe_bad == 0);
	now = rect_of(&menu_a);
	mu_check(now.x != was.x || now.y != was.y);
	mu_check(menu_class_errors(&menu_a) == 0);
	screen_ui(NULL, &now, &ui, &bad);
	mu_check(ui == 0);
	snap_free(&before);
	close_menu(&menu_a);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/* pull.c: a pull-down is drawn straight on the screen in a UI scope over a
 * tagged save-under; closing it gives back the classes under it. */
static Rectangle pull_drop;
static long pull_drop_wrong;
static long pull_drop_pic_under;

static void probe_pull(void)
{
	probe_runs++;
	pull_drop_wrong = wrong_class(pull_drop.x, pull_drop.y, pull_drop.width, pull_drop.height,
								  PJ_CLASS_UI);
	screen_ui(&pull_drop, NULL, &probe_ui, &probe_bad);
}

MU_TEST(pull_down_is_ui_class_and_restores_the_classes_under_it)
{
	Input_step steps[6];
	Pull *bar, *drop, *leaf;
	Snap before;
	int bx, by, lx, ly, ox, oy, i, ret;
	Errcode err;

	mu_check(begin());
	draw_picture();
	err = load_soft_pull(&test_pull, 0, "home", 0, NULL, NULL);
	mu_check(err >= Success);
	if (err < Success) {
		return;
	}
	scale_pull(&test_pull, 0);
	mu_check(open_menu(vb.screen, &test_pull, NULL, NULL) >= 0);
	bar = test_pull.mbs;
	drop = bar->children;
	mu_check(drop != NULL && drop->children != NULL);
	if (drop == NULL || drop->children == NULL) {
		return;
	}
	leaf = drop->children;
	bx = test_pull.x + bar->x + bar->width / 2;
	by = test_pull.y + bar->y + bar->height / 2;
	pull_drop.x = test_pull.x + bar->x + drop->x;
	pull_drop.y = test_pull.y + bar->y + drop->y;
	pull_drop.width = drop->width;
	pull_drop.height = drop->height;
	lx = pull_drop.x + leaf->x + leaf->width / 2;
	ly = pull_drop.y + leaf->y + leaf->height / 2;
	/* The picture under the drop: PIC stripes and a UI band. */
	pull_drop_pic_under = wrong_class(pull_drop.x, pull_drop.y, pull_drop.width,
									  pull_drop.height, PJ_CLASS_UI);
	mu_check(pull_drop_pic_under > 0);
	snap_take(&before);

	/* Screen coordinates: the driver adds the pencel's offset, and the
	 * pull reads the mouse with none, from the position it starts at. */
	ox = PENWNDO->x;
	oy = PENWNDO->y;
	for (i = 0; i < 6; i++) {
		steps[i].buttons = 0;
		steps[i].probe = NULL;
	}
	steps[0].x = steps[1].x = (SHORT)(bx - ox);
	steps[0].y = steps[1].y = (SHORT)(by - oy);
	steps[2].x = steps[3].x = (SHORT)(lx - ox);
	steps[2].y = steps[3].y = (SHORT)(ly - oy);
	steps[3].probe = probe_pull;
	/* Off the drop and the bar: the pull closes. */
	steps[4].x = steps[5].x = (SHORT)(scr()->width - 2 - ox);
	steps[4].y = steps[5].y = (SHORT)(scr()->height - 2 - oy);
	reset_probe();
	probe_area = NULL;
	install_driver(steps[0].x, steps[0].y, steps, 6);
	icb.mset.oset.x = icb.mset.oset.y = 0;
	icb.mx = (SHORT)bx;
	icb.my = (SHORT)by;
	ret = menu_dopull(&test_pull);
	remove_driver();
	mu_check(ret == Err_not_found);
	mu_check(probe_runs == 1);
	mu_check(pull_drop_wrong == 0); /* the drop and its highlight are UI */
	mu_check(probe_ui > 0);         /* the highlighted bar title */
	mu_check(probe_bad == 0);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/* The coordinates box a rubber line shows across the top of the screen
 * (ttextf): menu black text on menu white, all UI.  gftext once took its
 * background colour as a variadic argument the callee read as a fixed one,
 * which on arm64 gave a garbage background. */
static Rectangle top_box;
static long top_box_wrong;  /* not UI, or not menu white or black */
static long top_box_white;

static void probe_top_text(void)
{
	int x, y;

	probe_runs++;
	top_box_wrong = top_box_white = 0;
	for (y = top_box.y; y < top_box.y + top_box.height; y++) {
		for (x = top_box.x; x < top_box.x + top_box.width; x++) {
			UBYTE ix = idx_at(x, y);

			if (cls_at(x, y) != PJ_CLASS_UI ||
				(ix != vb.screen->SWHITE && ix != vb.screen->SBLACK)) {
				top_box_wrong++;
			} else if (ix == vb.screen->SWHITE) {
				top_box_white++;
			}
		}
	}
}

MU_TEST(top_text_coordinates_box_is_menu_white_and_black)
{
	static const Input_step steps[] = {
		{40, 30, 0, NULL},          {40, 30, 0, NULL},     {40, 30, 0, NULL},
		{40, 30, 0, probe_top_text}, {40, 30, MBPEN, NULL},
	};
	Vfont* f;
	Short_xy ends[2];
	BYTE odcoor = vs.dcoor;
	Errcode err;

	mu_check(begin());
	stripe_pencel();
	f = vb.screen->mufont;
	top_box.x = 0;
	top_box.y = 0;
	top_box.width = 54 * widest_char(f);
	if (top_box.width > scr()->width) {
		top_box.width = scr()->width;
	}
	top_box.height = font_cel_height(f);
	vs.dcoor = 1;
	reset_probe();
	install_driver(5, 5, steps, (int)(sizeof(steps) / sizeof(steps[0])));
	err = get_rub_axis(ends, swhite, sblack, PJ_CLASS_UI);
	remove_driver();
	vs.dcoor = odcoor;
	mu_check(err >= Success);
	mu_check(probe_runs == 1);
	mu_check(top_box_white > 0);
	mu_check(top_box_wrong == 0);
}

/* zoom_it, the full redraw of the zoom window, copies the pencel's UI
 * pixels in UI class too: a mark drawn UI into the pencel is still UI in
 * the zoom window after the redraw, and the picture round it PIC. */
MU_TEST(full_zoom_redraw_keeps_pencel_ui_marks)
{
	Wndo* pen = PENWNDO;
	Wndo* zw;
	Rectangle* box;
	int s, x, y, zx, zy;
	long ui = 0, mismatched = 0;

	mu_check(begin());
	mu_check(distinct_palette());
	stripe_pencel();
	vs.zoom_open = 1;
	init_zoom();
	mu_check(vl.zoomwndo != NULL);
	if (vl.zoomwndo == NULL) {
		return;
	}
	zw = vl.zoomwndo;
	box = zoom_box_rect_for_test();
	s = vs.zoomscale;
	vl.zrect.x = vl.zrect.y = 0;
	zx = zw->x + box->x;
	zy = zw->y + box->y;
	mu_check(box->width >= 16 * s && box->height >= 10 * s);
	/* A UI mark in the pencel only, as rub_wpoints draws before its
	 * mirror. */
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(pen, 253, 3, 2, 5, 3);
	pj_class_pop();
	zoom_it();
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	for (y = 0; y < 10; y++) {
		for (x = 0; x < 16; x++) {
			UBYTE c = cls_at(pen->x + x, pen->y + y);

			if (c == PJ_CLASS_UI) {
				ui++;
			}
			if (wrong_class(zx + x * s, zy + y * s, s, s, c) != 0 ||
				idx_at(zx + x * s, zy + y * s) != idx_at(pen->x + x, pen->y + y)) {
				mismatched++;
			}
		}
	}
	mu_check(ui == 15);
	mu_check(mismatched == 0);
	close_zwinmenu();
}

static int make_test_cel(int w, int h, Pixel color)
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

MU_TEST(cel_outline_is_ui_class_and_erases_clean)
{
	Snap before;
	Pixel* save;
	Short_xy* p;
	int x0, y0, x1, y1, i;

	mu_check(begin());
	stripe_pencel();
	mu_check(make_test_cel(20, 16, 40));
	if (thecel == NULL) {
		return;
	}
	p = thecel->xf.bpoly;
	x0 = x1 = p[0].x;
	y0 = y1 = p[0].y;
	for (i = 1; i < 4; i++) {
		x0 = p[i].x < x0 ? p[i].x : x0;
		x1 = p[i].x > x1 ? p[i].x : x1;
		y0 = p[i].y < y0 ? p[i].y : y0;
		y1 = p[i].y > y1 ? p[i].y : y1;
	}
	mu_check(x1 - x0 == 19 && y1 - y0 == 15);
	snap_take(&before);
	save = malloc((size_t)(PENWNDO->width * PENWNDO->height + 4) * sizeof(Pixel));
	mu_check(save != NULL);

	/* With a save buffer (moving the cel). */
	marqi_flicel(thecel, 0, save);
	mu_check(ui_menu_in(x0, y0, x1 - x0 + 1, 1) == x1 - x0 + 1);
	mu_check(ui_menu_in(x0, y0, 1, y1 - y0 + 1) == y1 - y0 + 1);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	undo_flicel_marqi(thecel, save);
	mu_check(snap_diff(&before, NULL) == 0);

	/* Without one: erased from the undo buffer. */
	marqi_flicel(thecel, 0, NULL);
	mu_check(ui_menu_in(x0, y1, x1 - x0 + 1, 1) == x1 - x0 + 1);
	undo_flicel_marqi(thecel, NULL);
	mu_check(snap_diff(&before, NULL) == 0);
	free(save);
	snap_free(&before);
	free_the_cel();
}

MU_TEST(flic_border_is_ui_class)
{
	Wndo* pen = PENWNDO;
	int x0, y0, w, h;
	long n = 0;
	int x;

	mu_check(begin());
	mu_check(pen != &vb.screen->wndo);
	mu_check(pen->x > 0 && pen->y > 0);
	x0 = pen->x - 1;
	y0 = pen->y - 1;
	w = pen->width + 2;
	h = pen->height + 2;
	draw_flibord();
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	mu_check(wrong_class(x0, y0, w, 1, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(x0, y0 + h - 1, w, 1, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(x0, y0, 1, h, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(x0 + w - 1, y0, 1, h, PJ_CLASS_UI) == 0);
	for (x = x0; x < x0 + w; x++) {
		n += idx_at(x, y0) == vb.screen->SGREY;
	}
	mu_check(n == w);
	/* Inside it, the picture. */
	mu_check(wrong_class(pen->x, pen->y, pen->width, pen->height, PJ_CLASS_PIC) == 0);
	/* Erased to the backdrop colour 0, a picture pixel. */
	erase_flibord();
	mu_check(wrong_class(x0, y0, w, 1, PJ_CLASS_PIC) == 0);
	mu_check(wrong_class(x0, y0, 1, h, PJ_CLASS_PIC) == 0);
	mu_check(idx_at(x0, y0) == 0);
}

static long cut_row_ui, cut_col_ui;

/* Cut cursor at (20,15): the whole row and column of the pencel. */
static void probe_cut(void)
{
	probe_runs++;
	cut_row_ui = ui_menu_in(0, 15, PENWNDO->width, 1);
	cut_col_ui = ui_menu_in(20, 0, 1, PENWNDO->height);
}

MU_TEST(cut_cursor_lines_are_ui_class_and_erase_clean)
{
	static const Input_step cut_steps[] = {
		{20, 15, 0, NULL},     {20, 15, 0, NULL},       {20, 15, 0, NULL},
		{20, 15, 0, probe_cut}, {20, 15, MBRIGHT, NULL},
	};
	Snap before;
	Errcode err;

	mu_check(begin());
	stripe_pencel();
	snap_take(&before);
	reset_probe();
	cut_row_ui = cut_col_ui = 0;
	install_driver(20, 15, cut_steps, (int)(sizeof(cut_steps) / sizeof(cut_steps[0])));
	err = marqi_cut_xy();
	remove_driver();
	mu_check(err == Err_abort);
	mu_check(probe_runs == 1);
	mu_check(cut_row_ui == PENWNDO->width);
	mu_check(cut_col_ui == PENWNDO->height);
	mu_check(snap_diff(&before, NULL) == 0);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	snap_free(&before);
}

static long mask_ui_grey, mask_pic;
static Rgb3 mask_probe_252;

/* Mask of the left half of the pencel. */
static void probe_mask(void)
{
	probe_runs++;
	mask_ui_grey = 0;
	mask_pic = 0;
	{
		int x, y;

		for (y = 0; y < PENWNDO->height; y++) {
			for (x = 0; x < PENWNDO->width / 2; x++) {
				int sx = PENWNDO->x + x, sy = PENWNDO->y + y;

				if (cls_at(sx, sy) == PJ_CLASS_UI && idx_at(sx, sy) == vb.screen->SGREY) {
					mask_ui_grey++;
				}
			}
			for (x = PENWNDO->width / 2; x < PENWNDO->width; x++) {
				mask_pic += cls_at(PENWNDO->x + x, PENWNDO->y + y) == PJ_CLASS_PIC;
			}
		}
	}
	mask_probe_252 = vb.pencel->cmap->ctab[252];
}

MU_TEST(mask_display_does_not_modify_the_picture_cmap)
{
	static const Input_step mask_steps[] = {
		{1, 1, 0, NULL}, {1, 1, 0, probe_mask}, {1, 1, MBRIGHT, NULL},
	};
	Rgb3 before[COLORS];
	Snap pic;

	mu_check(begin());
	mu_check(distinct_palette());
	pj_set_rast(PENWNDO, 0);
	pj_set_rect(PENWNDO, 5, 0, 0, PENWNDO->width / 2, PENWNDO->height);
	save_undo();
	mu_check(mask_grab_picture());
	pj_set_rast(PENWNDO, 0);
	save_undo();
	memcpy(before, vb.pencel->cmap->ctab, sizeof(before));
	snap_take(&pic);
	reset_probe();
	install_driver(1, 1, mask_steps, (int)(sizeof(mask_steps) / sizeof(mask_steps[0])));
	qshow_mask();
	remove_driver();
	mu_check(probe_runs == 1);
	mu_check(mask_ui_grey == (long)(PENWNDO->width / 2) * PENWNDO->height);
	mu_check(mask_pic == (long)(PENWNDO->width - PENWNDO->width / 2) * PENWNDO->height);
	mu_check(memcmp(&mask_probe_252, &before[252], sizeof(Rgb3)) == 0);
	mu_check(memcmp(before, vb.pencel->cmap->ctab, sizeof(before)) == 0);
	mu_check(snap_diff(&pic, NULL) == 0);
	snap_free(&pic);
	free_the_mask();
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

MU_TEST(brush_cursor_image_is_ui_class_and_its_dot_pic)
{
	Rastcursor* rc = &pen_cursor;
	Snap before;
	int cx, cy, x, y;
	long ui = 0, bad = 0;
	Cursorcel* cel;

	mu_check(begin());
	stripe_pencel();
	if (rc->cel == NULL) {
		mu_check(init_cursors() >= Success);
	}
	mu_check(rc->cel != NULL);
	if (rc->cel == NULL) {
		return;
	}
	cel = rc->cel;
	vs.use_brush = 0;
	vs.ccolor = 9;
	vl.hide_brush = 0;
	vs.zoom_open = 0;
	cx = PENWNDO->x + 30;
	cy = PENWNDO->y + 20;
	icb.cx = (SHORT)cx;
	icb.cy = (SHORT)cy;
	snap_take(&before);
	rc->hdr.showit(&rc->hdr);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	for (y = 0; y < cel->height; y++) {
		for (x = 0; x < cel->width; x++) {
			int sx = cx - cel->x + x, sy = cy - cel->y + y;

			if (pj_get_dot((Raster*)cel, x, y) == 0) {
				continue;
			}
			if (pj_get_dot((Raster*)cel, x, y) == CURS_CCOLOR) {
				continue;
			}
			if (cls_at(sx, sy) == PJ_CLASS_UI && is_menu_index(idx_at(sx, sy))) {
				ui++;
			} else {
				bad++;
			}
		}
	}
	mu_check(ui > 0);
	mu_check(bad == 0);
	rc->hdr.hideit(&rc->hdr);
	mu_check(snap_diff(&before, NULL) == 0);
	snap_free(&before);
}

MU_TEST(slat_mask_preview_is_ui_class)
{
	bool vertical = true;

	mu_check(begin());
	stripe_pencel();
	mu_check(draw_slatmask(&vertical, 4) >= Success);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	/* Every pixel of the visible pencel rows is grey or white, UI. */
	mu_check(ui_menu_in(0, 0, 10, 4) == 40);
	zoom_unundo();
	mu_check(ui_menu_in(0, 0, 10, 4) == 0);
}

/* composmu.c set_boxil_size: the Boxilate size preview, a checkerboard
 * of menu grey and white zoomed into the pencel, is menu colours over the
 * picture. */
MU_TEST(boxil_size_preview_is_ui_class_in_menu_colours)
{
	Wndo* pen = PENWNDO;
	Rcel* zdots = NULL;
	int x, y;

	mu_check(begin());
	black_palette();
	stripe_pencel();
	mu_check(alloc_pencel(&zdots) >= Success);
	if (zdots == NULL) {
		return;
	}
	for (y = 0; y < zdots->height; y++) {
		for (x = 0; x < zdots->width; x++) {
			pj_put_dot(zdots, ((x + y) & 1) ? swhite : sgrey, x, y);
		}
	}
	draw_boxil_preview((Raster*)zdots, 4, 4);
	pj_rcel_free(zdots);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	mu_check(ui_menu_in(0, 0, pen->width, pen->height) == (long)pen->width * pen->height);
	zoom_unundo();
	mu_check(ui_menu_in(0, 0, pen->width, pen->height) == 0);
}

/*--------------------------------------------------------------*/
/* The standard cursor sprite.                                  */
/*--------------------------------------------------------------*/

/* A test cursor: index 0 transparent, 250 the current colour, 251-255 the
 * five menu colours.  Hot spot at (3,2). */
enum { TC_W = 7, TC_H = 5, TC_HOTX = 3, TC_HOTY = 2 };

#define T0 0
#define TC CURS_CCOLOR
#define T1 (CURS_MC0 + MC_BLACK)
#define T2 (CURS_MC0 + MC_GREY)
#define T3 (CURS_MC0 + MC_WHITE)
#define T4 (CURS_MC0 + MC_BRIGHT)
#define T5 (CURS_MC0 + MC_RED)
static UBYTE tcurs_pixels[TC_W * TC_H] = {
	T3, T3, T0, T4, T0, T3, T3, /* */
	T3, TC, TC, T4, TC, TC, T3, /* */
	T0, T4, T4, T5, T4, T4, T0, /* */
	T3, TC, TC, T4, TC, TC, T3, /* */
	T3, T3, T2, T1, T2, T3, T3, /* */
};
#undef T0
#undef TC
#undef T1
#undef T2
#undef T3
#undef T4
#undef T5

static Cursorcel tcurs_cel;
static Rastcursor tcurs = {{show_rastcursor, hide_rastcursor, move_rastcursor}, &tcurs_cel, NULL};
static bool tcurs_saved;
static Cursorhdr* tcurs_old_curs;
static BYTE tcurs_old_up;
static Mouset tcurs_old_mset;

/* Ideals that are distinct and none of them black, so on a black picture
 * every menu-colour pixel of the cursor shows only if the cursor does. */
static const Rgb3 tcurs_ideals[NUM_MUCOLORS] = {
	{30, 30, 30}, {90, 90, 90}, {180, 180, 180}, {250, 250, 120}, {220, 40, 40},
};

static void tcurs_begin(void)
{
	memset(&tcurs_cel, 0, sizeof(tcurs_cel));
	tcurs_cel.width = TC_W;
	tcurs_cel.height = TC_H;
	tcurs_cel.pdepth = 8;
	tcurs_cel.aspect_dx = tcurs_cel.aspect_dy = 1;
	pj_build_bytemap((Rasthdr*)&tcurs_cel, (Raster*)&tcurs_cel, tcurs_pixels);
	tcurs_cel.x = TC_HOTX;
	tcurs_cel.y = TC_HOTY;
	tcurs_old_curs = icb.curs;
	tcurs_old_up = icb.mcurs_up;
	tcurs_old_mset = icb.mset;
	tcurs_saved = true;
	/* Take down whatever cursor is up, so only the test's shows. */
	if (icb.mcurs_up > 0 && icb.mset.on) {
		UNDRAWCURSOR();
	}
	icb.mcurs_up = 0;
	if (!ideals_saved) {
		save_ideals();
	}
	set_new_mucolors((Rgb3*)tcurs_ideals, vb.screen);
}

/* Undoes tcurs_begin: no cursor of the test left up or set. */
static void tcurs_end(void)
{
	if (!tcurs_saved) {
		return;
	}
	if (icb.mcurs_up > 0 && icb.mset.on) {
		UNDRAWCURSOR();
	}
	hide_rastcursor(&tcurs.hdr);
	icb.curs = tcurs_old_curs;
	icb.mcurs_up = tcurs_old_up;
	icb.mset = tcurs_old_mset;
	if (icb.mcurs_up > 0 && icb.mset.on) {
		DRAWCURSOR();
	}
	tcurs_saved = false;
}

/* The colour a cursor pixel of index ix presents: the menu colour, or for
 * 250 the picture's colour of the current colour. */
static Rgb3 tcurs_rgb(UBYTE ix)
{
	if (ix == CURS_CCOLOR) {
		return vb.pencel->cmap->ctab[(Pixel)vs.ccolor];
	}
	return vb.screen->mc_ideals[ix - CURS_MC0];
}

enum { TC_ALL, TC_CCOLOR, TC_MENU };

static bool tc_wanted(UBYTE ix, int which)
{
	if (ix == 0) {
		return false;
	}
	if (which == TC_CCOLOR) {
		return ix == CURS_CCOLOR;
	}
	if (which == TC_MENU) {
		return ix != CURS_CCOLOR;
	}
	return true;
}

/* Counts the cursor's opaque pixels of kind which (TC_ALL, TC_CCOLOR for
 * the 250 ones, TC_MENU for 251-255), with the hot spot at screen (cx,cy),
 * that the frame presents in the cursor's colour (good) and those it does
 * not (bad). */
static void tcurs_count(const GoldenFrame* f, int cx, int cy, int which, long* good, long* bad)
{
	int x, y;

	*good = *bad = 0;
	for (y = 0; y < TC_H; y++) {
		for (x = 0; x < TC_W; x++) {
			UBYTE ix = tcurs_pixels[y * TC_W + x];
			int sx = cx - TC_HOTX + x, sy = cy - TC_HOTY + y;
			const unsigned char* p;
			Rgb3 c;

			if (!tc_wanted(ix, which)) {
				continue;
			}
			if (sx < 0 || sy < 0 || sx >= f->width || sy >= f->height) {
				continue;
			}
			p = frame_px(f, sx, sy);
			c = tcurs_rgb(ix);
			if (p[0] == c.r && p[1] == c.g && p[2] == c.b) {
				(*good)++;
			} else {
				(*bad)++;
			}
		}
	}
}

static long tc_pixels(int which)
{
	long n = 0;
	int i;

	for (i = 0; i < TC_W * TC_H; i++) {
		n += tc_wanted(tcurs_pixels[i], which);
	}
	return n;
}

static long opaque_pixels(void)
{
	return tc_pixels(TC_ALL);
}

static long menu_pixels(void)
{
	return tc_pixels(TC_MENU);
}

/* Pixels of the frame, outside the cursor's opaque pixels at (cx,cy), that
 * differ from frame g. */
static long frame_diff_off_cursor(const GoldenFrame* f, const GoldenFrame* g, int cx, int cy)
{
	long n = 0;
	int x, y;

	for (y = 0; y < f->height; y++) {
		for (x = 0; x < f->width; x++) {
			int tx = x - (cx - TC_HOTX), ty = y - (cy - TC_HOTY);

			if (tx >= 0 && ty >= 0 && tx < TC_W && ty < TC_H && tcurs_pixels[ty * TC_W + tx] != 0) {
				continue;
			}
			if (memcmp(frame_px(f, x, y), frame_px(g, x, y), 3) != 0) {
				n++;
			}
		}
	}
	return n;
}

/* The cursor's menu-colour pixels at (cx,cy) that the presented frame
 * shows; 0 when it is not shown (the ideals are not the picture's). */
static long tcurs_shown_at(int cx, int cy)
{
	GoldenFrame f;
	long good = 0, bad = 0;

	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) != 0) {
		return -1;
	}
	tcurs_count(&f, cx, cy, TC_MENU, &good, &bad);
	golden_frame_free(&f);
	return good;
}

MU_TEST(cursor_sprite_presents_over_menu_and_picture)
{
	GoldenFrame before, f;
	Rectangle r;
	long good, bad;
	int cx, cy, pass;

	mu_check(begin());
	tcurs_begin();
	with_swatch = 1;
	draw_picture();
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	r = rect_of(&menu_a);
	memset(&before, 0, sizeof(before));
	mu_check(golden_capture_screen(&before) == 0);
	/* Straddling the menu's top left corner, then over the picture only. */
	for (pass = 0; pass < 2; pass++) {
		cx = pass == 0 ? r.x + 1 : r.x + r.width + 30;
		cy = pass == 0 ? r.y + 1 : r.y + r.height + 20;
		icb.cx = (SHORT)cx;
		icb.cy = (SHORT)cy;
		show_rastcursor(&tcurs.hdr);
		memset(&f, 0, sizeof(f));
		mu_check(golden_capture_screen(&f) == 0);
		tcurs_count(&f, cx, cy, TC_ALL, &good, &bad);
		mu_check(good == opaque_pixels());
		mu_check(bad == 0);
		/* Index 0 is transparent: everything else is the frame as it was. */
		mu_check(frame_diff_off_cursor(&f, &before, cx, cy) == 0);
		golden_frame_free(&f);
		hide_rastcursor(&tcurs.hdr);
		mu_check(golden_capture_screen(&f) == 0);
		mu_check(memcmp(f.rgb, before.rgb, (size_t)f.width * f.height * 3) == 0);
		golden_frame_free(&f);
	}
	golden_frame_free(&before);
	close_menu(&menu_a);
	tcurs_end();
}

MU_TEST(cursor_sprite_visible_under_all_black_palette)
{
	GoldenFrame f;
	Rectangle box;
	long good, bad;
	int cx, cy;

	mu_check(begin());
	tcurs_begin();
	black_palette();
	pj_set_rast(PENWNDO, 0);
	cx = PENWNDO->x + 40;
	cy = PENWNDO->y + 30;
	icb.cx = (SHORT)cx;
	icb.cy = (SHORT)cy;
	mu_check(tcurs_shown_at(cx, cy) == 0);
	show_rastcursor(&tcurs.hdr);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	tcurs_count(&f, cx, cy, TC_ALL, &good, &bad);
	mu_check(good == opaque_pixels());
	mu_check(bad == 0);
	/* Black palette, black picture: the light colours come from the UI table. */
	box.x = cx - TC_HOTX;
	box.y = cy - TC_HOTY;
	box.width = TC_W;
	box.height = TC_H;
	mu_check(count_rgb(&f, &box, &tcurs_ideals[MC_WHITE]) > 0);
	golden_frame_free(&f);
	hide_rastcursor(&tcurs.hdr);
	mu_check(tcurs_shown_at(cx, cy) == 0);
	tcurs_end();
}

static Snap probe_snap;
static long probe_plane_diff; /* index or class pixels changed at any probe */
static long probe_shown;      /* probes that found the whole cursor presented */

static void probe_cursor(void)
{
	probe_runs++;
	probe_plane_diff += snap_diff(&probe_snap, NULL);
	if (tcurs_shown_at(icb.cx, icb.cy) == menu_pixels()) {
		probe_shown++;
	}
}

MU_TEST(cursor_writes_nothing_to_the_index_plane)
{
	static const Input_step steps[] = {
		{10, 10, 0, probe_cursor}, {50, 30, 0, probe_cursor},  {52, 31, 0, probe_cursor},
		{0, 0, 0, probe_cursor},   {100, 60, 0, probe_cursor}, {100, 60, 0, probe_cursor},
	};
	int i;

	mu_check(begin());
	tcurs_begin();
	stripe_pencel();
	snap_take(&probe_snap);
	reset_probe();
	probe_plane_diff = probe_shown = 0;
	set_cursor(&tcurs.hdr);
	show_mouse();
	install_driver(20, 20, steps, (int)(sizeof(steps) / sizeof(steps[0])));
	display_cursor();
	mu_check(snap_diff(&probe_snap, NULL) == 0);
	for (i = 0; i < (int)(sizeof(steps) / sizeof(steps[0])); i++) {
		check_input(ANY_INPUT);
	}
	undisplay_cursor();
	remove_driver();
	mu_check(probe_runs == (int)(sizeof(steps) / sizeof(steps[0])));
	mu_check(probe_shown == probe_runs);
	mu_check(probe_plane_diff == 0);
	mu_check(snap_diff(&probe_snap, NULL) == 0);
	snap_free(&probe_snap);
	tcurs_end();
}

MU_TEST(cursor_current_colour_pixels_follow_ccolor)
{
	Rgb3 c33 = {10, 20, 30}, c90 = {40, 150, 60};
	GoldenFrame f;
	SHORT occolor = vs.ccolor;
	long good, bad;
	int cx, cy;

	mu_check(begin());
	tcurs_begin();
	memset(pal, 0, sizeof(pal));
	pal[33] = c33;
	pal[90] = c90;
	use_palette(pal);
	pj_set_rast(PENWNDO, 0);
	cx = PENWNDO->x + 40;
	cy = PENWNDO->y + 30;
	icb.cx = (SHORT)cx;
	icb.cy = (SHORT)cy;
	vs.ccolor = 33;
	show_rastcursor(&tcurs.hdr);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	tcurs_count(&f, cx, cy, TC_CCOLOR, &good, &bad);
	mu_check(good == 8 && bad == 0);
	mu_check(frame_px(&f, cx - 1, cy - 1)[1] == c33.g);
	golden_frame_free(&f);
	/* No redraw: the next present picks up the new current colour. */
	vs.ccolor = 90;
	mu_check(golden_capture_screen(&f) == 0);
	tcurs_count(&f, cx, cy, TC_CCOLOR, &good, &bad);
	mu_check(good == 8 && bad == 0);
	mu_check(frame_px(&f, cx - 1, cy - 1)[1] == c90.g);
	golden_frame_free(&f);
	hide_rastcursor(&tcurs.hdr);
	vs.ccolor = occolor;
	tcurs_end();
}

MU_TEST(hide_and_show_counts_nest_as_before)
{
	int cx, cy;
	BYTE up;

	mu_check(begin());
	tcurs_begin();
	black_palette();
	pj_set_rast(PENWNDO, 0);
	cx = PENWNDO->x + 40;
	cy = PENWNDO->y + 30;
	icb.cx = (SHORT)cx;
	icb.cy = (SHORT)cy;
	/* Start with the cursor set, on, and not displayed. */
	set_cursor(&tcurs.hdr);
	show_mouse();
	up = icb.mcurs_up;
	mu_check(up == 0);
	mu_check(tcurs_shown_at(cx, cy) == 0);

	display_cursor();
	mu_check(tcurs_shown_at(cx, cy) == menu_pixels());
	display_cursor();
	mu_check(icb.mcurs_up == 2);
	undisplay_cursor();
	mu_check(icb.mcurs_up == 1);
	mu_check(tcurs_shown_at(cx, cy) == menu_pixels());

	/* hide_mouse takes it off without touching the count. */
	mu_check(hide_mouse());
	mu_check(icb.mcurs_up == 1);
	mu_check(tcurs_shown_at(cx, cy) == 0);
	display_cursor();
	undisplay_cursor();
	mu_check(tcurs_shown_at(cx, cy) == 0);
	mu_check(!show_mouse());
	mu_check(tcurs_shown_at(cx, cy) == menu_pixels());

	undisplay_cursor();
	mu_check(icb.mcurs_up == 0);
	mu_check(tcurs_shown_at(cx, cy) == 0);
	/* One more undisplay goes negative and needs one more display. */
	undisplay_cursor();
	display_cursor();
	mu_check(tcurs_shown_at(cx, cy) == 0);
	display_cursor();
	mu_check(tcurs_shown_at(cx, cy) == menu_pixels());
	undisplay_cursor();
	mu_check(tcurs_shown_at(cx, cy) == 0);
	tcurs_end();
}

MU_TEST(physical_screen_read_never_contains_the_cursor)
{
	Raster* vis;
	Rastcursor* dflt = get_default_cursor();
	GoldenFrame shown, hidden;
	Rectangle box;
	UBYTE row[TC_W], dot;
	Snap before;
	int cx, cy, x, y;
	long wrong = 0;

	mu_check(begin());
	vis = (Raster*)vb.screen->viscel;
	tcurs_begin();
	stripe_pencel();
	snap_take(&before);
	cx = PENWNDO->x + 40;
	cy = PENWNDO->y + 30;
	icb.cx = (SHORT)cx;
	icb.cy = (SHORT)cy;
	show_rastcursor(&tcurs.hdr);
	mu_check(tcurs_shown_at(cx, cy) == menu_pixels());
	/* Reads of the screen, of the root window and of the pencel under the
	 * cursor give the picture. */
	for (y = 0; y < TC_H; y++) {
		int sy = cy - TC_HOTY + y, sx = cx - TC_HOTX;

		pj_get_hseg(vis, row, sx, sy, TC_W);
		for (x = 0; x < TC_W; x++) {
			size_t o = (size_t)sy * vis->hw.bm.bpr + sx + x;

			wrong += row[x] != before.idx[o];
			dot = (UBYTE)pj_get_dot((Raster*)&vb.screen->wndo, sx + x, sy);
			wrong += dot != before.idx[o];
			dot = (UBYTE)pj_get_dot((Raster*)PENWNDO, sx + x - PENWNDO->x, sy - PENWNDO->y);
			wrong += dot != before.idx[o];
		}
	}
	mu_check(wrong == 0);
	/* A move does not put it there either. */
	icb.cx = (SHORT)(cx + 5);
	move_rastcursor(&tcurs.hdr);
	mu_check(tcurs_shown_at(cx + 5, cy) == menu_pixels());
	mu_check(snap_diff(&before, NULL) == 0);
	hide_rastcursor(&tcurs.hdr);
	mu_check(snap_diff(&before, NULL) == 0);

	/* The default crosshair is a sprite too. */
	memset(&shown, 0, sizeof(shown));
	memset(&hidden, 0, sizeof(hidden));
	mu_check(golden_capture_screen(&hidden) == 0);
	icb.cx = (SHORT)cx;
	dflt->hdr.showit(&dflt->hdr);
	mu_check(snap_diff(&before, NULL) == 0);
	mu_check(golden_capture_screen(&shown) == 0);
	box.x = cx - DFLT_CURS_WID / 2;
	box.y = cy - DFLT_CURS_HT / 2;
	box.width = DFLT_CURS_WID;
	box.height = DFLT_CURS_HT;
	mu_check(count_rgb(&shown, &box, &tcurs_ideals[MC_BRIGHT]) > 0);
	dflt->hdr.hideit(&dflt->hdr);
	mu_check(snap_diff(&before, NULL) == 0);
	golden_frame_free(&shown);
	mu_check(golden_capture_screen(&shown) == 0);
	mu_check(memcmp(shown.rgb, hidden.rgb, (size_t)shown.width * shown.height * 3) == 0);
	golden_frame_free(&shown);
	golden_frame_free(&hidden);
	snap_free(&before);
	tcurs_end();
}

/* The index a legacy reader gets for a screen pixel: a UI-class menu colour
 * becomes the closest palette index it had before the UI table, UI 250 the
 * current colour, anything else its own index. */
static UBYTE legacy_read(UBYTE ix, UBYTE cls, const Pixel* legacy)
{
	if (cls != PJ_CLASS_UI) {
		return ix;
	}
	if (ix >= FIRST_MUCOLOR && (int)ix < FIRST_MUCOLOR + NUM_MUCOLORS) {
		return (UBYTE)legacy[ix - FIRST_MUCOLOR];
	}
	if (ix == CURS_CCOLOR) {
		return (UBYTE)vs.ccolor;
	}
	return ix;
}

/* save_pic() r without a colour map and read back its pixels (the last
 * w * h bytes of the file). */
static UBYTE* saved_pixels(Rcel* r)
{
	char path[1024];
	size_t n = (size_t)r->width * r->height;
	UBYTE* px;
	FILE* f;
	long len;

	snprintf(path, sizeof(path), "%s/flatten.pic", undo_fixture_dir());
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

MU_TEST(screen_save_with_menu_up_flattens_to_legacy_indices)
{
	Raster* vis;
	Pixel legacy[NUM_MUCOLORS];
	UBYTE* px;
	Rectangle r;
	SHORT occolor = vs.ccolor;
	long wrong = 0, changed = 0;
	int x, y;

	mu_check(begin());
	vis = scr();
	/* A palette whose closest menu colours are not 251-255. */
	for (x = 0; x < COLORS; x++) {
		pal[x].r = (UBYTE)x;
		pal[x].g = (UBYTE)(x * 3);
		pal[x].b = (UBYTE)(255 - x);
	}
	use_palette(pal);
	vs.ccolor = 77;
	mc_legacy_indices(vb.screen->viscel->cmap, vb.screen->mc_ideals, legacy);
	with_swatch = 1;
	draw_picture();
	/* Picture pixels in 250-255 stay as they are: no by-value rule. */
	pj_set_rect(&vb.screen->wndo, 253, 0, 0, 8, 4);
	pj_set_rect(&vb.screen->wndo, CURS_CCOLOR, 8, 0, 8, 4);
	/* UI 250 drawn into the root (as a cursor's current-colour part would
	 * be) reads as the current colour. */
	pj_class_push(PJ_CLASS_UI);
	pj_set_rect(&vb.screen->wndo, CURS_CCOLOR, 16, 0, 8, 4);
	pj_class_pop();
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	r = rect_of(&menu_a);

	/* The visible screen, menu included. */
	px = saved_pixels(vb.screen->viscel);
	mu_check(px != NULL);
	for (y = 0; y < vis->height; y++) {
		for (x = 0; x < vis->width; x++) {
			UBYTE want = legacy_read(idx_at(x, y), cls_at(x, y), legacy);

			wrong += px[(size_t)y * vis->width + x] != want;
			changed += want != idx_at(x, y) && in_rect(x, y, &r);
		}
	}
	mu_check(wrong == 0);
	mu_check(changed > 0); /* the menu's own pixels were flattened */
	mu_check(px[(size_t)r.y * vis->width + r.x] == legacy[MC_WHITE]);
	mu_check(px[0] == 253);
	mu_check(px[8] == CURS_CCOLOR);
	mu_check(px[16] == 77);
	free(px);

	/* The root window (the picture when the flic fills the screen) does not
	 * see the menu; its UI band reads as the legacy black. */
	px = saved_pixels((Rcel*)&vb.screen->wndo);
	mu_check(px != NULL);
	mu_check(px[(size_t)31 * vis->width + 2] == legacy[MC_BLACK]);
	mu_check(px[(size_t)(r.y + 3) * vis->width + r.x + 3] == (UBYTE)((r.y + 3) & 0x7f));
	mu_check(px[0] == 253);
	mu_check(px[16] == 77);
	free(px);

	close_menu(&menu_a);
	vs.ccolor = occolor;
}

/*--------------------------------------------------------------*/
/* Scripts' UI colour values (GetUIColors).                     */
/*--------------------------------------------------------------*/

#ifdef WITH_POCO

typedef void (*GetUIColorsFn)(int* black, int* grey, int* light, int* bright, int* red);

/* GetUIColors, found by its prototype in the Script Mode library. */
static GetUIColorsFn find_get_ui_colors(void)
{
	int i;

	for (i = 0; i < po_smode_lib.count; i++) {
		if (strstr(po_smode_lib.lib[i].proto, " GetUIColors(") != NULL) {
			return (GetUIColorsFn)po_smode_lib.lib[i].func;
		}
	}
	return NULL;
}

static int ui_colors(int c[NUM_MUCOLORS])
{
	GetUIColorsFn f = find_get_ui_colors();

	if (f == NULL) {
		return 0;
	}
	f(&c[MC_BLACK], &c[MC_GREY], &c[MC_WHITE], &c[MC_BRIGHT], &c[MC_RED]);
	return 1;
}

/* The default palette with 251-255 a dark grey and the menu colours at
 * 20, 23, ... so the closest index to each is never 251-255. */
static void far_palette(void)
{
	const Rgb3* ideals = vb.screen->mc_ideals;
	Cmap* cmap = NULL;
	int i;

	if (pj_cmap_alloc(&cmap, COLORS) < Success) {
		return;
	}
	pj_get_default_cmap(cmap);
	for (i = FIRST_MUCOLOR; i < COLORS; i++) {
		cmap->ctab[i].r = cmap->ctab[i].g = cmap->ctab[i].b = 7;
	}
	for (i = 0; i < NUM_MUCOLORS; i++) {
		cmap->ctab[20 + 3 * i] = ideals[i];
	}
	use_palette(cmap->ctab);
	pj_cmap_free(cmap);
}

/* Index and class of pixel x, y of a window or the screen's own window. */
static UBYTE wndo_idx(Wndo* w, int x, int y)
{
	return (UBYTE)pj_get_dot(w, x, y);
}

static UBYTE wndo_cls(Wndo* w, int x, int y)
{
	UBYTE c;

	wndo_get_class_hseg(w, &c, x, y, 1);
	return c;
}

/* A 16 x 2 one-bit mask whose left 8 columns are set. */
static UBYTE icon_mask[4] = {0xFF, 0x00, 0xFF, 0x00};

MU_TEST(getuicolors_returns_values_above_255_distinct_from_getmenucolors)
{
	int ui[NUM_MUCOLORS], menu[NUM_MUCOLORS];
	Pixel legacy[NUM_MUCOLORS];
	int i, j;

	mu_check(begin());
	far_palette();
	mu_check(ui_colors(ui));
	po_libscreen.plGetMenuColors(&menu[MC_BLACK], &menu[MC_GREY], &menu[MC_WHITE],
								 &menu[MC_BRIGHT], &menu[MC_RED]);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(ui[i] == (0x100 | (FIRST_MUCOLOR + i)));
		mu_check(ui[i] > 255);
		mu_check(menu[i] >= 0 && menu[i] <= 255);
		for (j = 0; j < NUM_MUCOLORS; j++) {
			mu_check(ui[i] != menu[j]);
		}
	}
	/* GetMenuColors still gives the closest palette indices. */
	mc_legacy_indices(vb.screen->viscel->cmap, vb.screen->mc_ideals, legacy);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(menu[i] == (int)legacy[i]);
		mu_check(menu[i] < FIRST_MUCOLOR);
	}
}

MU_TEST(setbox_with_ui_colour_on_physical_screen_presents_configured_rgb_under_black_palette)
{
	const Rgb3* ideals;
	void* phys;
	GoldenFrame f;
	int c[NUM_MUCOLORS];
	int i;

	mu_check(begin());
	ideals = vb.screen->mc_ideals;
	black_palette();
	mu_check(ui_colors(c));
	phys = po_libscreen.plGetPhysicalScreen();
	mu_check(phys == (void*)vb.screen && (void*)vb.pencel != phys);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		po_libscreen.plSetBox(phys, c[i], 8 * i, 0, 8, 4);
	}
	mu_check(pj_class_current() == PJ_CLASS_PIC);
	mu_check(wrong_class(0, 0, 8 * NUM_MUCOLORS, 4, PJ_CLASS_UI) == 0);
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		const unsigned char* p = frame_px(&f, 8 * i + 3, 2);

		mu_check(idx_at(8 * i + 3, 2) == FIRST_MUCOLOR + i);
		mu_check(p[0] == ideals[i].r && p[1] == ideals[i].g && p[2] == ideals[i].b);
	}
	golden_frame_free(&f);
}

MU_TEST(setpixel_menutext_iconblit_with_ui_colour_are_ui_class_on_physical_screen)
{
	void* phys;
	int c[NUM_MUCOLORS];
	int x, y, ink = 0, other = 0;

	mu_check(begin());
	far_palette();
	mu_check(ui_colors(c));
	phys = po_libscreen.plGetPhysicalScreen();

	po_libscreen.plSetPixel(phys, c[MC_RED], 2, 2);
	mu_check(idx_at(2, 2) == FIRST_MUCOLOR + MC_RED);
	mu_check(cls_at(2, 2) == PJ_CLASS_UI);
	mu_check(cls_at(3, 2) == PJ_CLASS_PIC);

	po_libscreen.plIconBlit(icon_mask, 2, 0, 0, 16, 2, phys, 10, 2, c[MC_BRIGHT]);
	mu_check(wrong_class(10, 2, 8, 2, PJ_CLASS_UI) == 0);
	mu_check(wrong_class(18, 2, 8, 2, PJ_CLASS_PIC) == 0);
	mu_check(idx_at(12, 3) == FIRST_MUCOLOR + MC_BRIGHT);
	mu_check(idx_at(20, 3) == 0);

	po_libscreen.plMenuText(phys, c[MC_WHITE], 0, 10, "HW");
	for (y = 10; y < 10 + po_libscreen.plMenuTextHeight(); y++) {
		for (x = 0; x < po_libscreen.plMenuTextWidth("HW"); x++) {
			if (idx_at(x, y) == FIRST_MUCOLOR + MC_WHITE && cls_at(x, y) == PJ_CLASS_UI) {
				ink++;
			} else if (idx_at(x, y) != 0 || cls_at(x, y) != PJ_CLASS_PIC) {
				other++;
			}
		}
	}
	mu_check(ink > 0);
	mu_check(other == 0);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

MU_TEST(ui_colour_on_pic_screen_writes_closest_palette_index_as_pic_class)
{
	Pixel legacy[NUM_MUCOLORS], alloc_legacy[NUM_MUCOLORS];
	Wndo* pic;
	Rcel* off;
	int c[NUM_MUCOLORS];
	int i, x, y, ink = 0, other = 0;

	mu_check(begin());
	far_palette();
	mu_check(ui_colors(c));
	mc_legacy_indices(vb.pencel->cmap, vb.screen->mc_ideals, legacy);
	pic = (Wndo*)po_libscreen.plGetPicScreen();
	mu_check(pic == (Wndo*)vb.pencel);

	for (i = 0; i < NUM_MUCOLORS; i++) {
		po_libscreen.plSetBox(pic, c[i], 4 * i, 0, 4, 2);
		po_libscreen.plSetPixel(pic, c[i], 4 * i, 3);
		mu_check(wndo_idx(pic, 4 * i + 1, 1) == legacy[i]);
		mu_check(wndo_idx(pic, 4 * i, 3) == legacy[i]);
		mu_check(wndo_cls(pic, 4 * i + 1, 1) == PJ_CLASS_PIC);
		mu_check(wndo_cls(pic, 4 * i, 3) == PJ_CLASS_PIC);
	}
	po_libscreen.plIconBlit(icon_mask, 2, 0, 0, 16, 2, pic, 0, 6, c[MC_GREY]);
	mu_check(wndo_idx(pic, 3, 7) == legacy[MC_GREY]);
	mu_check(wndo_cls(pic, 3, 7) == PJ_CLASS_PIC);
	po_libscreen.plMenuText(pic, c[MC_RED], 0, 12, "HW");
	for (y = 12; y < 12 + po_libscreen.plMenuTextHeight(); y++) {
		for (x = 0; x < po_libscreen.plMenuTextWidth("HW"); x++) {
			if (wndo_cls(pic, x, y) != PJ_CLASS_PIC) {
				other++;
			} else if (wndo_idx(pic, x, y) == legacy[MC_RED]) {
				ink++;
			}
		}
	}
	mu_check(ink > 0);
	mu_check(other == 0);

	/* An off-screen cel's own palette decides the index (the kind of
	 * screen AllocScreen makes). */
	off = NULL;
	mu_check(valloc_anycel(&off, 16, 16) >= Success);
	for (i = 0; i < COLORS; i++) {
		off->cmap->ctab[i].r = off->cmap->ctab[i].g = off->cmap->ctab[i].b = (UBYTE)i;
	}
	mc_legacy_indices(off->cmap, vb.screen->mc_ideals, alloc_legacy);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		po_libscreen.plSetBox(off, c[i], 0, i, 16, 1);
		mu_check(pj_get_dot(off, 5, i) == alloc_legacy[i]);
	}
	pj_rcel_free(off);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

MU_TEST(ui_colour_on_fullscreen_flic_physical_screen_writes_closest_index_and_no_ui_pixel)
{
	Pixel legacy[NUM_MUCOLORS];
	void* phys;
	int c[NUM_MUCOLORS];
	int i;

	mu_check(begin());
	mu_check(undo_fixture_init_size(1, vb.screen->wndo.width, vb.screen->wndo.height) >= Success);
	mu_check(vb.pencel == (Rcel*)vb.screen);
	far_palette();
	pj_set_rast(&vb.screen->wndo, 0);
	mu_check(ui_colors(c));
	mc_legacy_indices(vb.screen->viscel->cmap, vb.screen->mc_ideals, legacy);
	phys = po_libscreen.plGetPhysicalScreen();
	for (i = 0; i < NUM_MUCOLORS; i++) {
		po_libscreen.plSetBox(phys, c[i], 8 * i, 0, 8, 4);
		po_libscreen.plSetPixel(phys, c[i], 8 * i, 6);
		mu_check(idx_at(8 * i + 3, 2) == legacy[i]);
		mu_check(idx_at(8 * i, 6) == legacy[i]);
	}
	po_libscreen.plIconBlit(icon_mask, 2, 0, 0, 16, 2, phys, 0, 8, c[MC_WHITE]);
	po_libscreen.plMenuText(phys, c[MC_WHITE], 0, 12, "HW");
	mu_check(idx_at(3, 9) == legacy[MC_WHITE]);
	mu_check(wrong_class(0, 0, 8 * NUM_MUCOLORS, 12 + po_libscreen.plMenuTextHeight(),
						 PJ_CLASS_PIC) == 0);
}

MU_TEST(ui_colour_never_writes_251_255_into_a_frame)
{
	Wndo* pic;
	int c[NUM_MUCOLORS];
	int i, x, y, bad = 0, notpic = 0;

	mu_check(begin());
	far_palette();
	mu_check(ui_colors(c));
	pic = (Wndo*)vb.pencel;
	for (i = 0; i < NUM_MUCOLORS; i++) {
		po_libscreen.plSetBox(pic, c[i], 0, 4 * i, pic->width, 4);
		po_libscreen.plSetPixel(pic, c[i], 40, 4 * i + 1);
		po_libscreen.plIconBlit(icon_mask, 2, 0, 0, 16, 2, pic, 20, 4 * i, c[i]);
		po_libscreen.plMenuText(pic, c[i], 30 + 6 * i, 22, "W");
	}
	if (vl.ink == NULL) {
		attatch_inks();
	}
	po_libdraw.plSetColor(c[MC_BRIGHT]);
	po_libdraw.plDot(50, 30);
	for (y = 0; y < pic->height; y++) {
		for (x = 0; x < pic->width; x++) {
			UBYTE p = wndo_idx(pic, x, y);

			bad += p >= FIRST_MUCOLOR; /* 251-255 */
			notpic += wndo_cls(pic, x, y) != PJ_CLASS_PIC;
		}
	}
	mu_check(bad == 0);
	mu_check(notpic == 0);
}

MU_TEST(setcolor_with_ui_colour_uses_closest_palette_index)
{
	Pixel legacy[NUM_MUCOLORS];
	int c[NUM_MUCOLORS];
	Pixel occolor = vs.ccolor;
	int i;

	mu_check(begin());
	far_palette();
	mu_check(ui_colors(c));
	mc_legacy_indices(vb.pencel->cmap, vb.screen->mc_ideals, legacy);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		po_libdraw.plSetColor(c[i]);
		mu_check(po_libdraw.plGetColor() == (int)legacy[i]);
		mu_check(vs.ccolor == legacy[i]);
	}
	/* Plain values are as before: 0-255 as given, others truncated. */
	po_libdraw.plSetColor(253);
	mu_check(vs.ccolor == 253);
	po_libdraw.plSetColor(0x2FD);
	mu_check(vs.ccolor == 0xFD);
	po_libdraw.plSetColor(occolor);
}

MU_TEST(plain_colours_0_255_behave_exactly_as_before)
{
	void* phys;

	mu_check(begin());
	far_palette();
	phys = po_libscreen.plGetPhysicalScreen();
	/* 251-255 from an old script are picture pixels in that index. */
	po_libscreen.plSetBox(phys, FIRST_MUCOLOR, 0, 0, 4, 2);
	po_libscreen.plSetPixel(phys, 255, 5, 0);
	po_libscreen.plIconBlit(icon_mask, 2, 0, 0, 16, 2, phys, 8, 0, 254);
	mu_check(idx_at(1, 1) == FIRST_MUCOLOR && cls_at(1, 1) == PJ_CLASS_PIC);
	mu_check(idx_at(5, 0) == 255 && cls_at(5, 0) == PJ_CLASS_PIC);
	mu_check(idx_at(9, 1) == 254 && cls_at(9, 1) == PJ_CLASS_PIC);
	/* Values outside 0x100-0x1FF are truncated to 8 bits. */
	po_libscreen.plSetBox(phys, 0x2FB, 0, 4, 4, 2);
	po_libscreen.plSetPixel(phys, 0x22A, 5, 4);
	po_libscreen.plIconBlit(icon_mask, 2, 0, 0, 16, 2, phys, 8, 4, -2);
	mu_check(idx_at(1, 5) == 0xFB && cls_at(1, 5) == PJ_CLASS_PIC);
	mu_check(idx_at(5, 4) == 0x2A && cls_at(5, 4) == PJ_CLASS_PIC);
	mu_check(idx_at(9, 5) == 0xFE && cls_at(9, 5) == PJ_CLASS_PIC);
}

#endif /* WITH_POCO */

MU_TEST_SUITE(ui_class_suite)
{
	MU_SUITE_CONFIGURE(NULL, &teardown);
	MU_RUN_TEST(menu_window_pixels_are_ui_class);
	MU_RUN_TEST(wait_box_pixels_are_ui_class);
	MU_RUN_TEST(pencel_pixels_are_pic_class);
	MU_RUN_TEST(closing_a_menu_restores_the_classes_under_it);
	MU_RUN_TEST(moving_a_menu_carries_its_classes);
	MU_RUN_TEST(picture_drawn_behind_a_menu_is_pic_class_when_revealed);
	MU_RUN_TEST(caller_scope_overrides_window_class);
	MU_RUN_TEST(cursor_save_under_restores_the_classes_under_it);
	MU_RUN_TEST(large_brush_save_under_restores_the_classes_under_it);
	MU_RUN_TEST(brush_cursor_changes_no_class_where_it_draws_nothing);
	MU_RUN_TEST(legacy_goldens_unchanged_by_tagged_screen);
	MU_RUN_TEST(menu_presents_configured_rgb_under_all_black_palette);
	MU_RUN_TEST(pic_pixel_253_shows_palette_colour_with_menu_up);
	MU_RUN_TEST(palette_change_redraws_no_menu_window);
	MU_RUN_TEST(changing_menu_colours_updates_ui_table_and_bumps_csetid);
	MU_RUN_TEST(ui_table_250_follows_current_colour);
	MU_RUN_TEST(mc_legacy_indices_plain_closest_when_distinct);
	MU_RUN_TEST(mc_legacy_indices_forced_unique_when_not_distinct);
	MU_RUN_TEST(one_palette_keeps_slots_251_255_for_picture_colours);
	MU_RUN_TEST(mini_palette_swatches_present_picture_colours_250_to_255);
	MU_RUN_TEST(palette_editor_cells_present_picture_colours_250_to_255);
	MU_RUN_TEST(cluster_box_presents_picture_colours);
	MU_RUN_TEST(inkwell_and_current_colour_box_present_picture_colours);
	MU_RUN_TEST(swatch_frame_stays_ui_class);
	MU_RUN_TEST(colour_grid_presents_picture_colours_250_to_255);
	MU_RUN_TEST(browse_thumbnails_are_pic_class);
	MU_RUN_TEST(zoom_window_picture_area_is_pic_class_and_its_title_ui_class);
	MU_RUN_TEST(class_push_default_keeps_a_callers_scope);
	MU_RUN_TEST(rubber_band_is_visible_over_a_palette_with_no_light_colours);
	MU_RUN_TEST(rubber_band_erase_restores_pic_class_and_index);
	MU_RUN_TEST(marquee_in_zoom_window_is_ui_class_over_pic_pixels);
	MU_RUN_TEST(poly_point_marks_in_zoom_window_are_ui_class);
	MU_RUN_TEST(full_zoom_redraw_keeps_pencel_ui_marks);
	MU_RUN_TEST(mirror_axis_rubber_line_is_ui_class_and_erases_clean);
	MU_RUN_TEST(size_polys_rubber_circle_is_ui_class_and_erases_clean);
	MU_RUN_TEST(rubber_axis_past_a_small_pencel_leaves_the_screen_as_it_was);
	MU_RUN_TEST(rubber_circle_bigger_than_the_pencel_leaves_the_screen_as_it_was);
	MU_RUN_TEST(tween_link_rubber_vertex_is_ui_class_and_erases_clean);
	MU_RUN_TEST(lasso_rubber_shape_is_ui_class_and_erases_clean);
	MU_RUN_TEST(window_move_box_is_ui_class_and_the_window_lands_ui);
	MU_RUN_TEST(pull_down_is_ui_class_and_restores_the_classes_under_it);
	MU_RUN_TEST(top_text_coordinates_box_is_menu_white_and_black);
	MU_RUN_TEST(cel_outline_is_ui_class_and_erases_clean);
	MU_RUN_TEST(flic_border_is_ui_class);
	MU_RUN_TEST(cut_cursor_lines_are_ui_class_and_erase_clean);
	MU_RUN_TEST(mask_display_does_not_modify_the_picture_cmap);
	MU_RUN_TEST(brush_cursor_image_is_ui_class_and_its_dot_pic);
	MU_RUN_TEST(slat_mask_preview_is_ui_class);
	MU_RUN_TEST(boxil_size_preview_is_ui_class_in_menu_colours);
	MU_RUN_TEST(cursor_sprite_presents_over_menu_and_picture);
	MU_RUN_TEST(cursor_sprite_visible_under_all_black_palette);
	MU_RUN_TEST(cursor_writes_nothing_to_the_index_plane);
	MU_RUN_TEST(cursor_current_colour_pixels_follow_ccolor);
	MU_RUN_TEST(hide_and_show_counts_nest_as_before);
	MU_RUN_TEST(physical_screen_read_never_contains_the_cursor);
	MU_RUN_TEST(screen_save_with_menu_up_flattens_to_legacy_indices);
#ifdef WITH_POCO
	MU_RUN_TEST(getuicolors_returns_values_above_255_distinct_from_getmenucolors);
	MU_RUN_TEST(setbox_with_ui_colour_on_physical_screen_presents_configured_rgb_under_black_palette);
	MU_RUN_TEST(setpixel_menutext_iconblit_with_ui_colour_are_ui_class_on_physical_screen);
	MU_RUN_TEST(ui_colour_on_pic_screen_writes_closest_palette_index_as_pic_class);
	MU_RUN_TEST(ui_colour_on_fullscreen_flic_physical_screen_writes_closest_index_and_no_ui_pixel);
	MU_RUN_TEST(ui_colour_never_writes_251_255_into_a_frame);
	MU_RUN_TEST(setcolor_with_ui_colour_uses_closest_palette_index);
	MU_RUN_TEST(plain_colours_0_255_behave_exactly_as_before);
#endif
}

int main(void)
{
	MU_RUN_SUITE(ui_class_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
