/* smode.c - script modes: the session object, its callbacks and the
 * run-path glue.
 *
 * One static session; sessions do not nest.  EnterMode() records a request
 * here while main runs; the run path in qpoco.c hands the still-live
 * activation to smode_run_session() once main has returned.  The session
 * then calls the script's named callbacks, one at a time, for the events
 * the host sees, and hands the script what changed (the dirty mask) once
 * after each event. */

#include <stdio.h>
#include <string.h>

#include <poco/poco.h>

#include "a3d.h"
#include "broadcas.h"
#include "celmenu.h"
#include "errcodes.h"
#include "filepath.h"
#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "options.h"
#include "pjbasics.h"
#include "rastcurs.h"
#include "render.h"
#include "reqlib.h"
#include "smode.h"
#include "timemenu.h"
#include "timesels.h"
#include "tween.h"
#include "vpsubs.h"
#include "zoom.h"
#include "undo_redo/undo_redo.h"

/* Must follow every header that still declares the old global. */
#include "ani_builtin_err.h"

extern void po_init_abort_control(int abortable, void* handler);
extern bool po_check_abort(void* data);

/* The placeholder panel the session's menu loop runs (smodedat.c). */
extern Menuhdr smode_menu;
void smode_menu_set_title(const char* title);

/* Which callbacks the script defines, resolved once at begin. */
enum {
	SMODE_CB_ENTER,
	SMODE_CB_EXIT,
	SMODE_CB_MENU,
	SMODE_CB_BUTTON,
	SMODE_CB_KEY,
	SMODE_CB_CLICK,
	SMODE_CB_REFRESH,
	SMODE_CB_COUNT
};

typedef struct smode_callback {
	const char* name;
	const char* prototype; /* as reported when it is missing or misdeclared */
	bool required;
	bool returns_int; /* Boolean result, else void */
	int int_params;   /* every parameter is an int */
} Smode_callback;

static const Smode_callback callbacks[SMODE_CB_COUNT] = {
	{"mode_enter", "void mode_enter(void)", true, false, 0},
	{"mode_exit", "void mode_exit(void)", false, false, 0},
	{"mode_menu", "void mode_menu(int id)", true, false, 1},
	{"mode_button", "void mode_button(int id)", false, false, 1},
	{"mode_key", "Boolean mode_key(int key, int mods)", false, true, 2},
	{"mode_click", "Boolean mode_click(int view, int x, int y, int buttons, int mods)", false, true,
	 5},
	{"mode_refresh", "void mode_refresh(int dirty)", false, false, 1},
};

typedef struct smode_session {
	struct PocoActivation* activation;
	/* request recorded by EnterMode(), consumed when the session runs */
	bool requested;
	char name[SMODE_NAME_SIZE];
	unsigned flags;
	/* lifecycle */
	bool open;        /* the session is running */
	bool in_callback; /* a named call is on the stack */
	bool draining;    /* smode_drain is handing out the dirty mask */
	bool in_loop;     /* the session's menu loop is running */
	bool closing;     /* the loop is to end; smode_end closes */
	bool failed;      /* a callback failed: no mode_exit */
	Errcode result;   /* what smode_end returns */
	unsigned dirty;   /* SMODE_DIRTY_* accumulated since the last drain */
	unsigned have;    /* 1 << SMODE_CB_* for each callback the script defines */
	int exit_code;
	bool exit_requested;
	bool restart_requested;
	char restart_arg[PATH_SIZE];
	/* saved host state */
	Minitime_data oflxdata;
	struct pentool* optool;
	BYTE omulti;
} Smode_session;

static Smode_session session;
static Smode_runner session_runner;
static void* session_runner_data;
static Smode_reporter session_reporter;
static void* session_reporter_data;
static Smode_abort_check session_abort_check;
static void* session_abort_data;
static int chains_ignored;
static char last_error[256];

static void color_changed(void* data, USHORT why);

static Redraw_node color_rn = {
	{NULL, NULL}, /* node */
	color_changed,
	NULL,
	NEW_CCOLOR | NEW_INK0 | NEW_CMAP | NEW_INK1 | NEW_CCYCLE | NEW_MINIPAL_INK,
};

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

void smode_set_reporter(Smode_reporter reporter, void* data)
{
	session_reporter = reporter;
	session_reporter_data = data;
}

void smode_set_abort_check(Smode_abort_check check, void* data)
{
	session_abort_check = check;
	session_abort_data = data;
}

const char* smode_last_error(void)
{
	return last_error;
}

bool smode_in_callback(void)
{
	return session.in_callback;
}

bool smode_closing(void)
{
	return session.open && session.closing;
}

/*----------------------------------------------------------------------------
 * Callbacks
 *--------------------------------------------------------------------------*/

static int session_cancel(void* data)
{
	(void)data;
	if (session_abort_check != NULL) {
		return session_abort_check(session_abort_data);
	}
	return po_check_abort(NULL) ? 1 : 0;
}

static bool shape_is(const PocoTypeShape* shape, uint32_t base)
{
	return shape->base_type == base && shape->pointer_depth == 0 && shape->array_rank == 0 &&
		   shape->is_function == 0;
}

/* Is a return or parameter shape an int as Poco's int (char and short are
 * not: a script's Boolean is an int)? */
static bool shape_is_int(const PocoTypeShape* shape)
{
	return shape_is(shape, POCO_BASE_TYPE_INT);
}

/* Does the script's function have the callback's shape? */
static bool callback_shape_ok(struct PocoActivation* act, const Smode_callback* cb,
							  const PocoFunctionSignature* sig)
{
	PocoTypeShape shape;
	int i;

	if (sig->is_native || sig->parameter_count != cb->int_params) {
		return false;
	}
	if (poco_activation_function_return_shape(act, cb->name, &shape) != POCO_STATUS_OK) {
		return false;
	}
	if (cb->returns_int ? !shape_is_int(&shape) : !shape_is(&shape, POCO_BASE_TYPE_VOID)) {
		return false;
	}
	for (i = 0; i < cb->int_params; ++i) {
		if (poco_activation_function_parameter_shape(act, cb->name, (size_t)i, &shape) !=
				POCO_STATUS_OK ||
			!shape_is_int(&shape)) {
			return false;
		}
	}
	return true;
}

/* Find the script's callbacks.  A required one missing, or any one of the
 * wrong shape, is reported and refuses the session. */
static Errcode resolve_callbacks(struct PocoActivation* act, unsigned* have)
{
	PocoFunctionSignature sig;
	const Smode_callback* cb;
	int i;

	*have = 0;
	for (i = 0; i < SMODE_CB_COUNT; ++i) {
		cb = &callbacks[i];
		if (poco_activation_function_signature(act, cb->name, &sig) != POCO_STATUS_OK) {
			if (cb->required) {
				snprintf(last_error, sizeof(last_error), "%s: missing; expected %s", cb->name,
						 cb->prototype);
				soft_continu_box("!%s%s", "smode_missing_callback", cb->name, cb->prototype);
				return Err_reported;
			}
			continue;
		}
		if (!callback_shape_ok(act, cb, &sig)) {
			snprintf(last_error, sizeof(last_error), "%s: wrong shape; expected %s", cb->name,
					 cb->prototype);
			soft_continu_box("!%s%s", "smode_bad_callback", cb->name, cb->prototype);
			return Err_reported;
		}
		*have |= 1u << i;
	}
	return Success;
}

static bool have_callback(int which)
{
	return (session.have & (1u << which)) != 0;
}

/* The status of a failed call, reported, as an Errcode. */
static Errcode report_call_failure(PocoStatus status)
{
	if (session_reporter != NULL) {
		return session_reporter((int)status, session_reporter_data);
	}
	softerr((Errcode)status, "poco_run");
	return Err_reported;
}

/* Call one of the script's callbacks inside the bracket every run of script
 * code sits in.  A cancelled call returns Err_abort and leaves the session
 * as it was; any other failure is reported and closes the session. */
static Errcode call_script(int which, const int* args, int argc, int* result)
{
	struct PocoActivation* act = session.activation;
	PocoCall* call = NULL;
	PocoCallbackValue value = {0};
	PocoStatus status;
	Errcode err;
	void* ocurs;
	int i;

	if (result != NULL) {
		*result = 0;
	}
	if (!session.open || session.in_callback || !have_callback(which)) {
		return Success;
	}

	builtin_err = Success;
	po_init_abort_control(true, NULL);
	ocurs = set_pen_cursor(&plain_ptool_cursor);
	make_render_cashes();
	undo_run_enter();
	session.in_callback = true;

	status = poco_call_begin(act, callbacks[which].name, &call);
	for (i = 0; i < argc && status == POCO_STATUS_OK; ++i) {
		status = poco_call_push_int(call, args[i]);
	}
	if (status == POCO_STATUS_OK) {
		status = poco_call_invoke(call, &value);
	}
	poco_call_end(call);

	session.in_callback = false;
	undo_run_leave();
	free_render_cashes();
	cleanup_toptext();
	set_pen_cursor(ocurs);
	show_mouse();

	if (status == POCO_STATUS_OK) {
		if (result != NULL && value.kind == POCO_CALLBACK_VALUE_INT) {
			*result = value.value.int_value;
		}
		return Success;
	}
	if (status == POCO_STATUS_ABORTED) {
		return Err_abort;
	}
	err = report_call_failure(status);
	if (!session.failed) {
		session.failed = true;
		session.result = err;
	}
	session.closing = true;
	return err;
}

/*----------------------------------------------------------------------------
 * The dirty mask
 *--------------------------------------------------------------------------*/

/* End the session's menu loop, if it is the one running. */
static void close_loop(void)
{
	Mugroup* group;

	if (!session.in_loop || vb.screen == NULL) {
		return;
	}
	group = curr_group(vb.screen);
	if (group != NULL) {
		close_group_code(group, session.result);
	}
}

void smode_invalidate(unsigned bits)
{
	if (!session.open) {
		return;
	}
	session.dirty |= bits & SMODE_DIRTY_ALL;
}

void smode_drain(void)
{
	int bits;

	if (!session.open || session.in_callback || session.draining) {
		return;
	}
	session.draining = true;
	if (session.exit_requested) {
		session.closing = true;
	}
	if (!session.closing && session.dirty != 0) {
		/* Bits set by mode_refresh itself wait for the next drain. */
		bits = (int)session.dirty;
		session.dirty = 0;
		call_script(SMODE_CB_REFRESH, &bits, 1, NULL);
		if (session.exit_requested) {
			session.closing = true;
		}
	}
	session.draining = false;
	if (session.closing) {
		close_loop();
	}
}

/* A host event: mark it, and unless it is inside a callback or inside the
 * time slider's clear/draw overlay bracket (whose end drains), drain now. */
static void host_event(unsigned bits)
{
	smode_invalidate(bits);
	if (flxtime_data.olay_stack == 0) {
		smode_drain();
	}
}

/*----------------------------------------------------------------------------
 * Host hooks: the time slider and colour changes
 *--------------------------------------------------------------------------*/

/* A frame change: the bits are set before the seek, so that the overlay
 * redraw ending it drains them together. */
#define FRAME_BITS (SMODE_DIRTY_FRAME | SMODE_DIRTY_CMAP)

static void hook_first_frame(void* data)
{
	smode_invalidate(FRAME_BITS);
	session.oflxdata.first_frame(data);
	host_event(0);
}

static void hook_prev_frame(void* data)
{
	smode_invalidate(FRAME_BITS);
	session.oflxdata.prev_frame(data);
	host_event(0);
}

static void hook_next_frame(void* data)
{
	smode_invalidate(FRAME_BITS);
	session.oflxdata.next_frame(data);
	host_event(0);
}

static void hook_last_frame(void* data)
{
	smode_invalidate(FRAME_BITS);
	session.oflxdata.last_frame(data);
	host_event(0);
}

static void hook_seek_frame(SHORT ix, void* data)
{
	smode_invalidate(FRAME_BITS);
	session.oflxdata.seek_frame(ix, data);
	host_event(0);
}

static void hook_clear_overlays(void* data)
{
	if (session.oflxdata.clear_overlays != NULL) {
		session.oflxdata.clear_overlays(data);
	}
	smode_invalidate(SMODE_DIRTY_OVERLAY);
}

/* Called as the outermost clear/draw bracket closes. */
static void hook_draw_overlays(void* data)
{
	if (session.oflxdata.draw_overlays != NULL) {
		session.oflxdata.draw_overlays(data);
	}
	host_event(SMODE_DIRTY_OVERLAY);
}

static void color_changed(void* data, USHORT why)
{
	(void)data;
	host_event((why & NEW_CMAP) ? SMODE_DIRTY_CMAP : SMODE_DIRTY_INK);
}

static void install_hooks(void)
{
	session.oflxdata = flxtime_data;
	if (flxtime_data.first_frame != NULL) {
		flxtime_data.first_frame = hook_first_frame;
	}
	if (flxtime_data.prev_frame != NULL) {
		flxtime_data.prev_frame = hook_prev_frame;
	}
	if (flxtime_data.next_frame != NULL) {
		flxtime_data.next_frame = hook_next_frame;
	}
	if (flxtime_data.last_frame != NULL) {
		flxtime_data.last_frame = hook_last_frame;
	}
	if (flxtime_data.seek_frame != NULL) {
		flxtime_data.seek_frame = hook_seek_frame;
	}
	flxtime_data.clear_overlays = hook_clear_overlays;
	flxtime_data.draw_overlays = hook_draw_overlays;
	add_color_redraw(&color_rn);
}

static void remove_hooks(void)
{
	rem_color_redraw(&color_rn);
	flxtime_data = session.oflxdata;
}

/*----------------------------------------------------------------------------
 * Begin and end
 *--------------------------------------------------------------------------*/

/* Is one of the built-in editors (they have their own panels) up? */
static bool editor_open(void)
{
	return MENU_ISOPEN(&twe_menu) || MENU_ISOPEN(&a3d_menu) || MENU_ISOPEN(&cel_menu) ||
		   MENU_ISOPEN(&tmu_menu);
}

/* Put back what smode_begin changed. */
static void restore_host(void)
{
	remove_hooks();
	if (vl.ptool != session.optool) {
		restore_pentool(session.optool);
	}
	vs.multi = session.omulti;
	rezoom();
	show_mp();
	poco_activation_set_cancel_callback(session.activation, NULL, NULL);
	session.dirty = 0;
	session.open = false;
	session.in_loop = false;
}

Errcode smode_begin(struct PocoActivation* activation)
{
	Errcode err;
	unsigned have;

	last_error[0] = '\0';
	if (session.open) {
		return Err_in_use;
	}
	if (activation == NULL) {
		return Err_null_ref;
	}
	if (!session.requested) {
		return Err_bad_input;
	}
	if (editor_open()) {
		snprintf(last_error, sizeof(last_error), "an editor is open");
		soft_continu_box("smode_editor_open");
		return Err_reported;
	}
	if ((err = resolve_callbacks(activation, &have)) < Success) {
		return err;
	}

	session.activation = activation;
	session.have = have;
	session.closing = false;
	session.failed = false;
	session.result = Success;
	session.dirty = 0;
	session.exit_requested = false;
	session.restart_requested = false;
	session.restart_arg[0] = '\0';
	poco_activation_set_cancel_callback(activation, session_cancel, NULL);

	hide_mp();
	session.optool = vl.ptool;
	session.omulti = vs.multi;
	vs.multi = 0;
	unzoom();
	install_hooks();
	session.open = true;

	err = call_script(SMODE_CB_ENTER, NULL, 0, NULL);
	if (err < Success) {
		/* mode_enter failing, or cancelled, is the end of the session. */
		if (err == Err_abort) {
			session.failed = true;
			session.result = Err_abort;
		}
		restore_host();
		return err;
	}
	smode_drain();
	return Success;
}

Errcode smode_end(void)
{
	if (!session.open) {
		return Success;
	}
	session.closing = true;
	session.in_loop = false;
	if (!session.failed) {
		/* An error in mode_exit is reported; teardown goes on regardless. */
		call_script(SMODE_CB_EXIT, NULL, 0, NULL);
	}
	restore_host();
	return session.result;
}

/*----------------------------------------------------------------------------
 * Events
 *--------------------------------------------------------------------------*/

static Errcode dispatch(int which, const int* args, int argc, bool* used)
{
	Errcode err;
	int result = 0;

	if (used != NULL) {
		*used = false;
	}
	if (!session.open || session.closing || session.in_callback) {
		return Success;
	}
	err = call_script(which, args, argc, &result);
	if (used != NULL) {
		*used = err >= Success && result != 0;
	}
	smode_drain();
	return err;
}

Errcode smode_dispatch_menu(int id)
{
	return dispatch(SMODE_CB_MENU, &id, 1, NULL);
}

Errcode smode_dispatch_key(int key, int mods, bool* used)
{
	int args[2];

	args[0] = key;
	args[1] = mods;
	return dispatch(SMODE_CB_KEY, args, 2, used);
}

Errcode smode_dispatch_button(int id)
{
	return dispatch(SMODE_CB_BUTTON, &id, 1, NULL);
}

Errcode smode_dispatch_click(int view, int x, int y, int buttons, int mods, bool* used)
{
	int args[5];

	args[0] = view;
	args[1] = x;
	args[2] = y;
	args[3] = buttons;
	args[4] = mods;
	return dispatch(SMODE_CB_CLICK, args, 5, used);
}

/*----------------------------------------------------------------------------
 * The session's menu loop
 *--------------------------------------------------------------------------*/

/* Keys the panel did not take: abort, then the script, then the frame
 * keys. */
static bool smode_keys(void)
{
	bool used;

	/* Escape while idle ends the loop with Err_abort: the session closes as
	 * aborted. */
	if (check_toggle_abort()) {
		return true;
	}
	if (JSTHIT(KEYHIT)) {
		smode_dispatch_key(icb.inkey, icb.state, &used);
		if (used || session.closing) {
			return true;
		}
	}
	return common_header_keys();
}

static Errcode default_session(struct PocoActivation* activation)
{
	Errcode err;
	LONG code;

	if ((err = smode_begin(activation)) < Success) {
		return err;
	}
	if (!session.closing) {
		smode_menu_set_title(session.name);
		session.in_loop = true;
		menu_to_quickcent(&smode_menu);
		code = do_menuloop(vb.screen, &smode_menu, NULL, NULL, smode_keys);
		session.in_loop = false;
		if (code < Success && session.result >= Success) {
			session.result = (Errcode)code;
		}
	}
	return smode_end();
}

Errcode smode_run_session(struct PocoActivation* activation, bool* restart, char* restart_arg,
						  size_t size)
{
	Errcode err;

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

	if (session_runner != NULL) {
		err = session_runner(activation, session_runner_data);
		if (session.open) {
			Errcode end_err = smode_end();

			if (err >= Success) {
				err = end_err;
			}
		}
	} else {
		err = default_session(activation);
	}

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
