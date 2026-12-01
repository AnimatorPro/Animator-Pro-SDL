/*****************************************************************************
 * pocosmode.c - the "Script Mode" Poco library: builtins with which a script
 * defines a full-screen mode of its own (see smode.h).
 ****************************************************************************/

#include "errcodes.h"
#include "pocolib.h"
#include "smode.h"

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
 *	is over.
 ****************************************************************************/
static void po_mode_invalidate(int dirty)
{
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
};

Poco_lib po_smode_lib = {
	NULL, "Script Mode", po_smode_protos, Array_els(po_smode_protos), NULL, /* init */
	NULL,                                                                   /* cleanup */
};
