#ifndef WNDO_H
#define WNDO_H

#ifndef STDTYPES_H
#include "stdtypes.h"
#endif

#ifndef _STDARG_H_INCLUDED
#include <stdarg.h>
#endif

#ifndef CMAP_H
#include "cmap.h"
#endif

#ifndef VERTICES_H
#include "vertices.h"
#endif

#ifndef RECTANG
#include "rectang.h"
#endif

#ifndef RASTCALL_H
#include "rastcall.h"
#endif

#ifndef VDEVICE_H
#include "vdevice.h"
#endif

#ifndef RCEL_H
#include "rcel.h"
#endif

#ifndef INPUT_H
#include "input.h"
#endif

#include "ptrmacro.h"
#include "wndobody.h"

/********  window structure *********/

#ifdef WNDO_INTERNALS

typedef union cliphead {
	struct {
		SHORT start, next;
	} r; /* r for range */
	union cliphead* nextfree;
} Cliphead;

#define STARTX(ch) ((((Cliphead*)ch) - 1)->r.start)
#define NEXTX(ch) ((((Cliphead*)ch) - 1)->r.next)

void* get_free_clip(Cliphead** freeclips);
void add_free_clip(Cliphead** freeclips, void* clip);

#endif /* WNDO_INTERNALS */

typedef void (*wndo_redraw_func)(struct wndo* w);

typedef struct wndo {
	RASTHDR_FIELDS; /* the common raster header for raster library
					 * note: the fields are a bit different than for a raster
					 * width and height are the width and height of the
					 * maximum window size. which is the same as the width
					 * and hight in the "behind" raster wndo->x and wndo->y
					 * are the x and y for the window port onto the screen
					 * and W_xmax and W_ymax (in wndo->body)
					 * are the maximums for this port arranged such that
					 * w->x, w->y, w->W_xmax, w->W_ymax form a "Cliprect"
					 * structure for the window port. Yet w->width and
					 * w->height are referenced to the "behind" size
					 * so that raster clips clip to this size.
					 * All drawing ops done in the window have their origin
					 * 0,0 at the w->behind.x and w->behind.y
					 * the x and y offset for the actual window, not the port
					 * are found in wndo->behind.x wndo->behind.y
					 * wndo->behind.width and w->behind.height are redundant
					 * with w->width and w->height and are for the sake of the 					  *
					 * raster libraries */


	/* window body: this MUST be the size of a Rastbody  so that it is compatable
	 * with an Rcel see rcel.h and the CEL_FIELDS following will be in the
	 * right spot */

#define W_xmax body.wb.xmax
#define W_ymax body.wb.ymax
#define W_node body.wb.node
#define W_screen body.wb.screen

	union {
		struct wndobody wb;

		/* an Rcel is a raster followed by CEL_FIELDS */
		char pad[sizeof(Rastbody)];
	} body;

	CEL_FIELDS; /* colormap etc for cel compatability */

	SHORT userid;            /* user id field for use outside of window system */
	USHORT ioflags;          /* ioflags for what io to cause calls to doit */
	int (*doit)(void* wndo); /* returns non 0 if ate initial key input
							  * function to call when directing input */

	/* cliping and backup raster control */

	USHORT flags;
	SHORT W_rastid;             /* raster id for this window rasts[W_rastid] == &behind */
	Raster** rasts;             /* pointers to (behind) rasters for windows
								 * entry [0] is a pointer to the viscel raster
								 * or the one for wscreen.wndo this is
								 * "owned by the Wscreen.wndo */
	Raster behind;              /* backup raster containing items behind window */
	UBYTE** ydots;              /* one y dot id list pointer for each x of window */
	union cliphead* free_ydots; /* unused ydotlists */
	SHORT* vchanges;            /* one short pointing to next y of vertical change
								 * for each y value */
	SHORT onerast;              /* for the special libraries is the one raster
								 * window written to if the library is the onerast
								 * or one offset rast library set by build_all_clips() */
	SHORT mc_csetid;            /* color set id for last redraw */
	wndo_redraw_func redraw;    /* function to redraw the menucolor
								 * items in a window */
	Cursorhdr* cursor;
	procmouse_func procmouse; /* process mouse within c_input() */
	void* doit_data;          /* data pointer for doit function */
	LONG for_the_futcha[1];
} Wndo;

STATIC_ASSERT(wndo, POSTOSET(Wndo, W_ymax) - OFFSET(Wndo, x) == 8);
STATIC_ASSERT(wndo, OFFSET(Wndo, cmap) == OFFSET(Rcel, cmap));

#define WNDO_MUCOLORS 0x0001 /* this window wants to use the menucolors */
#define WNDO_HIDDEN 0x0002   /* window is in "hidden state" */
#define WNDO_UICLASS 0x0010  /* drawing in this window writes UI-class pixels */
#define WNDO_BACKDROP                                     \
	0x0004 /* window is a backdrop window that does not   \
			* save screen behind it and may not be opened \
			* in from of a non backdrop window */

/* menu group node used by menu system */

typedef struct mugroup {    /* used only by menu system but part of screen */
	Dlnode snode;           /* node for stack */
	Dlheader menuhdrs;      /* list of menus in group */
	struct wscreen* screen; /* screen group attached to */
	LONG retcode;           /* return code from last menu close or group close */
	SHORT num_menus;        /* number of menus in this group */
	SHORT non_hidden;       /* number of non hidden menus in this group */
	USHORT flags;           /* allways */
	SHORT hmpcnt;           /* count for hide stack */
	struct button* tabnext; /* used for entry field tabbing */
	LONG unused[3];
} Mugroup;

/* menu group flags values */

#define MUG_REQUESTOR 0x0001 /* this is a requestor group */

/* structure for menu scaling. For now our menus are based on a root scale
 * of 320 X 200 this may be changed later */

typedef struct rscale {
	SHORT xscalep, xscaleq; /* Scale factors for x. Scale = p/q */
	SHORT yscalep, yscaleq;
} Rscale;

/* The big screen to put windows on that can itself be used as a window */

typedef struct wscreen {
	Wndo wndo; /* the actual full screen window so the first field
				* so screen itself is a clipped window raster */

	Vdevice* dispvd; /* display raster driver */
	Vdevice* wndovd; /* window backup raster driver */

	/* two cels !! these are swapped (not supported) Nice to fantasize
	 * in the double buffered mode */

	Rcel* viscel; /* the visible cel */
	Rcel* offcel; /* the off screen */

	USHORT max_wins; /* maxumum number of windows this screen can have */
	USHORT num_wins; /* current number of open windows */
	Dlheader wilist; /* window list head is top window tail bottom */

	struct vfont* mufont; /* default font for menus and textboxes */

	USHORT flags; /* allways */

	/* menu colors: fixed indices into the UI table, which shows them in the
	 * colors of mc_ideals whatever the picture's palette */

#define FIRST_MUCOLOR (251) /* first one we'll use */
#define NUM_MUCOLORS 5      /* number of managed menu colors */

	Pixel mc_colors[NUM_MUCOLORS];  /* FIRST_MUCOLOR... in order */
	Rgb3 mc_lastrgbs[NUM_MUCOLORS]; /* palette colors scripts see as menu colors */
	Rgb3* mc_ideals;                /* the menu colors */
	SHORT mc_csetid;                /* id number for current color set */
	struct wndo* wait_box;          /* "please wait" window if present */
	UBYTE bbevel;                   /* bevel for rounded buttons */
	UBYTE is_hires;                 /* Width bigger than 500? */
	Rectangle last_req_pos;         /* last requestor position */
	SHORT unused0[1];
	Cursorhdr* menu_cursor; /* default cursor for opening menus */
	Cursorhdr* cursor;      /* default cursor for opening windows */

	/* stuff added for exclusive use by menu system ignored by window library */

#ifdef WNDO_INTERNALS
#define WS_FIRST_MENUFIELD group0
#endif /* WNDO_INTERNALS */

	Mugroup group0;    /* The default group not on stack */
	Dlheader gstack;   /* a stack of groups, the head is the
						* group in the current input loop */
	SHORT glevel;      /* number of groups in stack
						* bottom level is 1 */
	Rscale menu_scale; /* scaleing for scaled menus */

} Wscreen;

/* wscreen flags values same as window flags */

#define WS_MUCOLORS WNDO_MUCOLORS /* enable use of menucolors */

/* unique flags to screen */

#define WS_NOMENUS                                   \
	0x4000 /* in init flags don't allocate menu part \
			* starting with WS_FIRST_MENUFIELD       \
			* in screen flags "its not a menu screen" */


/* menu color numbers */

#define MC_BLACK 0
#define MC_GREY 1
#define MC_WHITE 2
#define MC_BRIGHT 3
#define MC_RED 4

/* mucolors.c: menu colours.  mc_colors[] are the fixed indices 251-255 and
 * are shown through the UI table (present.h) in the colours of mc_ideals. */

/* The palette indices a script was given as menu colours before the UI
 * table: the closest to each ideal, or, if those five cannot be told apart,
 * the closest with each forced to a different index. */
void mc_legacy_indices(const Cmap* cmap, const Rgb3* ideals, Pixel out[NUM_MUCOLORS]);

/* wndolib.c: the classes of width pixels of w's row y from x, as w's reads
 * see them (from the screen or a window's backing store); PJ_CLASS_PIC
 * where the raster read carries none.  Unclipped. */
void wndo_get_class_hseg(Wndo* w, UBYTE* cls, Coor x, Coor y, Ucoor width);

/* What a legacy reader (a script reading the physical screen, a picture
 * file) gets: buf holds width pixels just read from r's row y starting at x;
 * each that is UI class becomes the palette index it was drawn in before the
 * UI table: a menu colour the closest index (mc_legacy_indices, for the
 * presented screen's palette now), 250 the current colour.  Other pixels,
 * and the parts of the row off r, are left alone.  r is a window, a tagged
 * raster or any other raster (which has no UI pixels). */
void mc_flatten_read(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor width);

/* Can the five colours be told apart (menu red excepted)? */
bool mc_rgbs_visible(const Rgb3* rgbs);

/* The UI table for picture palette pic: pic itself, with 251-255 the menu
 * colours and 250 pic[ccolor]. */
void mc_build_ui_table(const uint32_t pic[256], const Rgb3* ideals, Pixel ccolor,
					   uint32_t out[256]);

/* Where the current colour lives, for entry 250 (NULL: entry 250 mirrors
 * the palette). */
void mc_track_ccolor(const Pixel* pccolor);

/* Rebuild the UI table from the presented palette if anything it depends on
 * changed.  Also run by the presentation step before every frame. */
void mc_refresh_ui_table(Wscreen* s);

/* these can be used as field names on a wscreen */

#define SBLACK mc_colors[MC_BLACK]
#define SGREY mc_colors[MC_GREY]
#define SWHITE mc_colors[MC_WHITE]
#define SBRIGHT mc_colors[MC_BRIGHT]
#define SRED mc_colors[MC_RED]

/* input structure to open_wndo() */

typedef struct wndoinit {
	RECT_FIELDS;      /* x,y,widht,height */
	SHORT maxw, maxh; /* maximum width and height f bigger than above wil use
					   * otherwise will take width and height as max */
	void* screen;     /* screen to attach window to */
	Wndo* over;       /* the window to install this one under when opened
					   * NULL or a window not opened on the screen
					   * is to install window on top of the rest */
	USHORT flags;
	SHORT extrabuf;    /* extra data buffer to allocate and append to window
						* when opening for user data area it will start at
						* window + 1 */
	Cursorhdr* cursor; /* cursor for window */
} WndoInit;

/* NOTE: flags WNDO_MUCOLORS and WNDO_HIDDEN are installed in the
 * wi->flags variable to request menucolors for window and open it in the
 * hidden state.
 * WNDO_BACKDROP is to open the window as a backdrop window in which case
 * over will be ignored */

/* flags unique to wndoinit */

#define WNDO_NOCLEAR 0x8000 /* do not clear window when opening */


#define WNDO_MINHEIGHT 2 /* smallest we allow */
#define WNDO_MINWIDTH 2  /* smallest we allow */

#define MAX_WNDOS                                    \
	20 /* the largest number of windows one can open \
		* for a screen including the screen window */

typedef struct wscrinit {
	USHORT flags;    /* we of course need one of theese in everything */
	USHORT max_wins; /* maximum number of windows to allow on screen
					  * including the screen window (backdrops are
					  * subsumed by the screen wndo and are only limited
					  * by available memory) at least 1 */
	Rcel* cel_a;     /* cel for initial on screen cel */
	Rcel* cel_b;     /* cel for off screen cel */

	Vdevice* disp_driver; /* driver used for display rasters */
	Vdevice* wndo_driver; /* driver used for window backup rasters if left
						   * NULL will use ram driver by default */
	Cursorhdr* cursor;    /* initial cursor for screen */
} WscrInit;

/* flags for WscrInit */


/* screen things */

Errcode open_wscreen(Wscreen** ps, WscrInit* si);
void close_wscreen(Wscreen* s);
void set_ext_cel(Wscreen* s, Rcel** ext_cel);

extern void set_new_mucolors(Rgb3* new_ideals, Wscreen* s);

/* While base is set, UI table entries 0-249 show base (XRGB) rather than
 * the picture palette; 250-255 stay the current colour and the menu
 * colours.  NULL returns them to the palette.  For a screen that draws its
 * own colours as UI pixels (the Media Shelf's colour cube); the picture
 * palette is never touched. */
void mc_set_ui_base(const uint32_t base[256]);

/* wscreen.c: the first screen opened presents its menu colors */
void mc_attach_ui_table(Wscreen* s);
void mc_detach_ui_table(Wscreen* s);

extern void box_diag_corner(void* rast, int x, int y, int w, int h, int color, int bevel);

extern void diag_inside(void* rast, int x, int y, int w, int h, int color, int bevel);

/* textbox "takeover" requestor things */

#define TBOX_MAXCHOICES 5
extern void enable_textboxes(void);
extern int disable_textboxes(void);

Errcode tboxf(Wscreen* s, char* fmt, va_list args);
Errcode tboxf_choice(Wscreen* s, char* formats, char* text, va_list args, char** choices,
					 char* extratext);
Errcode va_wait_wndo(Wscreen* screen, char* wait_str, char* formats, char* fmt, va_list args);
void cleanup_wait_wndo(Wscreen* s);


/* layer window things */

Errcode open_wndo(Wndo** pw, WndoInit* wi);
void _close_wndo(Wndo* w);
void close_wndo(Wndo* w);
bool reposit_wndo(Wndo* w, Rectangle* newpos, Short_xy* oset);
Errcode move_rear_wndo(Wndo* w, void (*clipit)(Rectangle* r));
bool ptin_wndo(Wndo* w, SHORT x, SHORT y);
bool wndo_dot_visible(Wndo* w, Coor x, Coor y);
/* One byte per pixel of w's row y (out holds w->width): non-zero where
 * the pixel is on screen, as wndo_dot_visible() says.  All zero for a row
 * off the window. */
void wndo_visible_row(Wndo* w, Coor y, UBYTE* out);
bool curson_wndo(Wndo* w);
bool mouseon_wndo(Wndo* w);
void redraw_wndo(Wndo* w);

/* set, save and restore icb input state for a window */

extern void set_wndo_cursor(Wndo* w, Cursorhdr* ch);
extern void load_wndo_mouset(Wndo* w);
extern void load_wndo_iostate(Wndo* w);
extern bool marqmove_wndo(Wndo* w, Rectangle* bclip);

typedef struct Wiostate {
	Mouset mset;
	procmouse_func procmouse;
	Cursorhdr* cursor;
	Wndo* iowndo;
} Wiostate;

extern void save_wiostate(Wiostate* ios);
extern void rest_wiostate(Wiostate* ios);

/* flags used in icb.wflags */

#define IWF_TBOXES_OK 0x0001 /* text boxes allowed */

void get_requestor_position(Wscreen* ws, SHORT width, SHORT height, Rectangle* pos);
extern void cancel_reqpos(Wscreen* screen);

#ifdef WNDO_INTERNALS

#define SCREEN_RASTID 0
#define NULL_RASTID 1
#define FIRST_OPENRASTID 2

struct rastlib;

extern struct rastlib* get_window_lib(void);   /* multi clip lib */
extern struct rastlib* get_wndo_r1lib(void);   /* one raster lib */
extern struct rastlib* get_wndo_r1oslib(void); /* one raster offset lib */

void free_init_ydots(Wndo* w);
void build_all_clips(Wscreen* ws, USHORT full_update);

/* wndolib.c: the class drawing in w writes (tagrast.h): PJ_CLASS_UI for a
 * WNDO_UICLASS window, PJ_CLASS_PIC otherwise. */
int wndo_class(const Wndo* w);

/* Run stmt, a drawing call into window w, in w's class unless a caller's
 * class scope is open (pj_class_default_enter; include tagrast.h), and counted
 * as a screen write (pj_present_screen_written; include present.h). */
#define WNDO_CLASSED(w, stmt)                                         \
	do {                                                              \
		int wndo_prev_class_ = pj_class_default_enter(wndo_class(w)); \
		pj_present_screen_written();                                  \
		stmt;                                                         \
		pj_class_default_leave(wndo_prev_class_);                     \
	} while (0)

#endif /* WNDO_INTERNALS */

#endif /* WNDO_H */
