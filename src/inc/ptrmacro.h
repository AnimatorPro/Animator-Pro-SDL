#ifndef PTRMACRO_H
#define PTRMACRO_H

#include <string.h>

#ifndef STDTYPES_H
#include "stdtypes.h"
#endif


/* returns syntax reference to a field within a given struct name;
 * useful for sizeof(MEMBER(s,f)) or sizeof(*MEMBER(s,f)) */

#define MEMBER(struc, field) ((struc*)NULL)->field

/* returns offset of field within a given struct name,
 * and field name ie: OFFSET(struct sname,fieldname) */

#if defined(__GNUC__) || defined(__clang__)
#define OFFSET(st, m) __builtin_offsetof(st, m)
#else
#define OFFSET(struc, field) (USHORT)((ULONG)((PTR) & MEMBER(struc, field) - (PTR)NULL))
#endif

/* offset to first byte after a field */

#define POSTOSET(struc, field) (OFFSET(struc, field) + sizeof(MEMBER(struc, field)))

/* returns pointer to structure given struct name, field name, and
 * pointer to field */

#define TOSTRUCT(struc, field, fieldptr) ((struc*)((PTR)(fieldptr) - OFFSET(struc, field)))

/* gives size of memory given pointer to start and one byte beyond end */

#define SIZE(beg, end) (unsigned)((PTR)(end) - (PTR)(beg))

/* gives offset to array element 1 or what ptr + 1 will increment you to */

#define PADSIZE(struc) ((unsigned)sizeof(struc))

/* adds "offset" byte size to "base" pointer */

#define OPTR(base, offset) ((void*)((PTR)(base) + (offset)))

/* far optr would have a pt_to_long and a long_to_pt() in it for 286 stuff */
#define FOPTR(base, offset) OPTR(base, offset)

#define Array_els(arr) (sizeof(arr) / sizeof(arr[0]))

/* macro to assign something to what a void pointer points to. */
#define vass(v, type) (*((type*)(v)))

/* used to put or get values into (or from) a void pointer
   and increment the pointer by the size of what's pointed to
   NOTE use of comma operator in VPUTVAL */


/* Put and get a value of type typ (UBYTE, SHORT, USHORT, ULONG) at pt in a
 * packed buffer, stepping pt past it.  pt need not be aligned for typ. */
#define VPUTVAL(pt, typ, val)                \
	do {                                     \
		typ vput_ = (val);                   \
		memcpy((pt), &vput_, sizeof(typ));   \
		(pt) = OPTR(pt, sizeof(typ));        \
	} while (0);
#define VGETVAL(pt, typ) \
	pj_vget_##typ(pt);   \
	(pt) = OPTR(pt, sizeof(typ))

static inline UBYTE pj_vget_UBYTE(const void* pt)
{
	return *(const UBYTE*)pt;
}
static inline SHORT pj_vget_SHORT(const void* pt)
{
	SHORT v;
	memcpy(&v, pt, sizeof(v));
	return v;
}
static inline USHORT pj_vget_USHORT(const void* pt)
{
	USHORT v;
	memcpy(&v, pt, sizeof(v));
	return v;
}
static inline ULONG pj_vget_ULONG(const void* pt)
{
	ULONG v;
	memcpy(&v, pt, sizeof(v));
	return v;
}

#endif /* PTRMACRO_H */
