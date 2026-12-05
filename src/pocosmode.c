/*****************************************************************************
 * pocosmode.c - the "Script Mode" Poco library: builtins with which a script
 * defines a full-screen mode of its own (see smode.h).
 ****************************************************************************/

#include <limits.h>
#include <string.h>

#include "errcodes.h"
#include "jimk.h"
#include "pocolib.h"
#include "qpoco.h"
#include "rastcurs.h"
#include "smode.h"
#include "tagrast.h"
#include "vpmenus.h"
#include "wndo.h"

/* Must follow every header that still declares the old global. */
#include "ani_builtin_err.h"

/**** UI colour values ****/

bool smode_is_ui_color(int color)
{
	return (color & ~0xff) == SMODE_UI_COLOR;
}

int smode_ui_color_index(const struct cmap* cmap, int color)
{
	Pixel legacy[NUM_MUCOLORS];
	int index = color & 0xff;

	if (index < FIRST_MUCOLOR || index >= FIRST_MUCOLOR + NUM_MUCOLORS || vb.screen == NULL ||
		vb.screen->mc_ideals == NULL) {
		return index;
	}
	if (cmap == NULL) {
		cmap = vb.pencel->cmap;
	}
	mc_legacy_indices(cmap, vb.screen->mc_ideals, legacy);
	return legacy[index - FIRST_MUCOLOR];
}

bool smode_ui_color_begin(void* dest, int* color)
{
	const Cmap* cmap;

	if (!smode_is_ui_color(*color)) {
		return false;
	}
	if (dest == (void*)vb.screen && (void*)vb.pencel != dest) {
		*color &= 0xff;
		pj_class_push(PJ_CLASS_UI);
		return true;
	}
	if (dest == (void*)vb.screen) {
		cmap = vb.screen->viscel->cmap; /* the flic fills the screen */
	} else {
		cmap = ((Rcel*)dest)->cmap;
	}
	*color = smode_ui_color_index(cmap, *color);
	return false;
}

/*****************************************************************************
 * void GetUIColors(int *black, int *grey, int *light, int *bright, int *red)
 *	The menu colours as UI colour values (SMODE_UI_COLOR | 251..255), which
 *	the colour-taking Screen builtins draw in the exact menu colour on the
 *	physical screen and in the closest palette index anywhere else.
 ****************************************************************************/
static void po_get_ui_colors(int* black, int* grey, int* light, int* bright, int* red)
{
	if (black == NULL || grey == NULL || light == NULL || bright == NULL || red == NULL) {
		builtin_err = Err_null_ref;
		return;
	}
	*black = SMODE_UI_COLOR | (FIRST_MUCOLOR + MC_BLACK);
	*grey = SMODE_UI_COLOR | (FIRST_MUCOLOR + MC_GREY);
	*light = SMODE_UI_COLOR | (FIRST_MUCOLOR + MC_WHITE);
	*bright = SMODE_UI_COLOR | (FIRST_MUCOLOR + MC_BRIGHT);
	*red = SMODE_UI_COLOR | (FIRST_MUCOLOR + MC_RED);
}

/*****************************************************************************
 * ErrCode EnterMode(char *name, int flags)
 *	Ask for a mode.  Only recorded: the session opens after main returns
 *	successfully.
 ****************************************************************************/
static Errcode po_enter_mode(char* name, int flags)
{
	return smode_request(name, (unsigned)flags);
}

/*****************************************************************************
 * Boolean InMode(void)
 ****************************************************************************/
static int po_in_mode(void)
{
	return smode_active() ? 1 : 0;
}

/*****************************************************************************
 * void ExitMode(int code)
 *	Close the session once the current callback returns.
 ****************************************************************************/
static void po_exit_mode(int code)
{
	smode_request_exit(code);
}

/*****************************************************************************
 * void ModeRestart(char *arg)
 *	Close the session, then run main(2, {script, arg}) again.
 ****************************************************************************/
static void po_mode_restart(char* arg)
{
	smode_request_restart(arg);
}

/*****************************************************************************
 * void ModeInvalidate(int dirty)
 *	Queue SMODE_DIRTY_* bits; mode_refresh gets them once the current event
 *	is over.  The host sets no bits for a script's own drawing: this is how
 *	a script says it changed the pixels or the colour map.  Where it drew is
 *	not known, so the native view service hears of the whole pencel.
 ****************************************************************************/
static void po_mode_invalidate(int dirty)
{
	if ((unsigned)dirty & SMODE_DIRTY_PIXELS) {
		smode_texture_changed(NULL);
	}
	smode_invalidate((unsigned)dirty);
}

/*****************************************************************************
 * void ModeSetChecked(int id, Boolean on)
 *	Asterisk on the menu bar item id (its text starts with a space for it).
 ****************************************************************************/
static void po_mode_set_checked(int id, int on)
{
	smode_set_checked(id, on != 0);
}

/*****************************************************************************
 * void ModeSetDisabled(int id, Boolean off)
 *	Grey out the menu bar item id.
 ****************************************************************************/
static void po_mode_set_disabled(int id, int off)
{
	smode_set_disabled(id, off != 0);
}

/*****************************************************************************
 * void ModeSetButton(int id, Boolean on)
 *	Highlight panel button id (1-8).
 ****************************************************************************/
static void po_mode_set_button(int id, int on)
{
	smode_panel_set_button(id, on != 0);
}

/*****************************************************************************
 * void ModeSetButtonDisabled(int id, Boolean off)
 ****************************************************************************/
static void po_mode_set_button_disabled(int id, int off)
{
	smode_panel_set_button_disabled(id, off != 0);
}

/*****************************************************************************
 * ErrCode ModeString(char *key, char *buf, int size)
 *	Text of key in "NameString <mode>_text" of the companion .mu.  Returns
 *	its length, or an error with buf holding as much as fitted.
 ****************************************************************************/
static Errcode po_mode_string(char* key, char* buf, int size)
{
	if (key == NULL || buf == NULL) {
		return Err_null_ref;
	}
	return smode_string(key, buf, size);
}

/*****************************************************************************
 * void ModeStatus(char *text)
 *	The panel's status line.
 ****************************************************************************/
static void po_mode_status(char* text)
{
	if (smode_active()) {
		smode_panel_set_status(text);
	}
}

/*****************************************************************************
 * ErrCode ModeUndoStep(void)
 *	Make what the current callback draws from here on one undo step.  An
 *	error outside a mode's callback, or if the snapshot failed (then leave
 *	the frame alone).
 ****************************************************************************/
static Errcode po_mode_undo_step(void)
{
	return smode_undo_step();
}

/*****************************************************************************
 * void ModeUndo(void)
 * void ModeRedo(void)
 *	Undo or redo as Home's Undo and Redo do, once the callback returns.
 *	Under MODE_UNDO_LIVE only; an error outside a mode's callback.
 ****************************************************************************/
static void po_mode_undo(void)
{
	Errcode err = smode_request_undo(false);

	if (err < Success) {
		builtin_err = err;
	}
}

static void po_mode_redo(void)
{
	Errcode err = smode_request_undo(true);

	if (err < Success) {
		builtin_err = err;
	}
}

/*****************************************************************************
 * void ModeSetLayout(int layout)
 *	MODE_LAYOUT_NONE, _TEXTURE, _PROXY or _SPLIT: close the views and open
 *	the layout's.  An unknown layout is an error.
 ****************************************************************************/
static void po_mode_set_layout(int layout)
{
	Errcode err;

	if (!smode_active()) {
		return;
	}
	if ((err = smode_set_layout(layout)) < Success) {
		builtin_err = err;
	}
}

/*****************************************************************************
 * int ModeGetLayout(void)
 ****************************************************************************/
static int po_mode_get_layout(void)
{
	return smode_layout();
}

/*****************************************************************************
 * int ModeViewAt(int screen_x, int screen_y)
 *	The view under a screen point, or -1.
 ****************************************************************************/
static int po_mode_view_at(int x, int y)
{
	return smode_view_at(x, y);
}

/*****************************************************************************
 * void ModeGetViewRect(int view, int *x, int *y, int *w, int *h)
 *	The view's window on the screen; all zero if it is not open.
 ****************************************************************************/
static void po_mode_get_view_rect(int view, int* x, int* y, int* w, int* h)
{
	Rectangle r;

	if (x == NULL || y == NULL || w == NULL || h == NULL) {
		builtin_err = Err_null_ref;
		return;
	}
	smode_view_rect(view, &r);
	*x = r.x;
	*y = r.y;
	*w = r.width;
	*h = r.height;
}

/*****************************************************************************
 * void ModeSetTextureZoom(int scale, int src_x, int src_y)
 *	The texture view's scale (1 to 16) and the picture pixel at its top
 *	left.  A scale out of range is an error.
 ****************************************************************************/
static void po_mode_set_texture_zoom(int scale, int src_x, int src_y)
{
	Errcode err;

	if (!smode_active()) {
		return;
	}
	if ((err = smode_set_texture_zoom(scale, src_x, src_y)) < Success) {
		builtin_err = err;
	}
}

/*****************************************************************************
 * void ModeGetTextureZoom(int *scale, int *src_x, int *src_y)
 *	What the texture view shows: the source as kept inside the picture.
 ****************************************************************************/
static void po_mode_get_texture_zoom(int* scale, int* src_x, int* src_y)
{
	if (scale == NULL || src_x == NULL || src_y == NULL) {
		builtin_err = Err_null_ref;
		return;
	}
	smode_texture_zoom(scale, src_x, src_y);
}

/*****************************************************************************
 * void ModeSetPaint(int view, Boolean enabled)
 *	May a pen-down in the view run the current tool?  If not, every
 *	pen-down in it goes to mode_click.
 ****************************************************************************/
static void po_mode_set_paint(int view, int enabled)
{
	Errcode err;

	if ((err = smode_set_paint(view, enabled != 0)) < Success) {
		builtin_err = err;
	}
}

/*****************************************************************************
 * void ModeRedraw(int view)
 *	Redraw the view now.  A view that is not open is left alone.
 ****************************************************************************/
static void po_mode_redraw(int view)
{
	if (smode_redraw(view) == Err_bad_input) {
		builtin_err = Err_bad_input;
	}
}

/*****************************************************************************
 * int GetModifiers(void)
 *	MODE_SHIFT, MODE_CTRL and MODE_ALT of the current input.
 ****************************************************************************/
static int po_get_modifiers(void)
{
	return smode_modifiers();
}

/*****************************************************************************
 * void ModeGetCursor(int *x, int *y)
 *	The cursor's position on the screen, whatever window it is over (for
 *	ModeViewAt from mode_key).
 ****************************************************************************/
static void po_mode_get_cursor(int* x, int* y)
{
	if (x == NULL || y == NULL) {
		builtin_err = Err_null_ref;
		return;
	}
	*x = icb.sx;
	*y = icb.sy;
}

/*****************************************************************************
 * int ModePaintRefused(void)
 *	From mode_click: why this pen-down did not paint.  MODE_REFUSED_NONE
 *	when it was not refused (a modifier held, paint off for the view);
 *	MODE_REFUSED_INK when the current ink cannot paint in the view (Scrape
 *	in the 3D view); MODE_REFUSED_SURFACE when nothing under the pen may be
 *	painted.  MODE_REFUSED_NONE outside mode_click.
 ****************************************************************************/
static int po_mode_paint_refused(void)
{
	return smode_paint_refused();
}

/*****************************************************************************
 * Boolean Qsize(int *width, int *height, int min, int max, char *title)
 *	A width and height, each min .. max, from a panel like the flic format
 *	menu (256, 512 and 1024 square presets that fall within min .. max,
 *	number fields with sliders, Set Size and Cancel).  *width and *height are the
 *	starting values and receive the answer.  FALSE if cancelled.
 ****************************************************************************/
static int po_qsize(int* width, int* height, int min, int max, char* title)
{
	SHORT w, h;
	Errcode err;
	bool mouse_was_on;

	if (width == NULL || height == NULL) {
		return (builtin_err = Err_null_ref);
	}
	if (min < 1 || max > SHRT_MAX || min > max) {
		return (builtin_err = Err_parameter_range);
	}
	if (title == NULL) {
		title = "";
	}
	{
		Po_request req;
		int answer, aw = *width, ah = *height;

		memset(&req, 0, sizeof(req));
		req.kind = PO_REQ_SIZE;
		req.text = title;
		req.number = &aw;
		req.number2 = &ah;
		req.min = min;
		req.max = max;
		answer = po_requester_hook_answer(&req);
		if (answer >= 0) {
			if (answer == 0) {
				return false;
			}
			*width = aw < min ? min : aw > max ? max : aw;
			*height = ah < min ? min : ah > max ? max : ah;
			return true;
		}
	}
	w = (SHORT)(*width < min ? min : *width > max ? max : *width);
	h = (SHORT)(*height < min ? min : *height > max ? max : *height);
	mouse_was_on = show_mouse();
	err = go_qsize_menu(&w, &h, (SHORT)min, (SHORT)max, title);
	if (!mouse_was_on) {
		hide_mouse();
	}
	if (err < Success) {
		return false;
	}
	*width = w;
	*height = h;
	return true;
}

static const Lib_proto po_smode_protos[] = {
	{po_enter_mode, "ErrCode EnterMode(char *name, int flags);"},
	{po_in_mode, "Boolean InMode(void);"},
	{po_exit_mode, "void    ExitMode(int code);"},
	{po_mode_restart, "void    ModeRestart(char *arg);"},
	{po_mode_invalidate, "void    ModeInvalidate(int dirty);"},
	{po_mode_set_checked, "void    ModeSetChecked(int id, Boolean on);"},
	{po_mode_set_disabled, "void    ModeSetDisabled(int id, Boolean off);"},
	{po_mode_set_button, "void    ModeSetButton(int id, Boolean on);"},
	{po_mode_set_button_disabled, "void    ModeSetButtonDisabled(int id, Boolean off);"},
	{po_mode_string, "ErrCode ModeString(char *key, char *buf, int size);"},
	{po_mode_status, "void    ModeStatus(char *text);"},
	{po_mode_undo_step, "ErrCode ModeUndoStep(void);"},
	{po_get_ui_colors, "void    GetUIColors(int *black, int *grey, int *light, int *bright, int *red);"},
	{po_mode_set_layout, "void    ModeSetLayout(int layout);"},
	{po_mode_get_layout, "int     ModeGetLayout(void);"},
	{po_mode_view_at, "int     ModeViewAt(int screen_x, int screen_y);"},
	{po_mode_get_view_rect, "void    ModeGetViewRect(int view, int *x, int *y, int *w, int *h);"},
	{po_mode_set_texture_zoom, "void    ModeSetTextureZoom(int scale, int src_x, int src_y);"},
	{po_mode_get_texture_zoom, "void    ModeGetTextureZoom(int *scale, int *src_x, int *src_y);"},
	{po_mode_set_paint, "void    ModeSetPaint(int view, Boolean enabled);"},
	{po_mode_redraw, "void    ModeRedraw(int view);"},
	{po_get_modifiers, "int     GetModifiers(void);"},
	{po_mode_get_cursor, "void    ModeGetCursor(int *x, int *y);"},
	{po_mode_paint_refused, "int     ModePaintRefused(void);"},
	{po_mode_undo, "void    ModeUndo(void);"},
	{po_mode_redo, "void    ModeRedo(void);"},
	{po_qsize, "Boolean Qsize(int *width, int *height, int min, int max, char *title);"},
};

Poco_lib po_smode_lib = {
	NULL, "Script Mode", po_smode_protos, Array_els(po_smode_protos), NULL, /* init */
	NULL,                                                                   /* cleanup */
};
