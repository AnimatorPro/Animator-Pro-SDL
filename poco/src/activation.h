/*******************************************************************************
 * activation.h - Internal immutable-program/per-run-activation boundary.
 *
 * This header defines the immutable-program / per-run-activation ownership model.
 ******************************************************************************/

#ifndef POCO_ACTIVATION_H
#define POCO_ACTIVATION_H

#include "poco_internal.h"
#include "poco_ffi.h"
#include "standard_library.h"

struct Poco_registered_library;

/*
 * A run receives an activation-local view of its owner VM.  Registered
 * libraries, hooks, and the pointer registry remain borrowed services, while
 * the active activation and diagnostics are private to the run.
 */
struct PocoVm {
	Names* include_dirs;
	Names* library_dirs;
	Names* library_dirs_tail;
	struct Poco_registered_library* libraries;
	struct Poco_registered_library* libraries_tail;
	PocoDiagnosticCallback diagnostic_callback;
	void* diagnostic_user_data;
	int verbose;
	int poe_libraries_disabled;
	PocoModuleHooks module_hooks;
	char last_error[512];
	/* Return buffer for the strerror() binding.  Per-VM so two VMs on two
	 * threads do not hand each other's text back to poco code. */
	char strerror_text[ERRTEXT_SIZE];
	void* diagnostic_lock;
	PocoPointerRegistry* pointer_registry;
	struct PocoActivation* activation;
	int standard_library_registered;
	int trusted_graph_library_registered;
	int untrusted_expression_library_registered;
	/*
	 * Opt-in run-time hardening for hosts that run untrusted programs.  When
	 * set, every indirect dereference of a script-minted (non host-registered)
	 * pointer must have its whole access range fall inside VM-owned memory (the
	 * activation data segment, the interpreter stack, the FFI struct-return
	 * buffer, or - for reads only - the program's string literals); anything
	 * else is refused with POCO_STATUS_FFI_BOUNDS rather than touching host
	 * memory.  Off by default, so existing embedders are unaffected.  Set
	 * through poco_vm_set_untrusted_pointers().
	 */
	int untrusted_pointers_enabled;
	int program_count;
	int destroy_requested;
};

typedef struct Poco_program_library {
	struct Poco_program_library* next;
	Poco_lib library;
	Lib_proto* prototypes;
	PocoLibrary* public_library;
	PocoLibrary public_library_storage;
	PocoLibraryRuntimeCleanup runtime_cleanup;
	int initialized;
} Poco_program_library;

/*
 * The bytes of one string literal, NUL included.  Poco_program_code keeps these
 * sorted by start so the untrusted-pointer check can find a literal by binary
 * search; each literal is its own allocation, so there is no single range.
 */
typedef struct PoLiteralSpan {
	const char* start;
	size_t size;
} PoLiteralSpan;

/*
 * Compiled artifacts owned by PocoProgram.  Once compilation publishes a
 * program, every field below is read-only until program destruction.  The
 * pointees are const here so new run paths cannot accidentally use this type to
 * mutate shared code.  allocation_owner is an opaque lifetime token used only
 * when the program is destroyed; it is never per-run state.
 */
typedef struct Poco_program_code {
	long stack_size;
	long data_size;
	const Func_frame* functions;
	const PoLiteral* literals;
	const PoLiteralSpan* literal_spans;
	size_t literal_span_count;
	const Func_frame* prototypes;
	const Po_FuncMap* ffi_bindings;
	const Poco_lib* builtin_libraries;
	const Poco_lib* loaded_libraries;
	const Poco_program_library* program_libraries;
	const void* allocation_owner;
} Poco_program_code;

/*
 * Per-activation FFI state: the libffi cif cache, the scratch buffer struct
 * returns are marshalled through, and the counters the cif-cache tests read.
 *
 * activation_magic identifies a PocoActivation to po_ffi_call(), which also
 * accepts the NULL-activation path used by descriptor-level tests.
 */
typedef struct PocoFfiState {
	uint64_t activation_magic;
	struct po_ffi_activation_call* calls;
	void* struct_result_allocation;
	void* struct_result;
	size_t struct_result_capacity;
	size_t fixed_call_prep_count;
	size_t variadic_call_prep_count;
	size_t per_call_allocation_count;
	size_t fixed_call_cache_hit_count;
} PocoFfiState;

#define POCO_FFI_ACTIVATION_MAGIC UINT64_C(0x504f434f46464941)

/*
 * One independently allocatable execution of a const PocoProgram.
 *
 * Ownership:
 * - stack/data, callback_frames, runtime library lists, and variadic storage are
 *   activation-owned and must be reset or freed with the activation;
 * - program and vm are borrowed references whose owners outlive the activation;
 * - pointer_registry is an activation-owned borrowed-span overlay over the
 *   VM-owned registry;
 * - run options, result, builtin_error, and the POE walk cursor are values local
 *   to this activation.
 *
 * The runtime-library lists are activation-local copies of the immutable
 * definitions in Poco_program_code.  This keeps their embedded resource lists,
 * init/cleanup state, runtime local_data, module wrapper state, and list cursors
 * out of the shared program.  callback_frames similarly prevent
 * Func_frame::run_env from becoming a write into shared compiled frames.
 */
/*
 * The run-time error the innermost failing run met, kept so the host's report
 * can name it: the error, the function it happened in and the line of that
 * function's own source unit.  Each public entry point clears it before it
 * runs; the first fault recorded after that wins, so an outer run unwinding
 * from a failed nested one keeps the nested run's cause.
 */
typedef struct Poco_fault {
	int recorded;
	Errcode err;
	int outside_vm_region;
	const Func_frame* frame;
	const char* library_function;
	const void* library_code; /* the routine library_function names */
	long line;
	size_t source_index;
} Poco_fault;

struct PocoActivation {
	const PocoProgram* program;
	const Poco_program_code* code;

	char* stack;
	long stack_size;
	char* data;
	long data_size;
	bool (*check_abort)(void* data);
	void* check_abort_data;
	/*
	 * The host's cancellation callback, owned by the activation rather than by
	 * the frame that installed it.  check_abort_data points at the activation
	 * itself while a cancellable call runs, so nothing the interpreter borrows
	 * can outlive its owner.
	 */
	PocoCancelCallback cancel_callback;
	void* cancel_user_data;
	/*
	 * Host configuration like the cancel callback: survives reset.  In
	 * POCO_LIBRARY_SCOPE_ACTIVATION a top-level call leaves the libraries
	 * initialised; reset and destroy clean them up.
	 */
	PocoLibraryScope library_scope;
	/* Host configuration too: the trace file set by
	 * poco_activation_set_trace_file (owned), NULL for stdout. */
	char* host_trace_file;
	/* Where the current run's trace goes: the run's options, else the host's. */
	const char* trace_file;
	/* Borrowed destination for the DEVELOPMENT instruction trace; NULL = off. */
	FILE* instruction_trace;
	long* err_line;
	PoBoolean enable_debug_trace;
	Pt_num result;
	Errcode builtin_error;
	Poco_fault fault;
	unsigned int run_depth;
	size_t debug_call_depth;
	int needs_reset;
	int initialized;
	int libraries_initialized;
	void* main_argv_allocation;

	Po_FFI_Variadic_Descriptor variadic;
	PocoFfiState ffi;
	Func_frame* callback_frames;
	Poco_lib* builtin_libraries;
	Poco_lib* loaded_libraries;
	Poco_lib* findpoe_next;
	Poco_program_library* program_libraries;
	void (*debug_hook)(struct PocoActivation* activation, Code* instruction, void* stack_area,
					   void* frame_base);
	PocoDebugSession* debug_session;

	PocoVm* vm;
	PocoPointerRegistry* pointer_registry;
};

Errcode poco_activation_create(const PocoProgram* program, const Poco_program_code* code,
							   PocoVm* owner_vm, PocoActivation** out_activation);
void poco_activation_destroy(PocoActivation* activation);
Errcode poco_activation_reset_state(PocoActivation* activation);
Errcode poco_activation_marshal_main_argv(PocoActivation* activation, int argc, char* const* argv,
										  Popot* out_argv);
void poco_activation_release_main_argv(PocoActivation* activation);
Func_frame* poco_activation_callback_handle(PocoActivation* activation,
											const Func_frame* compiled_frame);

/*
 * The interpreter's abort hook for a host cancellation callback.  Its context
 * is the PocoActivation, whose lifetime covers every call it runs.
 */
bool po_activation_cancel_requested(void* context);

/*
 * Point the interpreter's abort hook at this activation's installed cancel
 * callback, returning the previous hook so the caller can restore it.  With no
 * callback installed the hook is left exactly as it was.
 */
void po_activation_push_cancel_hook(PocoActivation* activation, bool (**out_previous)(void*),
									void** out_previous_data);
void po_activation_pop_cancel_hook(PocoActivation* activation, bool (*previous)(void*),
								   void* previous_data);

/* Copy a finished run's private diagnostic text into the shared program VM. */
void po_activation_publish_last_error(PocoActivation* activation);

/* Linear lookup of a compiled function by name; NULL when there is none. */
const Func_frame* po_activation_find_function(const PocoActivation* activation, const char* name);

/* Run a named entry with marshalled arguments, initializing the activation's
 * libraries first and tearing them down again at the outermost call. */
Errcode po_activation_run_entry_values(PocoActivation* activation, const char* entry,
									   const PocoCallbackValue* values, size_t value_count,
									   Pt_num* result);

/* Inline so the call path that builds a result value per invocation does not
 * pay a cross-translation-unit call for a two-field struct. */
static inline PocoCallbackValue po_invalid_callback_value(void)
{
	PocoCallbackValue value = {POCO_CALLBACK_VALUE_INVALID, {0}};

	return value;
}

Errcode po_ffi_activation_calls_create(PocoActivation* activation);
void po_ffi_activation_calls_reset(PocoActivation* activation);
void po_ffi_activation_calls_release(PocoActivation* activation);

#endif /* POCO_ACTIVATION_H */
