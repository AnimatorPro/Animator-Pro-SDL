#include "present.h"
#include "rastcurs.h"

/* The standard cursor is a sprite: the presentation step draws it over the
 * frame, last, through the UI table, so 251-255 show the menu colours, 250
 * the current colour, and 0 is transparent.  Nothing is written into the
 * screen, so nothing needs saving under it.  The cel is a bytemap, whose
 * rows are width bytes apart. */
static void set_sprite(Rastcursor* rc)
{
	Cursorcel* r = rc->cel;

	pj_present_set_cursor_sprite(r->hw.bm.bp[0], r->width, r->height, r->x, r->y, icb.cx, icb.cy,
								 1);
}

void show_rastcursor(Cursorhdr* rastcursor)
{
	set_sprite((Rastcursor*)rastcursor);
}

void hide_rastcursor(Cursorhdr* rastcursor)
{
	(void)rastcursor;
	pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
}

void move_rastcursor(Cursorhdr* rastcursor)
{
	set_sprite((Rastcursor*)rastcursor);
}
