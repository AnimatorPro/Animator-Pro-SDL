/* smode.c - script modes: the session object and the run-path glue.
 *
 * One static session; sessions do not nest.  EnterMode() records a request
 * here while main runs; the run path in qpoco.c hands the still-live
 * activation to smode_run_session() once main has returned. */

#include <string.h>

#include "errcodes.h"
#include "filepath.h"
#include "reqlib.h"
#include "smode.h"

typedef struct smode_session {
	/* request recorded by EnterMode(), consumed when the session runs */
	bool requested;
	char name[SMODE_NAME_SIZE];
	unsigned flags;
	/* lifecycle */
	bool open; /* the session is running */
	int exit_code;
	bool exit_requested;
	bool restart_requested;
	char restart_arg[PATH_SIZE];
} Smode_session;

static Smode_session session;
static Smode_runner session_runner;
static void* session_runner_data;
static int chains_ignored;

bool smode_active(void)
{
	return session.open;
}

void smode_run_reset(void)
{
	if (session.open) {
		return;
	}
	memset(&session, 0, sizeof(session));
}

Errcode smode_request(const char* name, unsigned flags)
{
	if (session.open) {
		return Err_in_use;
	}
	if (name == NULL || name[0] == '\0' || strlen(name) >= sizeof(session.name) ||
		(flags & ~(unsigned)SMODE_FLAGS_KNOWN) != 0) {
		return Err_bad_input;
	}
	strcpy(session.name, name);
	session.flags = flags;
	session.requested = true;
	return Success;
}

bool smode_requested(void)
{
	return session.requested;
}

const char* smode_request_name(void)
{
	return session.name;
}

unsigned smode_request_flags(void)
{
	return session.flags;
}

void smode_request_exit(int code)
{
	if (!session.open) {
		return;
	}
	session.exit_requested = true;
	session.exit_code = code;
}

void smode_request_restart(const char* arg)
{
	if (!session.open) {
		return;
	}
	session.exit_requested = true;
	session.restart_requested = true;
	if (arg == NULL) {
		arg = "";
	}
	strncpy(session.restart_arg, arg, sizeof(session.restart_arg) - 1);
	session.restart_arg[sizeof(session.restart_arg) - 1] = '\0';
}

void smode_set_runner(Smode_runner runner, void* data)
{
	session_runner = runner;
	session_runner_data = data;
}

Errcode smode_run_session(struct PocoActivation* activation, bool* restart, char* restart_arg,
						  size_t size)
{
	Errcode err = Success;

	if (restart != NULL) {
		*restart = false;
	}
	if (activation == NULL) {
		return Err_null_ref;
	}
	if (session.open) {
		return Err_in_use;
	}
	if (!session.requested || session.name[0] == '\0' ||
		(session.flags & ~(unsigned)SMODE_FLAGS_KNOWN) != 0) {
		session.requested = false;
		return Err_bad_input;
	}

	session.open = true;
	session.exit_requested = false;
	session.restart_requested = false;
	session.restart_arg[0] = '\0';
	if (session_runner != NULL) {
		err = session_runner(activation, session_runner_data);
	}
	session.open = false;

	if (err >= Success && session.restart_requested && restart != NULL) {
		*restart = true;
		if (restart_arg != NULL && size > 0) {
			strncpy(restart_arg, session.restart_arg, size - 1);
			restart_arg[size - 1] = '\0';
		}
	}
	memset(&session, 0, sizeof(session));
	return err;
}

void smode_report_chain_ignored(const char* path)
{
	++chains_ignored;
	soft_continu_box("!%s", "smode_chain_ignored", path != NULL ? path : "");
}

int smode_chains_ignored(void)
{
	return chains_ignored;
}
