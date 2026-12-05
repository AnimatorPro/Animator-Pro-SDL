/* vpsubs.c - routines used by all sort of menu panels.  Really a mismatch.
   Not well suited to being in an overlay. */

#include "vpsubs.h"

#include <math.h>

#include "broadcas.h"
#include "errcodes.h"
#include "flx.h"
#include "jimk.h"
#include "menus.h"
#include "options.h"
#include "palmenu.h"
#include "pentools.h"
#include "ptrmacro.h"
#include "softmenu.h"
#include "timemenu.h"
#include "undo_redo/undo_redo.h"
#include "undo_sites.h"
#include "zoom.h"


#ifdef WITH_POCO
int fli_screen_width(void)
{
	return (vb.pencel->width);
}

int fli_screen_height(void)
{
	return (vb.pencel->height);
}
#endif /* WITH_POCO */


void ccolor_dot(SHORT x, SHORT y, void* data)
{
	(void)data;
	pj_put_dot(vb.pencel, vs.ccolor, x, y);
}

void undo_dot(SHORT x, SHORT y, void* data)
{
	(void)data;
	pj_put_dot(vb.pencel, pj_get_dot(undof, x, y), x, y);
}

void undo_rect(Coor x, Coor y, Coor w, Coor h)
{
	pj_blitrect(undof, x, y, vb.pencel, x, y, w, h);
}

void undo_rect_lbh(Coor x, Coor y, Coor w, Coor h, void* data)
{
	(void)data;
	pj_blitrect(undof, x, y, vb.pencel, x, y, w, h);
}

void save_undo_rect(Coor x, Coor y, Coor w, Coor h)
{
	pj_blitrect(vb.pencel, x, y, undof, x, y, w, h);
}

/* This exists to correctly satisfy the do_leftbehind_func callback. */
void save_undo_rect_lbh(Coor x, Coor y, Coor w, Coor h, void* data)
{
	(void)data;
	pj_blitrect(vb.pencel, x, y, undof, x, y, w, h);
}

void zoom_undo_rect(Coor x, Coor y, Coor w, Coor h)
{
	pj_blitrect(undof, x, y, vb.pencel, x, y, w, h);
	if (vs.zoom_open) {
		zoom_blitrect((Raster*)undof, x, y, x, y, w, h);
	}
}

static bool rclick_on_screen(void)
{
	return ((JSTHIT(MBRIGHT) &&
			 (curson_wndo((Wndo*)vb.pencel) || (vs.zoom_open && curson_wndo(vl.zoomwndo)) ||
			  curson_wndo(&vb.screen->wndo))));
}

bool check_esc_abort(void)
{
	if (JSTHIT(KEYHIT) && (UBYTE)icb.inkey == ESCKEY) {
		close_group_code((Mugroup*)see_head(&vb.screen->gstack), Err_abort);
		return true;
	}
	return false;
}

/* checks for click abort on pen windows only and key abort */
bool check_pen_abort(void)
{
	if (rclick_on_screen() || (JSTHIT(KEYHIT) && is_abortkey())) {
		close_group_code((Mugroup*)see_head(&vb.screen->gstack), Err_abort);
		return true;
	}
	return false;
}

bool check_toggle_menu(void)
{
	if ((JSTHIT(KEYHIT) && (UBYTE)icb.inkey == ' ') || (rclick_on_screen())) {
		toggle_menu();
		return true;
	} else {
		return false;
	}
}

/* returns 0 if input unused 1 if used */
bool check_toggle_abort(void)
{
	if (pj_quit_pending()) {
		/* Asked to quit: close this editor as Escape would, and give the
		 * same input to the loop below, on the way to Home's question. */
		reuse_input();
		close_group_code((Mugroup*)see_head(&vb.screen->gstack), Err_abort);
		return 1;
	}
	if (JSTHIT(KEYHIT) && (UBYTE)icb.inkey == ESCKEY) {
		close_group_code((Mugroup*)see_head(&vb.screen->gstack), Err_abort);
		return 1;
	}

	return check_toggle_menu();
}

int cluster_count(void)
{
	return vs.buns[vs.use_bun].bun_count;
}

UBYTE* cluster_bundle(void)
{
	return vs.buns[vs.use_bun].bundle;
}

/* Load the screen's colour map, then show it.  (DOS waited for the
 * vertical blank first; here the sync presents, so it has to come after
 * the load or a frame shows the new picture in the old colours.) */
void see_cmap(void)
{
	pj_cmap_load(vb.screen, vb.screen->wndo.cmap);
	wait_sync();
}

/* functions to scale and unscale resolution independent variables
 * in the Vsettings */

/* scales a Vscoor to get the reltoscaled coordinates for a value */
SHORT uscale_vscoor(Vscoor vcoor, SHORT relto)
{
	double tcoor;

	tcoor = ((double)vcoor);
	tcoor /= ((double)VS_MAXCOOR);
	tcoor *= ((double)(relto));
	return ((SHORT)ceil(tcoor - .5));
}

/* scales a coordinate to give a vs.coor varying between -VS_MAXCOOR
 * to VS_MAXCOOR coor may vary from -relto*2 to relto*2 */
Vscoor scale_vscoor(SHORT coor, SHORT relto)
{
	double tcoor;

	tcoor = ((double)VS_MAXCOOR);
	tcoor /= ((double)(relto));
	tcoor *= ((double)coor);
	tcoor = ceil(tcoor);
	if (tcoor > VS_MAXCOOR * 2) {
		/* overflow */
		return VS_MAXCOOR * 2;
	}
	if (tcoor < -(VS_MAXCOOR * 2)) { /* underflow */
		return -VS_MAXCOOR * 2;
	}
	return (SHORT)tcoor;
}

/* scaled field offset tables for fields to scale
 * organized as:
 *	(offset of vs Vcoor field) (offset of vl field) sizeof(vl field)
 * terminated by a -1 */

#define INITOSENT(vsfld, vlfld) \
	OFFSET(Vsettings, vsfld), OFFSET(Vlcb, vlfld), sizeof(MEMBER(Vlcb, vlfld))

/* penwndo width relative fields */
static SHORT fliwin_width_rel[] = {INITOSENT(flicentx, flicent.x),    INITOSENT(gridx, grid.x),
								   INITOSENT(gridw, grid.width),      INITOSENT(rgcx, rgc.x),
								   INITOSENT(expand_x, expand_pos.x), -1};

static SHORT fliwin_height_rel[] = {INITOSENT(flicenty, flicent.y),    INITOSENT(gridy, grid.y),
									INITOSENT(gridh, grid.height),     INITOSENT(rgcy, rgc.y),
									INITOSENT(expand_y, expand_pos.y), -1};

static SHORT screen_width_rel[] = {INITOSENT(quickcentx, quickcent.x),
								   INITOSENT(zwincentx, zwincent.x), INITOSENT(zwinw, zwinw), -1};

static SHORT screen_height_rel[] = {INITOSENT(quickcenty, quickcent.y),
									INITOSENT(zwincenty, zwincent.y), INITOSENT(zwinh, zwinh), -1};
static SHORT flidiag_rel[] = {INITOSENT(rgr, rgr), -1};

#undef INITOSENT

static void vs_uscaleum(SHORT* tab, SHORT relto)
{
	void* vlroot = &vl;
	void* vsroot = &vs;
	SHORT usval;

	while (*tab >= 0) {
		usval = uscale_vscoor(*(Vscoor*)OPTR(vsroot, tab[0]), relto);
		if (tab[2] == sizeof(BYTE)) {
			*((BYTE*)OPTR(vlroot, tab[1])) = usval;
		} else if (tab[2] == sizeof(SHORT)) {
			*((SHORT*)OPTR(vlroot, tab[1])) = usval;
		} else if (tab[2] == sizeof(LONG)) {
			*((LONG*)OPTR(vlroot, tab[1])) = usval;
		}
		tab += 3;
	}
}

/* this must be called any time the resolution of the fli-window or the
 * screen is changed */
void reres_settings(void)
{
	vl.flidiag_scale = (vb.pencel->width + vb.pencel->height) * 2;
	vs_uscaleum(screen_width_rel, vb.screen->wndo.width);
	vs_uscaleum(screen_height_rel, vb.screen->wndo.height);
	vs_uscaleum(fliwin_width_rel, vb.pencel->width);
	vs_uscaleum(fliwin_height_rel, vb.pencel->height);
	vs_uscaleum(flidiag_rel, vl.flidiag_scale);
}

typedef struct qkmove {
	SHORT ox, oy;
	Menuhdr* mh;
} Qkmove;

static void init_qkmove(Qkmove* qk, Button* b)
{
	qk->mh = get_button_hdr(b);
	qk->ox = qk->mh->x;
	qk->oy = qk->mh->y;
}

static void finish_qkmove(Qkmove* qk)
{
	vl.quickcent.x = qk->mh->x + (qk->mh->width / 2); /* for now same width */
	if (qk->mh == &quick_menu) {
		vl.quickcent.y = quick_menu.y + (quick_menu.height / 2);
	} else {
		vl.quickcent.y += qk->mh->y = qk->oy;
		menu_to_quickcent(&quick_menu);
	}
	vs.quickcentx = scale_vscoor(vl.quickcent.x, vb.screen->wndo.width);
	vs.quickcenty = scale_vscoor(vl.quickcent.y, vb.screen->wndo.height);
}

void mb_quickmenu_to_bottom(Button* b)
{
	Qkmove sqk;

	init_qkmove(&sqk, b);
	mb_menu_to_bottom(b);
	finish_qkmove(&sqk);
}

void mb_move_quickmenu(Button* b)
{
	Qkmove sqk;

	init_qkmove(&sqk, b);
	mb_clipmove_menu(b, NULL);
	finish_qkmove(&sqk);
}

void menu_to_quickcent(Menuhdr* mh)
{
	menu_to_point(vb.screen, mh, vl.quickcent.x, vl.quickcent.y);
}

void save_undo(void)
{
	pj_blitrect(vb.pencel, 0, 0, undof, 0, 0, undof->width, undof->height);
	pj_cmap_copy(vb.pencel->cmap, undof->cmap);
}

void zoom_unundo(void)
{
	pj_blitrect(undof, 0, 0, vb.pencel, 0, 0, vb.pencel->width, vb.pencel->height);
	zoom_it();
	if (!cmaps_same(vb.pencel->cmap, undof->cmap)) {
		pj_cmap_copy(undof->cmap, vb.pencel->cmap);
		see_cmap();
	}
}

void swap_undo(void)
{
	swap_pencels(undof, vb.pencel);
	if (!cmaps_same(vb.pencel->cmap, undof->cmap)) {
		see_cmap();
		do_color_redraw(NEW_CMAP);
	}
	zoom_it();
	dirties();
}

/* Default vl.undoit: step back through the global undo stack. */
void stack_undo(void)
{
	undo_perform();
}

/* True redo (reverses the last undo).  Like undo, only active while the
 * global stack is the installed undo handler; modal modes disable it. */
void menu_doredo_undo(void)
{
	if (vl.undoit == stack_undo) {
		redo_perform();
	}
}

/* undo called from menus */
void menu_doundo(void)
{
	if (vl.undoit != NULL) {
		(*vl.undoit)();
	}
}

bool check_undo_key(void)
{
	if (hit_undo_key()) {
		menu_doundo();
		return true;
	}
	return false;
}

/* redo called from menus */
void menu_doredo(void)
{
	if (vl.redoit != NULL) {
		(*vl.redoit)();
	}
}

/* Restore the frame from the flic as one undo step. */
void restore_undoable(void)
{
	undo_begin(UNDO_FRAME);
	restore();
}

void restore(void)
{
	save_undo();
	fli_abs_tseek(vb.pencel, vs.frame_ix);
	see_cmap();
	zoom_it();
	dirty_frame = 0;
}

void init_seq(void)
{
	vs.frame_ix = 0;
	pj_clear_rast(vb.pencel);
	see_cmap();
}

void kill_seq(void)
{
	flx_clear_olays();
	save_undo();
	init_seq();
	empty_tempflx(1);
	vs.bframe_ix = 0; /* back frame buffer no good now */
	flx_draw_olays();
}

void flush_tempflx(void)
{
	scrub_cur_frame();
	flush_tflx();
}

void hide_mp(void)
{
	fliborder_off();
	stack_hide_cgroup(vb.screen);
}

void show_mp(void)
{
	if (stack_show_cgroup(vb.screen)) {
		fliborder_on();
	} else {
		fliborder_off();
	}
}

int interp_range(int c1, int c2, int i, int divi)
{
	if (divi == 1) {
		return c1;
	} else {
		divi -= 1;
	}

	return (c2 * i + c1 * (divi - i) + divi / 2) / divi;
}
