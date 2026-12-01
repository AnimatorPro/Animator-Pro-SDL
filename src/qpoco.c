/* qpoco.c - programming environment.  Little safe subset of C interpreter.
	Has access to most of the Animator libraries.  Loads source modules
	from resource directory.  Internally is a stack based interpreter
	with a lot of code stolen from my pogo langauge, hence the name. */

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "errcodes.h"
#include "filepath.h"
#include "jfile.h"
#include "jimk.h"
#include "textedit.h"
#include "rastcurs.h"
#include "render.h"
#include "resource.h"
#include "commonst.h"
#include "smode.h"
#include "softmenu.h"
#include "xfile.h"
#include "undo_redo/undo_redo.h"

#include <poco/poco.h>

#include "ani_poco_adapter.h"
#include "qpoco.h"
#include "poco_turtle.h"
#include "poco_tween.h"

/* Must follow every header that still declares the old global. */
#include "ani_builtin_err.h"


/* Animator-specific runner policy lives in this adapter-owned source. */
extern void po_init_abort_control(int abortable, void* handler);
extern bool po_check_abort(void* data);


/* the path from which the currently-running poco program was loaded...
 *	this is used below in get_get_poco_include_pathlistlist() as one of the
 *	paths to search for include and library files.	it is also used in
 *	pocodos.c, in the library function GetProgramDir().
 */

char po_current_program_path[PATH_SIZE] = "";

/* the path of a program to be chained to after the current program
 * exits.  before starting a compile/run operation, we blast this down
 * to a null string.  if the program calls PocoChainTo(path), then the
 * specified path is copied into this string.  if the run then ends
 * without error, we automatically loop through a compile/execute cycle
 * again using the new program.
 */

char po_chainto_program_path[PATH_SIZE];

// forward declarations for new compilers
static Errcode qls_poco(char* pbuf, char* prompt, char* button, int qls_mode, int path_type);
static Errcode qload_poco(char* pbuf);
static Errcode qsave_poco(char* pbuf);
Errcode quse_poco();

/*****************************************************************************
 * store the path of the current poco program into the global path var.
 ****************************************************************************/
static void set_current_program_path(char* progpath)
{
	if (Success <= get_full_path(progpath, po_current_program_path)) {
		remove_path_name(po_current_program_path); /* nuke last name on path str */
	} else {
		po_current_program_path[0] = '\0'; /* oh well */
	}
}

/*****************************************************************************
 * make list of include directories for poco compile.
 *
 *	 the compiler will search the directories in this list for '#include'
 *	 and '#pragma poco library' files.
 *
 *	 currently, we supply a null path, the path the program is in, and the
 *	 system resource directory as the include paths.
 *
 *	 note that the null path MUST be passed to poco to allow specification
 *	 of device/path names in the poco source (eg, "#include "\xyz\temp.h").
 *	 also note that poco expects each pathname (other than the null path)
 *	 to include the trailing backslash.
 ****************************************************************************/
static const char* const* get_poco_include_paths(void)
{
	static char nullpath[] = "";
	static char rbuf[PATH_SIZE] = ""; /* resource dir path buffer */

	static const char* pathlist[] = {
		/* list of include paths... */
		po_current_program_path, /* program's dir first      */
		nullpath,                /* current/specified dir    */
		rbuf,                    /* then system resource dir */
	};

	if (rbuf[0] == 0) /* only need to get the resource dir once */
	{
		strcpy(rbuf, resource_dir); /* get system resource dir	  */
	}

	return pathlist;
}

/*****************************************************************************
 * Animator's own .poe resolution rule.
 *
 * Poco core searches the script directory, the working directory and the
 * executable directory.  Animator additionally ships its modules in the
 * resource directory, which only the host knows about, so it registers that
 * directory with the VM instead of Poco carrying an Animator-shaped path.
 ****************************************************************************/
static PocoStatus install_animator_module_path(PocoVm* vm)
{
	if (resource_dir[0] == '\0') {
		return POCO_STATUS_OK;
	}
	return poco_vm_add_library_path(vm, resource_dir);
}

/*****************************************************************************
 * Remove <cr>'s and truncate string after 5 lines.
 ****************************************************************************/
static void trunc_to_5_lines(char* source)
{
	char* dest;
	char c;
	int count = 0;

	dest = source;
	while ((c = *source++) != 0) {
		switch (c) {
			case '\r':
				break;
			case '\n':
				*dest++ = c;
				if (++count >= 5) {
					goto OUT;
				}
				break;
			default:
				*dest++ = c;
				break;
		}
	}
OUT:
	*dest++ = 0;
}

/*****************************************************************************
 * Put first five lines of a file into a dialog box.
 ****************************************************************************/
void report_err_in_file(char* filename)
{
	char err_buf[512];
	XFILE* f;
	size_t size;

	f = xfopen(filename, XREADONLY);
	if (f == NULL) {
		soft_continu_box("no_err_file");
		return;
	}

	/* Bytes, not one whole buffer-sized item: a report shorter than the
	 * buffer would otherwise read as nothing. */
	size = xfread(err_buf, 1, sizeof(err_buf) - 1, f);
	err_buf[size] = 0;
	xfclose(f);
	trunc_to_5_lines(err_buf);
	/* The report is text, not a format: a '%' in it is shown as is. */
	continu_box("%s", err_buf);
}

/*****************************************************************************
 *
 ****************************************************************************/
static void poco_report_err(char* phase, Errcode err)
{
	/* An abort is the user's, or a refusal already reported (smode.h):
	 * nothing more to say. */
	if (err != Err_early_exit && err != Err_abort && err != (Errcode)POCO_STATUS_ABORTED) {
		softerr(err, phase);
	}
}

/* Resolve poco_err_name (e.g. "=:AATEMP.ERR") to a real filesystem path
 * so that libpoco's standard fopen() can write to it. */
static const char* resolved_poco_err_name(void)
{
	static char resolved[PATH_SIZE];
	get_full_path(poco_err_name, resolved);
	return resolved;
}

/* A run, by-name call or main that met a run-time error: Poco has written its
 * trace and reported the reason, unit and line through the diagnostic. */
static bool is_run_failure(PocoStatus status)
{
	return status == POCO_STATUS_ERROR_FILE;
}

typedef struct AniPocoDiagnosticState {
	PocoStatus status;
	char source_name[PATH_SIZE];
	long line;
	int column;
	char message[512];
	char error_file[PATH_SIZE];
} AniPocoDiagnosticState;

static void clear_adapter_error_file(const char* filename)
{
	FILE* file;

	if (filename == NULL) {
		return;
	}
	file = fopen(filename, "w");
	if (file != NULL) {
		fclose(file);
	}
}

/* A failed run's report: the reason and where it happened, then the trace
 * the run wrote to the error file (less its first line, which says the same
 * thing with less detail). */
static void write_run_failure(const AniPocoDiagnosticState* state)
{
	char* trace = NULL;
	size_t size = 0;
	size_t got;
	const char* rest = NULL;
	const char* first_end;
	FILE* file;

	/* The whole trace, however deep the stack: it is read back from the
	 * file it is about to be rewritten into. */
	file = fopen(state->error_file, "r");
	if (file != NULL) {
		for (;;) {
			char* grown = realloc(trace, size + 4096 + 1);

			if (grown == NULL) {
				break;
			}
			trace = grown;
			got = fread(trace + size, 1, 4096, file);
			size += got;
			/* Text mode may return short reads before the end (CRLF). */
			if (got == 0 || feof(file) || ferror(file)) {
				break;
			}
		}
		fclose(file);
	}
	if (trace != NULL) {
		trace[size] = '\0';
		/* Only a trace this failure wrote: its first line names the same
		 * unit. */
		first_end = strchr(trace, '\n');
		if (first_end != NULL && state->source_name[0] != '\0') {
			size_t first_len = (size_t)(first_end - trace);
			const char* near = strstr(trace, "near line");
			const char* unit = strstr(trace, state->source_name);

			if (near != NULL && unit != NULL && (size_t)(near - trace) < first_len &&
				(size_t)(unit - trace) < first_len) {
				rest = first_end;
			}
		}
	}
	file = fopen(state->error_file, "w");
	if (file != NULL) {
		fputs(state->message, file);
		if (state->source_name[0] != '\0' && state->line > 0) {
			fprintf(file, "\nnear line %ld of %s", state->line, state->source_name);
		}
		fputs(rest != NULL ? rest : "\n", file);
		fclose(file);
	}
	free(trace);
}

static void capture_adapter_diagnostic(void* user_data, const PocoDiagnostic* diagnostic)
{
	AniPocoDiagnosticState* state = user_data;
	FILE* file;

	if (state == NULL || diagnostic == NULL) {
		return;
	}
	state->status = diagnostic->status;
	state->line = diagnostic->line;
	state->column = diagnostic->column;
	state->source_name[0] = '\0';
	if (diagnostic->source_name != NULL) {
		strncpy(state->source_name, diagnostic->source_name, sizeof(state->source_name) - 1);
		state->source_name[sizeof(state->source_name) - 1] = '\0';
	}
	if (diagnostic->message != NULL) {
		strncpy(state->message, diagnostic->message, sizeof(state->message) - 1);
		state->message[sizeof(state->message) - 1] = '\0';
	}
	if (state->error_file[0] == '\0' || state->message[0] == '\0') {
		return;
	}
	if (is_run_failure(diagnostic->status)) {
		write_run_failure(state);
		return;
	}
	file = fopen(state->error_file, "w");
	if (file != NULL) {
		fputs(state->message, file);
		fclose(file);
	}
}

static Errcode animator_status(PocoStatus status, const AniPocoDiagnosticState* diagnostic)
{
	if ((status == POCO_STATUS_REPORTED || is_run_failure(status)) && diagnostic != NULL &&
		diagnostic->message[0] != '\0') {
		return Err_in_err_file;
	}
	return (Errcode)status;
}

/* The line the editor opens the program at for an error: a run-time error
 * in another source unit (a '#pragma poco use'd file) has its line counted
 * in that unit, so the program opens at the top instead. */
static long line_in_program(const AniPocoDiagnosticState* diagnostic, const char* program_path)
{
	const char* base = program_path;
	const char* p;

	if (!is_run_failure(diagnostic->status) || diagnostic->source_name[0] == '\0') {
		return diagnostic->line;
	}
	for (p = program_path; *p != '\0'; ++p) {
		if (*p == '/' || *p == '\\' || *p == ':') {
			base = p + 1;
		}
	}
	return strcmp(diagnostic->source_name, base) == 0 ? diagnostic->line : 0;
}

static Errcode compile_animator_program(const char* source_name, PocoVm** out_vm,
										PocoProgram** out_program,
										AniPocoDiagnosticState* diagnostic)
{
	PocoVmOptions options = {0};
	PocoStatus status;

	if (out_vm == NULL || out_program == NULL || diagnostic == NULL) {
		return Err_null_ref;
	}
	*out_vm = NULL;
	*out_program = NULL;
	memset(diagnostic, 0, sizeof(*diagnostic));
	strncpy(diagnostic->error_file, resolved_poco_err_name(), sizeof(diagnostic->error_file) - 1);
	diagnostic->error_file[sizeof(diagnostic->error_file) - 1] = '\0';
	clear_adapter_error_file(diagnostic->error_file);

	options.include_paths = get_poco_include_paths();
	options.include_path_count = 3;
	options.diagnostic_callback = capture_adapter_diagnostic;
	options.diagnostic_user_data = diagnostic;
	ani_poco_configure_legacy_poe(&options);
	status = poco_vm_create(&options, out_vm);
	if (status == POCO_STATUS_OK) {
		status = install_animator_module_path(*out_vm);
	}
	if (status == POCO_STATUS_OK) {
		status = ani_poco_register_libraries(*out_vm);
	}
	if (status == POCO_STATUS_OK) {
		status = poco_vm_compile_file(*out_vm, source_name, out_program);
	}
	if (status != POCO_STATUS_OK) {
		poco_program_destroy(*out_program);
		*out_program = NULL;
		poco_vm_destroy(*out_vm);
		*out_vm = NULL;
	}
	return animator_status(status, diagnostic);
}

static int check_adapter_abort(void* user_data)
{
	return po_check_abort(user_data) ? 1 : 0;
}

static bool poco_text_changed;

/*****************************************************************************
 * Edit poco file and note down that changes have been made.
 ****************************************************************************/
static void qedit_note_changes(long line, int cpos)
{
	if (qedit_poco(line, cpos)) {
		poco_text_changed = true;
	}
}

/* The bracket every interactive run of script code sits in. */
static void* enter_run_bracket(void)
{
	void* ocurs;

	po_tur_home();
	make_render_cashes();
	init_poco_tween();
	builtin_err = Success;
	po_init_abort_control(true, NULL);
	ocurs = set_pen_cursor(&plain_ptool_cursor);
	undo_run_enter();
	return ocurs;
}

static void leave_run_bracket(void* ocurs)
{
	undo_run_leave();
	cleanup_toptext();
	cleanup_poco_tween();
	free_render_cashes();
	set_pen_cursor(ocurs); /* restore old cursor */
	show_mouse();          /* make cursor visible for sure */
}

/* Does the program's main take (int argc, char **argv)? */
static bool main_takes_argv(PocoActivation* activation)
{
	PocoFunctionSignature signature;

	return poco_activation_function_signature(activation, "main", &signature) == POCO_STATUS_OK &&
		   signature.parameter_count == 2;
}

/* Global init plus main(argc, argv).  Used where main declares
 * (int argc, char **argv), which poco_activation_run cannot pass, and for
 * ModeRestart's main(2, {script, arg}). */
static PocoStatus run_main_with_args(PocoActivation* activation, int argc, char** argv)
{
	PocoStatus status;

	status = poco_activation_set_cancel_callback(activation, check_adapter_abort, NULL);
	if (status == POCO_STATUS_OK) {
		status = poco_activation_init(activation);
	}
	if (status == POCO_STATUS_OK) {
		status = poco_activation_run_main(activation, argc, argv, NULL);
	}
	poco_activation_set_cancel_callback(activation, NULL, NULL);
	return status;
}

/* A script mode's callback failed: report it as a failed run is reported. */
static Errcode report_session_failure(int poco_status, void* data)
{
	AniPocoDiagnosticState* diagnostic = data;
	Errcode err = animator_status((PocoStatus)poco_status, diagnostic);

	if (err == Err_in_err_file) {
		report_err_in_file(resolved_poco_err_name());
	} else {
		poco_report_err("poco_run", err);
	}
	if (diagnostic != NULL) {
		diagnostic->message[0] = '\0';
	}
	return Err_reported;
}

/*****************************************************************************
 * Run a compiled program interactively.  main runs in an activation whose
 * libraries live as long as it does, so that if main asks for a script mode
 * (EnterMode) the session sees everything main left behind.  A program that
 * asks for no mode releases the activation as soon as main returns, which
 * cleans up its libraries exactly where a one-shot run would.
 * *session_ran is set if a session opened.
 ****************************************************************************/
static Errcode execute_poco(PocoVm* vm, PocoProgram* program, AniPocoDiagnosticState* diagnostic,
							const char* script_path, bool* session_ran)
{
	PocoRunOptions options = {0};
	PocoActivation* activation = NULL;
	PocoStatus status;
	Errcode err;
	void* ocurs;
	bool restart;
	char restart_arg[PATH_SIZE];
	char* argv[2];

	(void)vm;
	*session_ran = false;
	smode_run_reset();
	status = poco_activation_acquire(program, &activation);
	if (status == POCO_STATUS_OK) {
		status = poco_activation_set_library_scope(activation, POCO_LIBRARY_SCOPE_ACTIVATION);
	}
	if (status == POCO_STATUS_OK) {
		/* main(argc, argv) and the mode's callbacks take no run options:
		 * their traces go to the error file a plain run writes. */
		status = poco_activation_set_trace_file(activation, resolved_poco_err_name());
	}
	if (status != POCO_STATUS_OK) {
		poco_activation_release(activation);
		return animator_status(status, diagnostic);
	}

	argv[0] = (char*)script_path;
	ocurs = enter_run_bracket();
	if (main_takes_argv(activation)) {
		status = run_main_with_args(activation, 1, argv);
	} else {
		options.cancel_callback = check_adapter_abort;
		options.trace_file = resolved_poco_err_name();
		status = poco_activation_run(activation, &options, NULL);
	}

	for (;;) {
		if (status != POCO_STATUS_OK || !smode_requested()) {
			/* No mode, or main failed: done, as a one-shot run is. */
			poco_activation_release(activation);
			smode_run_reset();
			leave_run_bracket(ocurs);
			return animator_status(status, diagnostic);
		}
		leave_run_bracket(ocurs);

		*session_ran = true;
		/* Only a callback's own error is reported from here on. */
		diagnostic->message[0] = '\0';
		smode_set_reporter(report_session_failure, diagnostic);
		err =
			smode_run_session(activation, script_path, &restart, restart_arg, sizeof(restart_arg));
		smode_set_reporter(NULL, NULL);
		if (err < Success || !restart) {
			/* Library cleanup can touch the flic; keep it inside the run. */
			undo_run_enter();
			poco_activation_release(activation);
			undo_run_leave();
			return err;
		}

		/* ModeRestart(arg): main(2, {script, arg}) on a fresh activation state. */
		smode_run_reset();
		argv[1] = restart_arg;
		ocurs = enter_run_bracket();
		status = poco_activation_reset(activation);
		if (status == POCO_STATUS_OK) {
			status = run_main_with_args(activation, 2, argv);
		}
	}
}

static Errcode execute_stripped_poco(PocoVm* vm, PocoProgram* program,
									 AniPocoDiagnosticState* diagnostic)
{
	PocoRunOptions options = {0};
	PocoStatus status;

	options.cancel_callback = check_adapter_abort;
	options.trace_file = resolved_poco_err_name();
	undo_run_enter();
	status = poco_vm_run(vm, program, &options, NULL);
	undo_run_leave();
	return animator_status(status, diagnostic);
}

static Errcode begin_poco_undo(void);

/* Run a poco program that doesn't need much in the way of the
 * poco run time environment (that won't do many ink calls etc. */
Errcode run_poco_stripped_environment(char* source_name)
{
	PocoVm* vm;
	PocoProgram* program;
	AniPocoDiagnosticState diagnostic;
	Errcode err;

	err = compile_animator_program(source_name, &vm, &program, &diagnostic);
	if (err >= Success) {
		/* Like any run: one step for whatever the program does. */
		err = begin_poco_undo();
		if (err >= Success) {
			err = execute_stripped_poco(vm, program, &diagnostic);
		}
	}
	poco_program_destroy(program);
	poco_vm_destroy(vm);
	return err;
}

/* One undo step for a whole script run (and any programs it chains to): a
 * snapshot of the whole flic plus the swap screen, mask and whole cel, so
 * one Undo undoes whatever the script did and one Redo does it again.  If
 * the snapshot can't be made the error is shown and the run must not start. */
static Errcode begin_poco_undo(void)
{
	return undo_refuse_failed_push(
		undo_begin_aux(UNDO_TIME_SEGMENT, UNDO_AUX_ALT | UNDO_AUX_MASK | UNDO_AUX_CEL));
}

void poco_undo_after_barrier(void)
{
	if (!undo_run_take_barrier()) {
		return;
	}
	/* The barrier cleared the history, the run's entry with it.  What the
	 * script does from here on is a new step, as it would be by hand. */
	undo_run_leave();
	if (begin_poco_undo() >= Success) {
		smode_note_barrier_entry();
	}
	undo_run_enter();
}

/* A program that ran a script mode does not chain: the mode was its
 * interactive life, and what it chained to would run with the mode gone. */
static void ignore_chain_after_session(bool session_ran)
{
	if (session_ran && po_chainto_program_path[0] != '\0') {
		smode_report_chain_ignored(po_chainto_program_path);
		po_chainto_program_path[0] = '\0';
	}
}

/*****************************************************************************
 * compile, (and if successfull) run a poco program.
 ****************************************************************************/
Errcode qrun_poco(char* sourcename, bool edit_err)
{
	Errcode err;
	char chainbuf[PATH_SIZE];
	char* phase;
	PocoVm* vm;
	PocoProgram* program;
	AniPocoDiagnosticState diagnostic;
	bool undo_taken = false;
	bool session_ran = false;

	/* A script mode's session is the one Poco run there may be. */
	if (smode_active()) {
		return Err_in_use;
	}

CHAIN_ANOTHER_PROGRAM:                  // loop point for chaining programs
	po_chainto_program_path[0] = '\0';  // start with no chainto program

	phase = "poco_compile";
	err = compile_animator_program(sourcename, &vm, &program, &diagnostic);
	if (err >= Success) {
		if (!undo_taken) {
			if (begin_poco_undo() < Success) {
				poco_program_destroy(program);
				poco_vm_destroy(vm);
				return Err_reported;
			}
			undo_taken = true;
		}
		phase = "poco_run";
		err = execute_poco(vm, program, &diagnostic, sourcename, &session_ran);
	}

	if (err < Success) {
		po_chainto_program_path[0] = '\0';  // don't allow chaining after error
		if (err == Err_in_err_file) {
			report_err_in_file(resolved_poco_err_name());
			if (edit_err) {
				qedit_note_changes(line_in_program(&diagnostic, sourcename), diagnostic.column);
			}
		} else {
			poco_report_err(phase, err);
		}
		err = Err_reported;
	}

	poco_program_destroy(program);
	poco_vm_destroy(vm);

	ignore_chain_after_session(session_ran);
	if (po_chainto_program_path[0] != '\0') {
		strcpy(chainbuf, po_chainto_program_path);
		sourcename = chainbuf;
		set_current_program_path(chainbuf);
		goto CHAIN_ANOTHER_PROGRAM;
	}

	return err;
}

static PocoVm* cl_vm;
static PocoProgram* cl_program;
static AniPocoDiagnosticState cl_diagnostic;

/*****************************************************************************
 * invoke poco (compile only) from the command line
 ****************************************************************************/
Errcode compile_cl_poco(char* name)
{
	set_current_program_path(name); /* used by compiler for #include, etc */
	poco_program_destroy(cl_program);
	poco_vm_destroy(cl_vm);
	cl_program = NULL;
	cl_vm = NULL;
	return compile_animator_program(name, &cl_vm, &cl_program, &cl_diagnostic);
}

/*****************************************************************************
 *
 ****************************************************************************/
Errcode do_cl_poco(char* name)
{
	Errcode err = Success;
	char chainbuf[PATH_SIZE];
	bool undo_taken = false;
	bool session_ran = false;

CHAIN_ANOTHER_PROGRAM:

	po_chainto_program_path[0] = '\0';

	if (cl_program != NULL && cl_vm != NULL) {
		if (!undo_taken) {
			if (begin_poco_undo() < Success) {
				return Err_reported;
			}
			undo_taken = true;
		}
		err = execute_poco(cl_vm, cl_program, &cl_diagnostic, name, &session_ran);
		if (err < Success) {
			po_chainto_program_path[0] = '\0';  // blast chain prog on error
			if (err != Err_in_err_file && err != Err_early_exit) {
				poco_report_err("poco_run", err);
			}
		}
		poco_program_destroy(cl_program);
		poco_vm_destroy(cl_vm);
		cl_program = NULL;
		cl_vm = NULL;
		ignore_chain_after_session(session_ran);
		if (po_chainto_program_path[0] != '\0') {
			strcpy(chainbuf, po_chainto_program_path);
			name = chainbuf;
			if ((err = compile_cl_poco(chainbuf)) >= Success) {
				goto CHAIN_ANOTHER_PROGRAM;
			}
		}
	}
	return err;
}

/*****************************************************************************
 * save current poco program path, run program, restore current path.
 *
 *	this allows a 'use' invokation of a poco program to run with the proper
 *	current-program-path info, but ensures that the current path for the
 *	program in the editor (if any) is preserved across the run.
 *	(hey -- kludge is my middle name.)
 ****************************************************************************/
Errcode qrun_pocofile(char* poco_path, bool editable)
{
	Errcode err;
	char save_path[PATH_SIZE];

	strcpy(save_path, po_current_program_path);
	set_current_program_path(poco_path);
	err = qrun_poco(poco_path, editable);
	strcpy(po_current_program_path, save_path);

	return err;
}

/*****************************************************************************
 * Make sure user has a chance to save his changes to the program before
 * he loads in a new program or starts a fresh one.
 ****************************************************************************/
static void insure_changes(char* poco_file, char* poco_path)
{
	if (!poco_text_changed) {
		return;
	}
	if (poco_file[0] == 0) {
		if (soft_yes_no_box("save_changes_first")) {
			qsave_poco(poco_path);
		}
	} else {
		if (soft_yes_no_box("!%s", "save_changes_to_first", poco_file)) {
			pj_copyfile(poco_source_name, poco_path);
		}
	}
}

/*****************************************************************************
 *  The main loop for the Poco programming menu.
 ****************************************************************************/
void go_pgmn(void)
{
	int choice;
	char pbuf[PATH_SIZE];
	char* poco_file;
	USHORT mdis[9];


	for (;;) {
		/* set up asterisks and disables */
		clear_mem(mdis, sizeof(mdis));

		if (!pj_exists(poco_source_name)) {
			mdis[1] = mdis[3] = mdis[4] = QCF_DISABLED;
		}

		vset_get_path(POCO_PATH, pbuf);

		poco_file = pj_get_path_name(pbuf);

		choice = soft_qchoice(mdis, "!%.18s", "poco_program", poco_file);

		switch (choice) {
			case 0:
				qedit_note_changes(-1L, -1);
				break;
			case 1:
				qrun_poco(poco_source_name, true);
				break;
			case 2:
				insure_changes(poco_file, pbuf);
				qload_poco(pbuf);
				break;
			case 3: /* save */
				if (poco_file[0] == 0) {
					// perform save as
					qsave_poco(pbuf);
					break;
				}
				pj_copyfile(poco_source_name, pbuf);
				poco_text_changed = false;
				break;
			case 4: /* save as */
				qsave_poco(pbuf);
				break;
			case 5: /* new	*/
				insure_changes(poco_file, pbuf);
				pj_delete(poco_source_name);
				poco_text_changed = false;
				poco_file[0] = 0;
				vset_set_path(POCO_PATH, pbuf);
				break;
			case 6:
				ani_poco_write_library_list("pocolib.txt");
				break;

			default:
				return;
		}
	}
}

#define QLS_LOAD 0
#define QLS_SAVE 1
#define QLS_USE 2

/*****************************************************************************
 * Put up a file requestor to load, save, or use a poco program (depending
 * on qls_mode variable).	Then take appropriate load/save/use action.
 ****************************************************************************/
static Errcode qls_poco(char* pbuf, char* prompt, char* button, int qls_mode, int path_type)
{
	bool got_it = false;
	Errcode err = Success;
	char poco_path[PATH_SIZE];

	Pj_dialog_mode mode = (qls_mode == QLS_SAVE) ? PJ_DIALOG_SAVE : PJ_DIALOG_OPEN;

	if (vset_file_dialog(mode, prompt, ".POC;.H", button, path_type, poco_path, 1) != NULL) {
		switch (qls_mode) {
			case QLS_LOAD: {
				if (!pj_exists(poco_path)) {
					cant_find(poco_path);
					err = Err_no_file;
				} else {
					vs.ped_cursor_p = vs.ped_yoff = 0;
					set_current_program_path(poco_path);
					if ((err = pj_copyfile(poco_path, poco_source_name)) >= Success) {
						poco_text_changed = false;
					}
				}
			} break;

			case QLS_USE:
				qrun_pocofile(poco_path, false);
				break;
			case QLS_SAVE: {
				if ((err = pj_copyfile(poco_source_name, poco_path)) >= Success) {
					poco_text_changed = false;
				}
			} break;
		}
	} else {
		err = Err_abort;
	}

	if (err >= Success) {
		strcpy(pbuf, poco_path);
	} else {
		pj_get_path_name(pbuf)[0] = 0;
	}
	return err;
}

/*****************************************************************************
 *
 ****************************************************************************/
static Errcode qload_poco(char* pbuf)
{
	char sbuf[50];

	return (qls_poco(pbuf, stack_string("load_poco", sbuf), load_str, QLS_LOAD, POCO_PATH));
}

/*****************************************************************************
 *
 ****************************************************************************/
static Errcode qsave_poco(char* pbuf)
{
	char sbuf[50];

	return (qls_poco(pbuf, stack_string("save_poco", sbuf), save_str, QLS_SAVE, POCO_PATH));
}

/*****************************************************************************
 *
 ****************************************************************************/
Errcode quse_poco()
{
	char pbuf[PATH_SIZE];
	char sbuf[50];
	char ubuf[16];

	return qls_poco(pbuf, stack_string("use_poco", sbuf), stack_string("use_str", ubuf), QLS_USE,
					POCO_USE_PATH);
}

#undef QLS_LOAD
#undef QLS_SAVE
#undef QLS_USE
