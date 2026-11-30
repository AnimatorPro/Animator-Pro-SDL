/* test_ui_class_spike.c - spike n-01-01: class plane, two-table
 * presentation, sprite cursor.  Built only with -DUI_CLASS_SPIKE=ON.
 *
 * - The raster library writes the current class beside each index, with
 *   the footprint of the index write.
 * - Window backing store carries classes when windows open, move and close,
 *   and when an obscured window is drawn into.
 * - A menu shows in the configured menu colours under an all-black palette,
 *   and the cursor is drawn as a sprite at present time.  Writes two PNGs.
 * - Prints present cost at 1920x1080: SDL_BlitSurface against the
 *   table[class][index] loop.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "minunit.h"

#include "cmap.h"
#include "jimk.h"
#include "menus.h"
#include "pjbasics.h"
#include "rastcall.h"
#include "rastcurs.h"
#include "rastext.h"
#include "uiclass.h"
#include "wndo.h"

#include "golden_frame.h"
#include "undo_fixture.h"

extern void see_cmap(void);
extern Menuhdr quick_menu;
extern Errcode spike_open_quick_menu(void);
extern void spike_close_quick_menu(void);

static Raster* scr(void)
{
	return (Raster*)vb.screen->viscel;
}

static UBYTE cls_at(int x, int y)
{
	Raster* s = scr();
	return pj_uiclass_plane(s)[(size_t)y * s->hw.bm.bpr + x];
}

static UBYTE idx_at(int x, int y)
{
	Raster* s = scr();
	return s->hw.bm.bp[0][(size_t)y * s->hw.bm.bpr + x];
}

/* Number of pixels in the rectangle whose class is not cls. */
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

/* Every screen pixel is UI inside one of the rects and PIC outside. */
static long class_map_errors(const Rectangle* rects, int count)
{
	Raster* s = scr();
	long n = 0;
	int x, y, i;

	for (y = 0; y < s->height; y++) {
		for (x = 0; x < s->width; x++) {
			UBYTE want = UIC_PIC;

			for (i = 0; i < count; i++) {
				if (in_rect(x, y, &rects[i])) {
					want = UIC_UI;
				}
			}
			if (cls_at(x, y) != want) {
				n++;
			}
		}
	}
	return n;
}

static void black_palette(void)
{
	int i;

	for (i = 0; i < COLORS; i++) {
		vb.pencel->cmap->ctab[i].r = vb.pencel->cmap->ctab[i].g = vb.pencel->cmap->ctab[i].b = 0;
	}
	if (vb.screen->wndo.cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, vb.screen->wndo.cmap);
	}
	see_cmap();
	find_mucolors(vb.screen);
}

static int begin(void)
{
	if (undo_fixture_init(1) < 0) {
		return 0;
	}
	pj_uiclass_pop(UIC_PIC);
	pj_set_rast(&vb.screen->wndo, 0);
	return 1;
}

static void end(void)
{
	undo_fixture_cleanup();
}

/* ---- footprints of library entries on the screen raster ---- */

MU_TEST(class_follows_index_writes_with_their_footprint)
{
	Raster* s;
	Bytemap src;
	Rasthdr spec;
	UBYTE mask[2] = {0xA0, 0x00}; /* bits 0 and 2 of the first row */
	int prev, x;

	mu_check(begin());
	s = scr();
	mu_check(pj_uiclass_plane(s) != NULL);
	mu_check(wrong_class(0, 0, s->width, s->height, UIC_PIC) == 0);

	prev = pj_uiclass_push(UIC_UI);

	pj_put_dot(s, 7, 3, 3);
	mu_check(cls_at(3, 3) == UIC_UI && cls_at(4, 3) == UIC_PIC && idx_at(3, 3) == 7);

	pj_set_rect(s, 9, 10, 10, 5, 4);
	mu_check(wrong_class(10, 10, 5, 4, UIC_UI) == 0);
	mu_check(cls_at(15, 10) == UIC_PIC && cls_at(9, 10) == UIC_PIC && cls_at(10, 14) == UIC_PIC);

	pj_set_hline(s, 9, 30, 2, 6);
	mu_check(wrong_class(30, 2, 6, 1, UIC_UI) == 0 && cls_at(36, 2) == UIC_PIC);

	/* mask1blit: class only where the mask is on */
	pj_mask1blit(mask, 2, 0, 0, s, 40, 5, 4, 1, 11);
	mu_check(cls_at(40, 5) == UIC_UI && cls_at(41, 5) == UIC_PIC && cls_at(42, 5) == UIC_UI &&
			 cls_at(43, 5) == UIC_PIC);

	/* blit from a plain bytemap: the whole rectangle takes the scope */
	memset(&spec, 0, sizeof(spec));
	copy_rasthdr(s, &spec);
	spec.width = 4;
	spec.height = 1;
	mu_check(pj_open_bytemap(&spec, &src) >= 0);
	for (x = 0; x < 4; x++) {
		pj_put_dot((Raster*)&src, (Pixel)(x == 1 ? 0 : 5), x, 0);
	}
	pj_blitrect((Raster*)&src, 0, 0, s, 50, 6, 4, 1);
	mu_check(wrong_class(50, 6, 4, 1, UIC_UI) == 0);

	/* tblit: class only where the source is not the key colour */
	pj_uiclass_pop(prev);
	pj_set_rast(s, 0);
	prev = pj_uiclass_push(UIC_UI);
	pj_tblitrect((Raster*)&src, 0, 0, s, 60, 6, 4, 1, 0);
	mu_check(cls_at(60, 6) == UIC_UI && cls_at(61, 6) == UIC_PIC && cls_at(62, 6) == UIC_UI);
	pj_close_raster((Raster*)&src);

	/* a PIC write over UI pixels turns them back */
	pj_set_rect(s, 3, 0, 0, 8, 8);
	pj_uiclass_pop(prev);
	pj_set_rect(s, 4, 2, 2, 2, 2);
	mu_check(wrong_class(2, 2, 2, 2, UIC_PIC) == 0 && cls_at(1, 1) == UIC_UI);

	/* screen to screen blit copies classes */
	pj_blitrect(s, 0, 0, s, 100, 100, 8, 8);
	mu_check(cls_at(100, 100) == UIC_UI && cls_at(102, 102) == UIC_PIC);

	pj_set_rast(s, 0);
	end();
}

/* ---- windows ---- */

static int redraw_count;

static void spike_seebg(Menuwndo* m)
{
	Raster* r = (Raster*)&m->w;
	Wscreen* ws = vb.screen;
	int w = m->w.width, h = m->w.height;
	int i, prev;

	pj_set_rast(r, ws->SGREY);
	pj_set_rect(r, ws->SWHITE, 0, 0, w, 1);
	pj_set_rect(r, ws->SWHITE, 0, h - 1, w, 1);
	pj_set_rect(r, ws->SWHITE, 0, 0, 1, h);
	pj_set_rect(r, ws->SWHITE, w - 1, 0, 1, h);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		pj_set_rect(r, ws->mc_colors[i], 4 + i * 12, 4, 10, 10);
	}
	gftext(r, ws->mufont, redraw_count ? "Again" : "Spike", 4, 18, ws->SBRIGHT, TM_MASK1, 0);
	/* a picture-colour swatch inside the menu */
	prev = pj_uiclass_push(UIC_PIC);
	pj_set_rect(r, 7, w - 14, 4, 10, 10);
	pj_uiclass_pop(prev);
	++redraw_count;
}

static Menuhdr menu_a = MENU_INIT0(100, 40, 20, 20, 0, PANELMENU, NULL, NULL, NULL, spike_seebg,
								   NULL, NULL, 0, 0, NULL, NULL, NULL);
static Menuhdr menu_b = MENU_INIT0(100, 40, 70, 40, 0, PANELMENU, NULL, NULL, NULL, spike_seebg,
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

MU_TEST(backing_store_keeps_classes_through_open_move_draw_and_close)
{
	Rectangle rs[2], old_b;
	Rectangle newpos;
	long diff;
	int x, y;

	mu_check(begin());
	/* a picture under the menus */
	for (y = 0; y < scr()->height; y++) {
		pj_set_hline(&vb.screen->wndo, (Pixel)(y & 0x7f), 0, y, scr()->width);
	}
	mu_check(class_map_errors(NULL, 0) == 0);

	redraw_count = 0;
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	rs[0] = rect_of(&menu_a);
	mu_check(class_map_errors(rs, 1) == 0);

	mu_check(open_menu(vb.screen, &menu_b, NULL, NULL) >= 0);
	rs[1] = rect_of(&menu_b);
	mu_check(class_map_errors(rs, 2) == 0);

	/* Redraw A while B covers part of it: the covered part goes into B's
	 * backing store, in UI class.  Then draw picture pixels on the root
	 * window under B: they go into B's backing store, in PIC class. */
	redraw_wndo(&menu_a.mw->w);
	pj_set_rect(&vb.screen->wndo, 200, rs[1].x + rs[1].width - 10, rs[1].y + rs[1].height - 6, 8,
				4);
	mu_check(class_map_errors(rs, 2) == 0);

	/* Move B away: A's previously covered part and the root's picture
	 * come back with their classes. */
	old_b = rs[1];
	copy_rectfields(&menu_b.mw->w, &newpos);
	newpos.x = 180;
	newpos.y = 120;
	reposit_wndo(&menu_b.mw->w, &newpos, NULL);
	rs[1] = rect_of(&menu_b);
	mu_check(class_map_errors(rs, 2) == 0);
	mu_check(idx_at(old_b.x + old_b.width - 10, old_b.y + old_b.height - 6) == 200);
	/* the "Again" text of A's second draw is in UI class */
	mu_check(wrong_class(rs[0].x, rs[0].y, rs[0].width, rs[0].height, UIC_UI) == 0);

	close_menu(&menu_b);
	mu_check(class_map_errors(rs, 1) == 0);
	close_menu(&menu_a);
	mu_check(class_map_errors(NULL, 0) == 0);

	/* the picture is back, index for index */
	diff = 0;
	for (y = 0; y < scr()->height; y++) {
		for (x = 0; x < scr()->width; x++) {
			Pixel want = (Pixel)(y & 0x7f);

			if (x >= old_b.x + old_b.width - 10 && x < old_b.x + old_b.width - 2 &&
				y >= old_b.y + old_b.height - 6 && y < old_b.y + old_b.height - 2) {
				want = 200;
			}
			if (idx_at(x, y) != want) {
				diff++;
			}
		}
	}
	mu_check(diff == 0);
	end();
}

/* ---- the picture: menu colours under an all-black palette, sprite ---- */

static const char* png_dir(void)
{
	const char* d = getenv("SPIKE_PNG_DIR");
	return d != NULL ? d : undo_fixture_dir();
}

static bool has_rgb(const GoldenFrame* f, const Rectangle* r, const Rgb3* c)
{
	int x, y;

	for (y = r->y; y < r->y + r->height; y++) {
		for (x = r->x; x < r->x + r->width; x++) {
			const unsigned char* p = f->rgb + 3 * ((size_t)y * f->width + x);
			if (p[0] == c->r && p[1] == c->g && p[2] == c->b) {
				return true;
			}
		}
	}
	return false;
}

MU_TEST(menu_and_cursor_show_in_menu_colours_under_a_black_palette)
{
	GoldenFrame f;
	char path[1024];
	Rectangle ra, cur;
	Rgb3* ideals = vb.screen ? vb.screen->mc_ideals : NULL;
	int i;

	mu_check(begin());
	ideals = vb.screen->mc_ideals;
	black_palette();
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(vb.screen->mc_colors[i] == FIRST_MUCOLOR + i);
	}

	/* cursor only */
	icb.cx = 150;
	icb.cy = 90;
	show_rastcursor(&menu_cursor.hdr);
	mu_check(golden_capture_screen(&f) == 0);
	snprintf(path, sizeof(path), "%s/n-01-01-black-cursor.png", png_dir());
	mu_check(golden_dump_png(&f, path) == 0);
	cur.x = icb.cx - menu_cursor.cel->x;
	cur.y = icb.cy - menu_cursor.cel->y;
	cur.width = menu_cursor.cel->width;
	cur.height = menu_cursor.cel->height;
	/* nothing of the cursor is in the screen raster */
	mu_check(wrong_class(cur.x, cur.y, cur.width, cur.height, UIC_PIC) == 0);
	mu_check(has_rgb(&f, &cur, &ideals[MC_WHITE]) || has_rgb(&f, &cur, &ideals[MC_BRIGHT]));
	golden_frame_free(&f);

	/* menu open, cursor over it */
	redraw_count = 0;
	mu_check(open_menu(vb.screen, &menu_a, NULL, NULL) >= 0);
	ra = rect_of(&menu_a);
	icb.cx = ra.x + 20;
	icb.cy = ra.y + 20;
	move_rastcursor(&menu_cursor.hdr);
	mu_check(golden_capture_screen(&f) == 0);
	snprintf(path, sizeof(path), "%s/n-01-01-black-menu.png", png_dir());
	mu_check(golden_dump_png(&f, path) == 0);
	for (i = 0; i < NUM_MUCOLORS; i++) {
		mu_check(has_rgb(&f, &ra, &ideals[i]));
	}
	golden_frame_free(&f);
	close_menu(&menu_a);

	/* Animator's own home panel: buttons, text, icons and the mini palette
	 * drawn by their usual code, all in a UI window. */
	mu_check(spike_open_quick_menu() >= 0);
	ra = rect_of(&quick_menu);
	mu_check(wrong_class(ra.x, ra.y, ra.width, ra.height, UIC_UI) == 0);
	icb.cx = ra.x + 30;
	icb.cy = ra.y + 20;
	move_rastcursor(&menu_cursor.hdr);
	mu_check(golden_capture_screen(&f) == 0);
	snprintf(path, sizeof(path), "%s/n-01-01-black-quickmenu.png", png_dir());
	mu_check(golden_dump_png(&f, path) == 0);
	for (i = 0; i < NUM_MUCOLORS - 1; i++) { /* MC_RED need not appear */
		mu_check(has_rgb(&f, &ra, &ideals[i]));
	}
	golden_frame_free(&f);
	spike_close_quick_menu();
	mu_check(class_map_errors(NULL, 0) == 0);

	hide_rastcursor(&menu_cursor.hdr);
	end();
}

/* ---- present cost ---- */

static double now_ms(void)
{
	return (double)SDL_GetTicksNS() / 1.0e6;
}

MU_TEST(present_cost_at_1920x1080_is_reported)
{
	enum { W = 1920, H = 1080, N = 60 };
	SDL_Surface *src, *dst;
	SDL_Palette* pal;
	SDL_Color colors[256];
	uint32_t pic[256];
	UBYTE* planes;
	double t0, old_ms, new_ms;
	int i;

	src = SDL_CreateSurface(W, H, SDL_PIXELFORMAT_INDEX8);
	dst = SDL_CreateSurface(W, H, SDL_PIXELFORMAT_ARGB8888);
	pal = SDL_CreatePalette(256);
	mu_check(src && dst && pal);
	for (i = 0; i < 256; i++) {
		colors[i].r = (Uint8)i;
		colors[i].g = (Uint8)(255 - i);
		colors[i].b = (Uint8)(i * 3);
		colors[i].a = 255;
		pic[i] = ((uint32_t)colors[i].r << 16) | ((uint32_t)colors[i].g << 8) | colors[i].b;
	}
	SDL_SetPaletteColors(pal, colors, 0, 256);
	SDL_SetSurfacePalette(src, pal);
	planes = (UBYTE*)malloc((size_t)W * H * 2);
	mu_check(planes != NULL);
	for (i = 0; i < W * H; i++) {
		planes[i] = (UBYTE)(i * 7);
		planes[W * H + i] = (UBYTE)((i / W) > H - 60 ? UIC_UI : UIC_PIC);
	}
	memcpy(src->pixels, planes, (size_t)W * H); /* pitch == W for INDEX8 1920 */

	SDL_BlitSurface(src, NULL, dst, NULL);
	t0 = now_ms();
	for (i = 0; i < N; i++) {
		SDL_BlitSurface(src, NULL, dst, NULL);
	}
	old_ms = (now_ms() - t0) / N;

	pj_uiclass_sprite_hide();
	pj_uiclass_present(planes, planes + (size_t)W * H, W, W, H, pic, dst->pixels, dst->pitch / 4);
	t0 = now_ms();
	for (i = 0; i < N; i++) {
		pj_uiclass_present(planes, planes + (size_t)W * H, W, W, H, pic, dst->pixels,
						   dst->pitch / 4);
	}
	new_ms = (now_ms() - t0) / N;

	printf("present 1920x1080: SDL_BlitSurface %.3f ms, table[class][index] %.3f ms\n", old_ms,
		   new_ms);
	mu_check(old_ms > 0.0 && new_ms > 0.0);

	free(planes);
	SDL_DestroyPalette(pal);
	SDL_DestroySurface(dst);
	SDL_DestroySurface(src);
}

MU_TEST_SUITE(spike_suite)
{
	MU_RUN_TEST(class_follows_index_writes_with_their_footprint);
	MU_RUN_TEST(backing_store_keeps_classes_through_open_move_draw_and_close);
	MU_RUN_TEST(menu_and_cursor_show_in_menu_colours_under_a_black_palette);
	MU_RUN_TEST(present_cost_at_1920x1080_is_reported);
}

int main(void)
{
	MU_RUN_SUITE(spike_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
