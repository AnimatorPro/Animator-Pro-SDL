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
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "browse.h"
#include "cmap.h"
#include "fli.h"
#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "palmenu.h"
#include "pjbasics.h"
#include "present.h"
#include "rastcall.h"
#include "rastcurs.h"
#include "rastext.h"
#include "tagrast.h"
#include "vpsubs.h"
#include "wndo.h"
#include "zoom.h"

#include "golden_frame.h"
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

/* Pixels outside skip (when not NULL) whose index or class differs from s. */
static long snap_diff(const Snap* s, const Rectangle* skip)
{
	Raster* r = scr();
	LONG bpr = r->hw.bm.bpr;
	long n = 0;
	int x, y;

	for (y = 0; y < r->height; y++) {
		for (x = 0; x < r->width; x++) {
			size_t o = (size_t)y * bpr + x;

			if (skip != NULL && in_rect(x, y, skip)) {
				continue;
			}
			if (s->idx[o] != r->hw.bm.bp[0][o] || s->cls[o] != class_plane()[o]) {
				n++;
			}
		}
	}
	return n;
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

static int begin(void)
{
	if (undo_fixture_init(1) < 0) {
		return 0;
	}
	pj_set_rast(&vb.screen->wndo, 0);
	if (PENWNDO != &vb.screen->wndo) {
		pj_set_rast(PENWNDO, 0);
	}
	return pj_class_current() == PJ_CLASS_PIC && class_plane() != NULL;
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

/* Runs after every test, also one that failed part way, so that a failure
 * leaves no window open and no scope pushed for the tests after it. */
static void teardown(void)
{
	Menuhdr* menus[6] = {&menu_c,        &menu_b,         &menu_a,
						 &pal_test_menu, &grid_test_menu, &thumb_test_menu};
	int i;

	for (i = 0; i < PJ_CLASS_STACK_MAX; i++) {
		pj_class_pop();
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
}

int main(void)
{
	MU_RUN_SUITE(ui_class_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
