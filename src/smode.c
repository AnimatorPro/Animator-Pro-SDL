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
#include "redo.h"
#include "reqlib.h"
#include "smode.h"
#include "softmenu.h"
#include "timemenu.h"
#include "timesels.h"
#include "tween.h"
#include "vpsubs.h"
#include "zoom.h"
#include "undo_redo/undo_redo.h"

/* Must follow every header that still declares the old global. */
#include "ani_builtin_err.h"

extern void po_init_abort_control(int abortable, void* handler);
extern bool po_get_abortable(void);
extern bool po_confirm_abort(void);

/* A callback runs this long before the first poll for the abort key, and
 * polls no more often than this after it: poll_abort's interval. */
#define SMODE_ABORT_POLL_MS 450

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

/* ModeSetChecked / ModeSetDisabled states, by pull-down item. */
#define SMODE_PULL_STATES 128

typedef struct smode_pull_state {
	SHORT id;
	signed char checked;  /* -1: not set */
	signed char disabled; /* -1: not set */
} Smode_pull_state;

typedef struct smode_session {
	struct PocoActivation* activation;
	char script_path[PATH_SIZE];
	/* request recorded by EnterMode(), consumed when the session runs */
	bool requested;
	char name[SMODE_NAME_SIZE];
	unsigned flags;
	/* lifecycle */
	bool open;        /* the session is running */
	bool in_callback; /* a named call is on the stack */
	bool draining;    /* smode_drain is handing out the dirty mask */
	bool in_loop;     /* the session's menu loop is running */
	bool in_tool;     /* the host is running a pen tool in a view */
	bool closing;     /* the loop is to end; smode_end closes */
	bool failed;      /* a callback failed: no mode_exit */
	long abort_poll_at; /* pj_clock_1000 at which the callback next polls for abort */
	Errcode result;   /* what smode_end returns */
	unsigned dirty;   /* SMODE_DIRTY_* accumulated since the last drain */
	unsigned have;    /* 1 << SMODE_CB_* for each callback the script defines */
	int exit_code;
	bool exit_requested;
	bool restart_requested;
	char restart_arg[PATH_SIZE];
	/* the companion .mu and what came from it */
	Softmenu sm;
	bool sm_open;
	Menuhdr pull;
	bool pull_loaded;
	bool panel_loaded;
	Smode_pull_state pull_states[SMODE_PULL_STATES];
	int pull_state_count;
	/* saved host state */
	Minitime_data oflxdata;
	struct pentool* optool;
	BYTE omulti;
	/* undo (4.9) */
	bool barrier_entry; /* main crossed a history barrier; its fresh entry is on top */
	bool undo_session;  /* MODE_UNDO_SESSION: undo_session_begin is in force */
	VFUNC oundo;        /* MODE_UNDO_SESSION: vl.undoit / vl.redoit, cleared meanwhile */
	VFUNC oredo;
	int pending_undo; /* ModeUndo / ModeRedo: SMODE_UNDO_* after the callback */
} Smode_session;

#define SMODE_UNDO_NONE 0
#define SMODE_UNDO_UNDO 1
#define SMODE_UNDO_REDO 2

static Smode_session session;
static Smode_runner session_runner;
static void* session_runner_data;
static Smode_reporter session_reporter;
static void* session_reporter_data;
static Smode_abort_check session_abort_check;
static void* session_abort_data;
static bool (*session_abort_confirm)(void);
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

void smode_set_abort_confirm(bool (*confirm)(void))
{
	session_abort_confirm = confirm;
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

void smode_set_in_tool(bool in_tool)
{
	session.in_tool = session.open && in_tool;
}

bool smode_in_tool(void)
{
	return session.in_tool;
}

/*----------------------------------------------------------------------------
 * Callbacks
 *--------------------------------------------------------------------------*/

bool smode_poll_abort_key(bool (*confirm)(void))
{
	if (!po_get_abortable() || !poll_take_key(ESCKEY)) {
		return false;
	}
	return confirm != NULL ? confirm() : po_confirm_abort();
}

/* Asked by the interpreter, during a callback, whether to cancel it.  A
 * callback that has run SMODE_ABORT_POLL_MS polls for Escape at that
 * interval for as long as it runs.  Unlike po_check_abort (main's check,
 * which any key or a right click answers), nothing else cancels it; other
 * keys and clicks the poll reads are dropped (owner decision
 * abort-poll-design). */
static int session_cancel(void* data)
{
	long now;

	(void)data;
	if (session_abort_check != NULL) {
		return session_abort_check(session_abort_data);
	}
	now = pj_clock_1000();
	if (now - session.abort_poll_at < 0) {
		return 0;
	}
	session.abort_poll_at = now + SMODE_ABORT_POLL_MS;
	return smode_poll_abort_key(session_abort_confirm) ? 1 : 0;
}

static bool shape_is(const PocoTypeShape* shape, uint32_t base)
{
	return shape->base_type == base && shape->pointer_depth == 0 && shape->array_rank == 0 &&
		   shape->is_function == 0;
}

/* Is a parameter shape Poco's int? */
static bool shape_is_int(const PocoTypeShape* shape)
{
	return shape_is(shape, POCO_BASE_TYPE_INT);
}

/* Is a return shape an integer no wider than int?  Poco's Boolean is a
 * char; such a result comes back promoted to an int. */
static bool shape_is_int_result(const PocoTypeShape* shape)
{
	return shape_is(shape, POCO_BASE_TYPE_CHAR) || shape_is(shape, POCO_BASE_TYPE_UCHAR) ||
		   shape_is(shape, POCO_BASE_TYPE_SHORT) || shape_is(shape, POCO_BASE_TYPE_USHORT) ||
		   shape_is(shape, POCO_BASE_TYPE_INT) || shape_is(shape, POCO_BASE_TYPE_UINT);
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
	if (cb->returns_int ? !shape_is_int_result(&shape) : !shape_is(&shape, POCO_BASE_TYPE_VOID)) {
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
	session.abort_poll_at = pj_clock_1000() + SMODE_ABORT_POLL_MS;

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
	/* Nothing typed or clicked while it ran answers the report. */
	discard_input();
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

	if (!session.open || session.in_callback || session.in_tool || session.draining) {
		return;
	}
	session.draining = true;
	if (session.exit_requested) {
		session.closing = true;
	}
	if (!session.closing) {
		/* the native view service hears what changed, then the views
		 * re-render, all before mode_refresh */
		smode_views_drain(session.dirty);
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
	/* Flipping through a mode's frames is not animation: no Play. */
	flxtime_data.play_it = NULL;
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

/*----------------------------------------------------------------------------
 * The companion .mu: menu bar, panel labels, strings
 *--------------------------------------------------------------------------*/

static void smode_selit(Menuhdr* mh, SHORT hit)
{
	(void)mh;
	smode_dispatch_menu(hit);
}

static int smode_dopull(Menuhdr* mh)
{
	smode_apply_pull_state();
	return menu_dopull(mh);
}

static void close_companion(void)
{
	if (session.panel_loaded) {
		smode_panel_free();
		session.panel_loaded = false;
	}
	if (session.pull_loaded) {
		smu_free_pull(&session.pull);
		session.pull_loaded = false;
	}
	if (session.sm_open) {
		smu_cleanup(&session.sm);
		session.sm_open = false;
	}
	session.pull_state_count = 0;
}

/* Open the script's .mu and load the mode's pull-down and panel labels. */
static Errcode open_companion(void)
{
	char path[PATH_SIZE];
	char* suffix;
	Errcode err;

	if (strlen(session.script_path) + 4 > sizeof(path)) {
		return Err_bad_input;
	}
	strcpy(path, session.script_path);
	suffix = pj_get_path_suffix(path);
	strcpy(suffix, ".mu");

	if ((err = smu_init(&session.sm, path)) < Success) {
		snprintf(last_error, sizeof(last_error), "%s: can't open the mode's menu file", path);
		soft_continu_box("!%s", "smode_no_mu", path);
		return Err_reported;
	}
	session.sm_open = true;
	/* the menu bar's titles centred, however many the mode has */
	err = load_soft_pull_from(&session.sm, &session.pull, -1, session.name, SMODEP_MUID,
							  smode_selit, smode_dopull);
	if (err < Success) {
		snprintf(last_error, sizeof(last_error), "%s: no Pull %s", path, session.name);
		close_companion();
		return Err_reported;
	}
	session.pull_loaded = true;
	if ((err = smode_panel_load(&session.sm, session.name)) < Success) {
		/* Already reported. */
		snprintf(last_error, sizeof(last_error), "%s: bad NameString %s_panel", path, session.name);
		close_companion();
		return Err_reported;
	}
	session.panel_loaded = true;
	return Success;
}

struct menuhdr* smode_pull(void)
{
	return session.open && session.pull_loaded ? &session.pull : NULL;
}

static Smode_pull_state* pull_state(int id)
{
	Smode_pull_state* st;
	int i;

	for (i = 0; i < session.pull_state_count; ++i) {
		if (session.pull_states[i].id == id) {
			return &session.pull_states[i];
		}
	}
	if (session.pull_state_count >= SMODE_PULL_STATES) {
		return NULL;
	}
	st = &session.pull_states[session.pull_state_count++];
	st->id = (SHORT)id;
	st->checked = -1;
	st->disabled = -1;
	return st;
}

void smode_set_checked(int id, bool on)
{
	Smode_pull_state* st;

	if (!session.open || (st = pull_state(id)) == NULL) {
		return;
	}
	st->checked = on ? 1 : 0;
}

void smode_set_disabled(int id, bool off)
{
	Smode_pull_state* st;

	if (!session.open || (st = pull_state(id)) == NULL) {
		return;
	}
	st->disabled = off ? 1 : 0;
}

/* The pull-down's item id, or NULL; unlike id_to_pull, quiet. */
static Pull* find_item(Menuhdr* mh, SHORT id)
{
	Pull* p;
	Pull* ip;

	for (p = mh->mbs; p != NULL; p = p->next) {
		if (p->id == id) {
			return p;
		}
		if (p->children == NULL) {
			continue;
		}
		for (ip = p->children->children; ip != NULL; ip = ip->next) {
			if (ip->id == id) {
				return ip;
			}
		}
	}
	return NULL;
}

void smode_apply_pull_state(void)
{
	Smode_pull_state* st;
	Pull* item;
	int i;

	if (!session.open || !session.pull_loaded) {
		return;
	}
	for (i = 0; i < session.pull_state_count; ++i) {
		st = &session.pull_states[i];
		if ((item = find_item(&session.pull, st->id)) == NULL) {
			continue;
		}
		if (st->checked >= 0 && item->data != NULL && ((char*)item->data)[0] != '\0') {
			pul_xflag(&session.pull, st->id, st->checked != 0);
		}
		if (st->disabled >= 0) {
			set_pul_disable(&session.pull, st->id, st->disabled != 0);
		}
	}
}

int smode_string(const char* key, char* buf, int size)
{
	char symname[SMODE_NAME_SIZE + 8];
	char* text = NULL;
	Errcode err;
	int len;

	if (buf == NULL || size <= 0) {
		return Err_bad_input;
	}
	buf[0] = '\0';
	if (!session.open || !session.sm_open) {
		return Err_not_found;
	}
	if (key == NULL) {
		return Err_bad_input;
	}
	snprintf(symname, sizeof(symname), "%s_text", session.name);
	/* Does not report: a missing key is the script's to handle. */
	err = smu_load_name_text(&session.sm, symname, (char*)key, &text);
	if (err < Success) {
		return err == Err_not_enough_fields ? Err_not_found : err;
	}
	len = (int)strlen(text);
	if (len >= size) {
		memcpy(buf, text, (size_t)size - 1);
		buf[size - 1] = '\0';
		len = Err_too_big;
	} else {
		strcpy(buf, text);
	}
	smu_free_text(&text);
	return len;
}

/*----------------------------------------------------------------------------
 * Undo policies
 *--------------------------------------------------------------------------*/

static bool live_undo(void)
{
	return (session.flags & SMODE_UNDO_LIVE) != 0;
}

/* MODE_UNDO_SESSION: as Tween does, the visit is one step and the undo keys
 * are off.  MODE_UNDO_LIVE: Home's undo stays; the entry main took after a
 * history barrier (blank frames, before main loaded anything) goes, so the
 * bottom of the stack is the state main left. */
static void begin_undo_policy(void)
{
	if (live_undo()) {
		if (session.barrier_entry && undo_available()) {
			undo_pop();
		}
		session.barrier_entry = false;
		return;
	}
	session.oundo = vl.undoit;
	session.oredo = vl.redoit;
	vl.undoit = NULL;
	vl.redoit = NULL;
	undo_session_begin();
	session.undo_session = true;
}

static void end_undo_policy(void)
{
	if (!session.undo_session) {
		return;
	}
	session.undo_session = false;
	vl.undoit = session.oundo;
	vl.redoit = session.oredo;
	undo_session_end();
}

void smode_note_barrier_entry(void)
{
	if (!session.open) {
		session.barrier_entry = true;
	}
}

Errcode smode_undo_step(void)
{
	Errcode err;

	if (!session.open || !session.in_callback) {
		return Err_uninit;
	}
	if (!live_undo()) {
		return Success; /* the visit is the step */
	}
	/* Step out of the callback's run suppression for the one push, as
	 * poco_undo_after_barrier does. */
	undo_run_leave();
	err = undo_refuse_failed_push(undo_begin(UNDO_FRAME));
	undo_run_enter();
	return err < Success ? err : Success;
}

/* Home's Undo (or Redo), and the views told the frame changed. */
static void run_undo(bool redo)
{
	if (redo) {
		menu_doredo_undo();
	} else {
		menu_doundo();
	}
	/* the undo restored the frame: the module re-reads all of it */
	smode_texture_changed(NULL);
	host_event(SMODE_DIRTY_PIXELS | SMODE_DIRTY_CMAP);
}

/* MODE_UNDO_LIVE: Home's Undo and Redo keys. */
static bool live_undo_keys(void)
{
	if (!live_undo() || !JSTHIT(KEYHIT)) {
		return false;
	}
	if (hit_undo_key()) {
		run_undo(false);
	} else if (home_key_pressed(icb.inkey, ISDOWN(KBSHIFT) != 0) == menu_doredo_undo) {
		run_undo(true);
	} else {
		return false;
	}
	return true;
}

Errcode smode_request_undo(bool redo)
{
	if (!session.open || !session.in_callback) {
		return Err_uninit;
	}
	if (!live_undo()) {
		return Success; /* the visit is one step: nothing to undo inside it */
	}
	session.pending_undo = redo ? SMODE_UNDO_REDO : SMODE_UNDO_UNDO;
	return Success;
}

/* Put back what smode_begin changed. */
static void restore_host(void)
{
	/* The views go first: their zoom is given back before the session's
	 * rezoom() reopens the user's zoom window. */
	smode_views_end();
	remove_hooks();
	if (vl.ptool != session.optool) {
		restore_pentool(session.optool);
	}
	vs.multi = session.omulti;
	rezoom();
	show_mp();
	poco_activation_set_cancel_callback(session.activation, NULL, NULL);
	close_companion();
	end_undo_policy();
	session.dirty = 0;
	session.open = false;
	session.in_loop = false;
	session.in_tool = false;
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
	if ((err = open_companion()) < Success) {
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

	begin_undo_policy();
	hide_mp();
	session.optool = vl.ptool;
	session.omulti = vs.multi;
	vs.multi = 0;
	unzoom();
	smode_views_begin();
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
	/* What was typed during the session's last callbacks is not for Home
	 * or a restarted main. */
	discard_input();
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
	if (!session.open || session.closing || session.in_callback || session.in_tool) {
		return Success;
	}
	session.pending_undo = SMODE_UNDO_NONE;
	err = call_script(which, args, argc, &result);
	if (used != NULL) {
		*used = err >= Success && result != 0;
	}
	/* ModeUndo / ModeRedo, outside the callback's undo suppression */
	if (session.pending_undo != SMODE_UNDO_NONE && session.open && !session.closing) {
		bool redo = session.pending_undo == SMODE_UNDO_REDO;

		session.pending_undo = SMODE_UNDO_NONE;
		run_undo(redo);
	}
	session.pending_undo = SMODE_UNDO_NONE;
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
 * keys, then (MODE_UNDO_LIVE) Undo and Redo. */
bool smode_keys(void)
{
	bool used;

	/* Escape while idle ends the loop with Err_abort: the session closes as
	 * aborted. */
	if (check_toggle_abort()) {
		return true;
	}
	if (JSTHIT(KEYHIT)) {
		smode_dispatch_key(icb.inkey, smode_modifiers(), &used);
		if (used || session.closing) {
			return true;
		}
		if (icb.inkey == DARROW) {
			/* The header's Play key: no Play in a session. */
			return true;
		}
	}
	if (common_header_keys()) {
		return true;
	}
	return live_undo_keys();
}

Errcode smode_menu_loop(void)
{
	LONG code;

	if (!session.open) {
		return Err_uninit;
	}
	if (session.in_loop || session.in_callback) {
		return Err_in_use;
	}
	if (session.closing) {
		return Success;
	}
	session.in_loop = true;
	menu_to_quickcent(&smode_menu);
	code = do_menuloop(vb.screen, &smode_menu, NULL, &session.pull, smode_keys);
	session.in_loop = false;
	/* However the loop ended (Escape closes it directly), the session is
	 * done: smode_end closes it. */
	session.closing = true;
	if (code < Success && session.result >= Success) {
		session.result = (Errcode)code;
	}
	return code < Success ? (Errcode)code : Success;
}

static Errcode default_session(struct PocoActivation* activation)
{
	Errcode err;

	if ((err = smode_begin(activation)) < Success) {
		return err;
	}
	smode_menu_loop();
	return smode_end();
}

Errcode smode_run_session(struct PocoActivation* activation, const char* script_path, bool* restart,
						  char* restart_arg, size_t size)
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
	if (script_path == NULL || strlen(script_path) >= sizeof(session.script_path)) {
		session.requested = false;
		return Err_bad_input;
	}
	strcpy(session.script_path, script_path);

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

/* Builtins refused as soon as EnterMode() has been asked for, not only once
 * the session is open: they would take the script away from its mode. */
static const char* const forbidden_on_request[] = {"PocoChainTo", "system"};

static int forbidden_count;
static char forbidden_last[32];

bool po_smode_forbidden(const char* name)
{
	bool refuse = session.open;
	size_t i;

	if (name == NULL) {
		name = "";
	}
	if (!refuse && session.requested) {
		for (i = 0; i < sizeof(forbidden_on_request) / sizeof(forbidden_on_request[0]); ++i) {
			if (strcmp(name, forbidden_on_request[i]) == 0) {
				refuse = true;
				break;
			}
		}
	}
	if (!refuse) {
		return false;
	}
	++forbidden_count;
	strncpy(forbidden_last, name, sizeof(forbidden_last) - 1);
	forbidden_last[sizeof(forbidden_last) - 1] = '\0';
	soft_continu_box("!%s", "smode_forbidden", name);
	/* Stop the script as the abort key would: quietly, since this is the
	 * report, and leaving an open session open. */
	builtin_err = (Errcode)POCO_STATUS_ABORTED;
	return true;
}

int smode_forbidden_count(void)
{
	return forbidden_count;
}

const char* smode_forbidden_last(void)
{
	return forbidden_last;
}
