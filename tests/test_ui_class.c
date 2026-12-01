/* test_ui_class.c - the tagged screen, window backing store and class
 * scopes of the window library.
 *
 * The application core runs on the SDL dummy driver (undo_fixture).  Its
 * screen raster is tagged, so every write also writes a class: UI in a
 * window opened with WNDO_UICLASS (menus, the wait box), PIC in any other
 * window, unless the caller has a class scope open.  Window backing store is
 * tagged as well, so classes go with the pixels when a window opens, moves,
 * hides and closes.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "cmap.h"
#include "jimk.h"
#include "menus.h"
#include "pjbasics.h"
#include "rastcall.h"
#include "rastcurs.h"
#include "rastext.h"
#include "tagrast.h"
#include "wndo.h"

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

/*--------------------------------------------------------------*/
/* Tests.                                                       */
/*--------------------------------------------------------------*/

static USHORT pencel_flags;
static bool pencel_flags_saved;

/* Runs after every test, also one that failed part way, so that a failure
 * leaves no window open and no scope pushed for the tests after it. */
static void teardown(void)
{
	Menuhdr* menus[2] = {&menu_b, &menu_a};
	int i;

	for (i = 0; i < PJ_CLASS_STACK_MAX; i++) {
		pj_class_pop();
	}
	if (vb.screen != NULL) {
		cleanup_wait_wndo(vb.screen);
	}
	disable_textboxes();
	for (i = 0; i < 2; i++) {
		if (menus[i]->mw != NULL || menus[i]->group != NULL) {
			close_menu(menus[i]);
		}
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
	/* The presented frame still is the palette lookup of the index plane,
	 * UI pixels included, because the UI table mirrors the palette. */
	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	for (y = 0; y < f.height; y++) {
		for (x = 0; x < f.width; x++) {
			const Rgb3* c = &vis->cmap->ctab[idx_at(x, y)];
			const unsigned char* p = f.rgb + ((size_t)y * f.width + x) * 3;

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
}

int main(void)
{
	MU_RUN_SUITE(ui_class_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
