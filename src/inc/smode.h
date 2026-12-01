/* smode.h - script modes: a Poco script that defines a full-screen mode.
 *
 * A script asks for a mode with EnterMode() from main.  The request is only
 * recorded; once main has returned successfully the host runs the session
 * against the same, still-live activation, so the script's globals, malloc
 * blocks and open files are all there for its callbacks.  Sessions do not
 * nest.  Without WITH_POCO there are no sessions and smode_active() is a
 * constant false. */
#ifndef SMODE_H
#define SMODE_H

#include "stdtypes.h"

#ifdef WITH_POCO

struct PocoActivation;

/* Longest mode name EnterMode() accepts, including the terminator. */
#define SMODE_NAME_SIZE 32

/* EnterMode() flags.  The undo policy is one of the two values. */
#define SMODE_UNDO_SESSION 0x0000 /* the visit is one undo step (Tween's model) */
#define SMODE_UNDO_LIVE 0x0001    /* tools push their own steps (Home's model) */
#define SMODE_FLAGS_KNOWN (SMODE_UNDO_LIVE)

/* Is a session open (its UI up, its callbacks callable)? */
bool smode_active(void);

/* Forget any request and restart left over from an earlier run.  Called by
 * the run path before each main. */
void smode_run_reset(void);

/* EnterMode(): record a request for the session to open after main returns.
 * Err_bad_input for an empty or over-long name or an unknown flag; refused
 * while a session is open. */
Errcode smode_request(const char* name, unsigned flags);

/* The recorded request. */
bool smode_requested(void);
const char* smode_request_name(void);
unsigned smode_request_flags(void);

/* ExitMode(code) and ModeRestart(arg): close the session after the current
 * callback; a restart then runs main(2, {script, arg}) again.  Ignored when
 * no session is open. */
void smode_request_exit(int code);
void smode_request_restart(const char* arg);

/* Run the recorded session against activation, whose main has returned
 * successfully: smode_begin(), the menu loop, smode_end().  The request is
 * consumed.  If the session ends with a restart request the argument is
 * copied to restart_arg (size bytes) and *restart is set. */
Errcode smode_run_session(struct PocoActivation* activation, bool* restart, char* restart_arg,
						  size_t size);

/* What smode_run_session runs in place of begin, menu loop and end.  Tests
 * install one to drive a session through smode_begin, smode_dispatch_* and
 * smode_end without the menu loop; a session the runner leaves open is
 * ended for it.  NULL restores the default. */
typedef Errcode (*Smode_runner)(struct PocoActivation* activation, void* data);
void smode_set_runner(Smode_runner runner, void* data);

/* Turns the status of a failed callback into an Errcode after reporting it
 * to the user; the run path installs one that knows the error file.  NULL
 * reports through softerr. */
typedef Errcode (*Smode_reporter)(int poco_status, void* data);
void smode_set_reporter(Smode_reporter reporter, void* data);

/* What the session asks, during a callback, whether the user wants it
 * cancelled (the abort key).  NULL restores the default, po_check_abort. */
typedef int (*Smode_abort_check)(void* data);
void smode_set_abort_check(Smode_abort_check check, void* data);

/* Dirty bits: what changed since the script last refreshed.  Host events set
 * them; after each event they are handed to mode_refresh once. */
#define SMODE_DIRTY_FRAME 0x0001   /* the current frame changed */
#define SMODE_DIRTY_CMAP 0x0002    /* the colour map changed */
#define SMODE_DIRTY_PIXELS 0x0004  /* the frame's pixels changed */
#define SMODE_DIRTY_INK 0x0008     /* ink, colour or minipalette changed */
#define SMODE_DIRTY_LAYOUT 0x0010  /* the views were rearranged */
#define SMODE_DIRTY_OVERLAY 0x0020 /* overlays were cleared or redrawn */
#define SMODE_DIRTY_ALL 0x003F

/* Open the session recorded by EnterMode() on activation: check the
 * script's callbacks, save the host state the session changes, install the
 * session's hooks, then call mode_enter.  Refused while a session or a
 * built-in editor is open.  A missing required callback or one of the wrong
 * shape is reported, by name and with the prototype expected, and no session
 * starts; nor does one whose mode_enter fails. */
Errcode smode_begin(struct PocoActivation* activation);

/* Close the session: mode_exit (not after a callback failed), then restore
 * everything smode_begin saved.  Returns how the session ended: Success,
 * Err_abort for the abort key while idle, or the failed callback's error
 * (already reported).  Nothing to do, and Success, if no session is open. */
Errcode smode_end(void);

/* Events.  Each runs the callback for it, if the script defines one, then
 * drains the dirty mask.  Err_abort means the user cancelled the callback;
 * the session goes on.  Any other error has closed the session (see
 * smode_closing).  *used (may be NULL) is what mode_key / mode_click
 * returned. */
Errcode smode_dispatch_menu(int id);
Errcode smode_dispatch_key(int key, int mods, bool* used);
Errcode smode_dispatch_button(int id);
Errcode smode_dispatch_click(int view, int x, int y, int buttons, int mods, bool* used);

/* ModeInvalidate(): add dirty bits; drained after the current event. */
void smode_invalidate(unsigned bits);

/* Run the end-of-event work: an exit or restart request closes the session;
 * otherwise pending dirty bits go to mode_refresh.  Does nothing inside a
 * callback. */
void smode_drain(void);

/* Is a callback running? */
bool smode_in_callback(void);

/* Has the session been asked to close (ExitMode, ModeRestart, a failed
 * callback, Escape while idle)?  The loop ends; smode_end closes. */
bool smode_closing(void);

/* Text of the last session error reported by smode_begin ("" if none). */
const char* smode_last_error(void);

/* A PocoChainTo() left by a script that ran a session is not followed:
 * report it.  smode_chains_ignored() counts the reports. */
void smode_report_chain_ignored(const char* path);
int smode_chains_ignored(void);

#else /* WITH_POCO */

static inline bool smode_active(void)
{
	return false;
}

#endif /* WITH_POCO */

#endif /* SMODE_H */
