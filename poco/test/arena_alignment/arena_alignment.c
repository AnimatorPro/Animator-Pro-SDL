/*
 * The compiler's arena (po_memalloc, po_memzalloc) and its struct caches
 * (po_cache_malloc) hand out blocks aligned for any of Poco's types: their
 * structs hold pointers and doubles.  The blocks came 2-byte aligned (a
 * USHORT tag in front of each), which is undefined behaviour on every access
 * (UBSan's -fsanitize=alignment).  And po_freemem finds each block's own tag:
 * it read the tag six bytes back on 64-bit, in the previous block's data.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "poco_internal.h"
#include "pocmemry.h"

typedef union {
	void* p;
	double d;
	long l;
	long long ll;
} Strictest;

static int failures;

static void check(int ok, const char* what)
{
	if (!ok) {
		fprintf(stderr, "arena_alignment: %s\n", what);
		++failures;
	}
}

static int aligned(const void* p)
{
	return ((uintptr_t)p % sizeof(Strictest)) == 0;
}

int main(void)
{
	Poco_cb* pcb = NULL;
	unsigned long size;
	unsigned char* a;
	unsigned char* b;
	unsigned char* big;
	void* cached[40];
	void* again;
	int i;

	if (po_init_memory_management(&pcb) != Success || pcb == NULL) {
		fprintf(stderr, "arena_alignment: cannot set up the arena\n");
		return 1;
	}

	for (size = 1; size <= 70; size++) {
		check(aligned(po_memalloc(pcb, size)), "po_memalloc block not aligned");
		check(aligned(po_memzalloc(pcb, size)), "po_memzalloc block not aligned");
	}

	/* bigger than an mblk: a block of its own, aligned, all of it usable */
	big = po_memalloc(pcb, 100000);
	check(big != NULL && aligned(big), "oversize block not aligned");
	if (big != NULL) {
		memset(big, 0x5a, 100000);
	}

	/* more than the cache holds: the rest come from the arena */
	for (i = 0; i < 40; i++) {
		cached[i] = po_cache_malloc(pcb, &pcb->expf_cache);
		check(cached[i] != NULL && aligned(cached[i]), "cached block not aligned");
	}
	/* a freed cache slot is handed out again */
	po_freemem(cached[3]);
	again = po_cache_malloc(pcb, &pcb->expf_cache);
	check(again == cached[3], "a freed cache slot was not reused");

	/* Freeing an arena block reads its own tag, not the previous block's
	 * data: a's bytes spell the cache tag (0x0402) and must stay as they
	 * are when b is freed. */
	a = po_memalloc(pcb, 8);
	b = po_memalloc(pcb, 8);
	for (i = 0; i < 8; i += 2) {
		a[i] = 0x02;
		a[i + 1] = 0x04;
	}
	po_freemem(b);
	for (i = 0; i < 8; i += 2) {
		check(a[i] == 0x02 && a[i + 1] == 0x04, "freeing a block changed the one before it");
	}

	po_free_all_memory(pcb);
	return failures != 0 ? 1 : 0;
}
