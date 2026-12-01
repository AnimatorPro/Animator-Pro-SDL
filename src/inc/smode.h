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
 * successfully.  The request is consumed.  If the session ends with a
 * restart request the argument is copied to restart_arg (size bytes) and
 * *restart is set. */
Errcode smode_run_session(struct PocoActivation* activation, bool* restart, char* restart_arg,
						  size_t size);

/* What runs between the session opening and closing.  Tests install one to
 * drive a session without the menu loop; NULL restores the default. */
typedef Errcode (*Smode_runner)(struct PocoActivation* activation, void* data);
void smode_set_runner(Smode_runner runner, void* data);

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
