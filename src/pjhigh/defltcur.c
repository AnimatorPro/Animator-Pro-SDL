#include "present.h"
#include "ptrmacro.h"
#include "rastcurs.h"
#include "wndo.h"

/****** a staticly defined default crosshair cursor ******/

#define _ 0
#define B (CURS_MC0 + MC_BRIGHT)
#define M (CURS_MC0 + MC_BLACK)

static UBYTE xhair_pixels[] = {

	_, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, _, _,
	_, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _,
	_, _, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _,
	_, _, _, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, M,
	_, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _,
	_, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, B, B, B, B, B, M, _, _, _, _, _, M, B, B,
	B, B, B, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _,
	_, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, M, _, _, _, _, _, _, _, _, _, _,
	_, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, _, _, _,
	_, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _,
	_, _, _, B, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _,
	_, _, _, _, _, _, _, _, _, _, B, _, _, _, _, _, _, _, _, _,
};

#undef _
#undef B
#undef M


static Cursorcel _default_cursor;
#define XHOT 9
#define YHOT 9

/* A sprite, like the other standard cursors (see rastcurs.c). */
static void show_default_cursor(Cursorhdr* ch)
{
	(void)ch;
	pj_present_set_cursor_sprite(xhair_pixels, DFLT_CURS_WID, DFLT_CURS_HT, XHOT, YHOT, icb.cx,
								 icb.cy, 1);
}

static void hide_default_cursor(Cursorhdr* ch)
{
	(void)ch;
	pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
}

Rastcursor* get_default_cursor(void)
{
	static Rastcursor dcurs = {
		{show_default_cursor, hide_default_cursor, NULL}, &_default_cursor, NULL};

	_default_cursor.width = DFLT_CURS_WID;
	_default_cursor.height = DFLT_CURS_HT;
	_default_cursor.pdepth = 8;
	_default_cursor.aspect_dx = _default_cursor.aspect_dy = 1;
	pj_build_bytemap((Rasthdr*)&_default_cursor, (Raster*)&_default_cursor, xhair_pixels);
	_default_cursor.x = XHOT;
	_default_cursor.y = YHOT;
	return (&dcurs);
}
