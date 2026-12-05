/*******************************************************************************
 * mathlib.c - Native math bindings.
 * The pointer-free part of the ANSI math library, plus the errno/signal
 * trapping that turns a domain or range error into a Poco runtime error.
 ******************************************************************************/

#include "pocolib.h"
#include <math.h>
#include <signal.h>
#include "poco_errcodes.h"
#include "ptrmacro.h"
#include "standard_library.h"
#include "mathlib.h"


/*
 * The tables point at these rather than at the C library's functions: with
 * the DLL runtime (MSVC /MD) those are imported, and the address of an
 * imported function is not a constant a static table can be built from.
 */
#define PO_MATH1(f) \
	static double po_##f(double x) { return f(x); }
#define PO_MATH2(f) \
	static double po_##f(double x, double y) { return f(x, y); }

PO_MATH1(acos)
PO_MATH1(asin)
PO_MATH1(atan)
PO_MATH1(ceil)
PO_MATH1(cos)
PO_MATH1(cosh)
PO_MATH1(exp)
PO_MATH1(fabs)
PO_MATH1(floor)
PO_MATH1(log)
PO_MATH1(log10)
PO_MATH1(sin)
PO_MATH1(sinh)
PO_MATH1(sqrt)
PO_MATH1(tan)
PO_MATH1(tanh)
PO_MATH2(atan2)
PO_MATH2(fmod)
PO_MATH2(pow)

static const Lib_proto mathlib[] = {
	/* Most of the ansi math library (not bits that use pointers) */
	{po_acos, "double  acos(double x);"},
	{po_asin, "double  asin(double x);"},
	{po_atan, "double  atan(double x);"},
	{po_atan2, "double  atan2(double y, double x);"},
	{po_ceil, "double  ceil(double x);"},
	{po_cos, "double  cos(double x);"},
	{po_cosh, "double  cosh(double x);"},
	{po_exp, "double  exp(double x);"},
	{po_fabs, "double  fabs(double x);"},
	{po_floor, "double  floor(double x);"},
	{po_fmod, "double  fmod(double x, double y);"},
	{po_log, "double  log(double x);"},
	{po_log10, "double  log10(double x);"},
	{po_pow, "double  pow(double x, double y);"},
	{po_sin, "double  sin(double x);"},
	{po_sinh, "double  sinh(double x);"},
	{po_sqrt, "double  sqrt(double x);"},
	{po_tan, "double  tan(double x);"},
	{po_tanh, "double  tanh(double x);"},
};

/*
 * The trusted graph table is registered by embedding hosts, potentially from
 * more than one VM thread.  Keep its public descriptor fully initialized and
 * immutable: a lazy copy from mathlib would allow another thread to observe a
 * partially populated binding array.
 *
 * These functions are the scalar ANSI math surface only.  In particular this
 * table contains no locale, clock, or random-number entry points.
 */
static const PocoBinding standard_math_bindings[] = {
	{"double  acos(double x);", (PocoNativeFunction)po_acos, NULL, 0},
	{"double  asin(double x);", (PocoNativeFunction)po_asin, NULL, 0},
	{"double  atan(double x);", (PocoNativeFunction)po_atan, NULL, 0},
	{"double  atan2(double y, double x);", (PocoNativeFunction)po_atan2, NULL, 0},
	{"double  ceil(double x);", (PocoNativeFunction)po_ceil, NULL, 0},
	{"double  cos(double x);", (PocoNativeFunction)po_cos, NULL, 0},
	{"double  cosh(double x);", (PocoNativeFunction)po_cosh, NULL, 0},
	{"double  exp(double x);", (PocoNativeFunction)po_exp, NULL, 0},
	{"double  fabs(double x);", (PocoNativeFunction)po_fabs, NULL, 0},
	{"double  floor(double x);", (PocoNativeFunction)po_floor, NULL, 0},
	{"double  fmod(double x, double y);", (PocoNativeFunction)po_fmod, NULL, 0},
	{"double  log(double x);", (PocoNativeFunction)po_log, NULL, 0},
	{"double  log10(double x);", (PocoNativeFunction)po_log10, NULL, 0},
	{"double  pow(double x, double y);", (PocoNativeFunction)po_pow, NULL, 0},
	{"double  sin(double x);", (PocoNativeFunction)po_sin, NULL, 0},
	{"double  sinh(double x);", (PocoNativeFunction)po_sinh, NULL, 0},
	{"double  sqrt(double x);", (PocoNativeFunction)po_sqrt, NULL, 0},
	{"double  tan(double x);", (PocoNativeFunction)po_tan, NULL, 0},
	{"double  tanh(double x);", (PocoNativeFunction)po_tanh, NULL, 0},
};

// int matherr(struct exception *err_info)
///*****************************************************************************
// *
// ****************************************************************************/
//{
//	  builtin_err = Err_float;
//
//	  errline(Err_float, "%s(%f ...) code %d", err_info->name, err_info->arg1,
//		  err_info->type);
//	  raise(SIGFPE);
//	  return(1);
//}

const Poco_lib po_math_lib = {
	NULL,
	"(C Standard) Math",
	mathlib,
	Array_els(mathlib),
};

const PocoLibrary* poco_standard_math_library(void)
{
	static const PocoLibrary library = {
		POCO_STANDARD_MATH_LIBRARY_ID,
		standard_math_bindings,
		Array_els(standard_math_bindings),
		NULL,
		NULL,
		NULL,
	};
	return &library;
}
