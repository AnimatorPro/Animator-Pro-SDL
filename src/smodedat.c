/* smodedat.c - the script mode's panel.
 *
 * For now a title bar showing the mode's name: dragging moves the panel,
 * the close box ends the session. */

#include <string.h>

#include "jimk.h"
#include "menus.h"
#include "rastcurs.h"

void smode_menu_set_title(const char* title);

static char smode_title[32];

// clang-format off
static Button smode_title_sel = MB_INIT1(
	NONEXT,
	NOCHILD,
	310, 9, 5, 3, /* w,h,x,y */
	smode_title,
	see_titlebar,
	feel_titlebar,
	mb_menu_to_bottom,
	&tbg_moveclose, 0,
	NOKEY,
	0 /* flags */
	);
// clang-format on

Menuhdr smode_menu = MENU_INIT0(320, 15, 0, 0,              /* width, height, x, y */
								SMODE_MUID,                 /* id */
								PANELMENU,                  /* type */
								&smode_title_sel,           /* buttons */
								SCREEN_FONT,                /* font */
								&menu_cursor.hdr,           /* cursor */
								seebg_white,                /* seebg */
								NULL,                       /* dodata */
								NULL,                       /* domenu */
								(MBPEN | MBRIGHT | KEYHIT), /* ioflags */
								0,                          /* flags */
								NULL,                       /* procmouse */
								NULL,                       /* on_showhide */
								NULL                        /* cleanup */
);

void smode_menu_set_title(const char* title)
{
	strncpy(smode_title, title != NULL ? title : "", sizeof(smode_title) - 1);
	smode_title[sizeof(smode_title) - 1] = '\0';
}
