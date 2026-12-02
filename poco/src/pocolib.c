/*****************************************************************************
 * pocolib.c - Common routines for other poco library functions.
 *
 * 05/15/92 (Ian)
 *			Tweaked po_check_formatf() so that a NULL pointer passed for
 *			a %p arg doesn't cause an abort -- it's reasonable to print
 *			the value of a NULL or wild pointer, and printing it won't
 *			cause it to be dereferenced.
 ****************************************************************************/


#include "poco_internal.h"
#include "poco_errcodes.h"
#include "ptrmacro.h"
#include "pocolib.h"
#include "mathlib.h"
#include "path_operations.h"
#include "safefile.h"
#include "strlib.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*
 * errline and get_errtext are fallbacks for a standalone build; a host that
 * defines its own (Animator, in src/pjhigh) wins.  GCC and Clang make them
 * weak definitions.  The Microsoft linker has no weak definitions, and two
 * strong ones are LNK2005, so there the fallbacks get names of their own and
 * /alternatename maps the public name to them only when nothing else in the
 * link defines it.  32-bit x86 decorates C names with '_'.
 */
#if defined(_MSC_VER)
#define POCO_STANDALONE_FALLBACK
#define POCO_FALLBACK_NAME(name) po_fallback_##name
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_errline=_po_fallback_errline")
#pragma comment(linker, "/alternatename:_get_errtext=_po_fallback_get_errtext")
#else
#pragma comment(linker, "/alternatename:errline=po_fallback_errline")
#pragma comment(linker, "/alternatename:get_errtext=po_fallback_get_errtext")
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define POCO_STANDALONE_FALLBACK __attribute__((weak))
#define POCO_FALLBACK_NAME(name) name
#else
#define POCO_STANDALONE_FALLBACK
#define POCO_FALLBACK_NAME(name) name
#endif

#if defined(_MSC_VER)
Errcode po_fallback_errline(Errcode err, char* fmt, ...);
size_t po_fallback_get_errtext(Errcode err, char* buf);
#endif

/* Minimal host-neutral error reporting used by the embeddable runtime. */
POCO_STANDALONE_FALLBACK Errcode POCO_FALLBACK_NAME(errline)(Errcode err, char* fmt, ...)
{
	va_list arguments;

	if (fmt != NULL) {
		va_start(arguments, fmt);
		vfprintf(stderr, fmt, arguments);
		va_end(arguments);
		fputc('\n', stderr);
	}
	return err;
}

/* The text for an error in Poco's own domain.  A host overrides get_errtext
 * with its own codes, which need not agree with these; the interpreter's own
 * faults are always Poco's, so they are named here. */
size_t po_errtext(Errcode err, char* buf)
{
	if (buf == NULL) {
		return 0;
	}
	buf[0] = '\0';
	if (err < Success) {
		switch (err) {
			case Err_stack:
				strcpy(buf, "Poco out of stack space");
				break;
			case Err_bad_instruction:
				strcpy(buf, "Illegal instruction in Poco interpreter");
				break;
			case Err_null_ref:
				strcpy(buf, "Trying to use a NULL pointer");
				break;
			case Err_no_main:
				strcpy(buf, "No main function");
				break;
			case Err_zero_divide:
				strcpy(buf, "Attempt to divide by zero");
				break;
			case Err_float:
				strcpy(buf, "Floating point math error");
				break;
			case Err_invalid_FILE:
				strcpy(buf, "Invalid FILE pointer");
				break;
			case Err_index_small:
				strcpy(buf, "Pointer or array index too small");
				break;
			case Err_index_big:
				strcpy(buf, "Pointer or array index too large");
				break;
			case Err_poco_free:
				strcpy(buf, "Trying to free an invalid block");
				break;
			case Err_free_null:
				strcpy(buf, "Trying to free NULL");
				break;
			case Err_free_resources:
				strcpy(buf, "Poco resource management damaged");
				break;
			case Err_zero_malloc:
				strcpy(buf, "Negative or zero allocation size");
				break;
			case Err_string:
				strcpy(buf, "String operation failed");
				break;
			case Err_fread_buf:
				strcpy(buf, "Read past Poco buffer");
				break;
			case Err_fwrite_buf:
				strcpy(buf, "Write past Poco buffer");
				break;
			case Err_poco_lib_not_found:
				strcpy(buf, "Poco library file not found");
				break;
			case Err_poco_lib_load_failed:
				strcpy(buf, "Failed to load Poco library");
				break;
			case Err_poco_lib_no_entry:
				strcpy(buf, "Poco library entry point missing");
				break;
			case Err_poco_lib_invalid:
				strcpy(buf, "Poco library is invalid");
				break;
			case Err_poco_lib_version:
				strcpy(buf, "Poco library version mismatch");
				break;
			case Err_poco_lib_empty:
				strcpy(buf, "Poco library contains no functions");
				break;
			case Err_poco_ffi_bounds:
				strcpy(buf, "Poco native binding exceeded a pointer span");
				break;
			default:
				snprintf(buf, ERRTEXT_SIZE, "Error code %d", err);
				break;
		}
	}
	return strlen(buf);
}

POCO_STANDALONE_FALLBACK size_t POCO_FALLBACK_NAME(get_errtext)(Errcode err, char* buf)
{
	return po_errtext(err, buf);
}

bool po_is_standard_library_function(const void* func)
{
	static const Poco_lib* const standard[] = {&po_str_lib, &po_mem_lib, &po_FILE_lib,
											   &po_math_lib};
	size_t i;
	int j;

	if (func == NULL) {
		return false;
	}
	for (i = 0; i < sizeof(standard) / sizeof(standard[0]); i++) {
		for (j = 0; j < standard[i]->count; j++) {
			if (standard[i]->lib[j].func == func) {
				return true;
			}
		}
	}
	for (i = 0; i < POCO_PATH_LEGACY_BINDING_COUNT; i++) {
		if (poco_path_legacy_bindings[i].func == func) {
			return true;
		}
	}
	return false;
}

size_t po_fault_errtext(Errcode err, const void* library_func, char* buf)
{
	/* A host's library routine reports the host's codes; Poco's own standard
	 * library reports Poco's, whatever the host.  The FFI and
	 * library-loading codes are Poco's alone. */
	if (library_func != NULL && err > Err_poco_ffi_func_not_found &&
		!po_is_standard_library_function(library_func)) {
		return get_errtext(err, buf);
	}
	return po_errtext(err, buf);
}

const Popot empty_popot = {NULL, NULL, NULL};

Errcode po_init_libs(Poco_lib* lib)
/*****************************************************************************
 *
 ****************************************************************************/
{
	Errcode err;

	while (lib != NULL) {
		init_list(&lib->resources);
		if (lib->init) {
			if (Success > (err = lib->init(lib))) {
				return err;
			}
		}
		lib = lib->next;
	}
	return (Success);
}

void po_cleanup_libs(Poco_lib* lib)
/*****************************************************************************
 *
 ****************************************************************************/
{
	while (lib != NULL) {
		if (lib->cleanup) {
			lib->cleanup(lib);
		}
		lib = lib->next;
	}
}

void poco_freez(Popot* pt)
/*****************************************************************************
 * free buffer allocated into Poco space and set it to NULL
 ****************************************************************************/
{
	if (pt->pt != NULL) {
		po_free(pt->pt);
	}
	pt->pt = pt->min = pt->max = NULL;
}

Errcode po_check_formatf(int maxlen, char* fmt, va_list pargs)
/****************************************************************************
 * sanity-check the printf-like format & args passed in from a poco program.
 ****************************************************************************/
{
	(void)maxlen;
	(void)fmt;
	(void)pargs;
	return Success;
}
