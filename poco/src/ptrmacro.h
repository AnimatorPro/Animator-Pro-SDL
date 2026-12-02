/* Consolidated, single-guard version */
#ifndef POCO_PTRMACRO_H
#define POCO_PTRMACRO_H

#include <stddef.h>

#include "stdtypes.h"

/* base moved by offset bytes.  The offset is taken as signed: the VM steps
 * back with OPTR(p, -sizeof(x)), and adding that as the huge unsigned value
 * it is would overflow the pointer (undefined, and a UBSan report). */
#define OPTR(base, offset) ((void*)((char*)(base) + (ptrdiff_t)(offset)))

#endif /* POCO_PTRMACRO_H */
