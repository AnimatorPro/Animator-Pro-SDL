/* alt.c - A few functions for the alt screen */

#include "jimk.h"
#include "alt.h"
#include "errcodes.h"
#include "fli.h"
#include "pentools.h"
#include "zoom.h"
#include "undo_redo/undo_redo.h"

static void drop_alt(void)
{
	pj_rcel_free(vl.alt_cel);
	vl.alt_cel = NULL;
	pj_delete(alt_name);
}

/* Swap Release: undoable. */
void free_alt(void)
{
	if (vl.alt_cel) {
		undo_push(UNDO_ALT);
	}
	drop_alt();
}

void qfree_alt(void)
{
	if (soft_yes_no_box("alt_delete")) {
		free_alt();
		set_trd_maxmem();
	}
}

void grab_alt(void)
{
	undo_push(UNDO_ALT);
	drop_alt();
	if (NULL == (vl.alt_cel = clone_any_rcel(vb.pencel))) {
		softerr(Err_no_memory, "alt_alloc");
	}
}

void swap_alt(void)
{
	if (vl.alt_cel) {
		undo_begin_aux(UNDO_FRAME, UNDO_AUX_ALT);
		swap_pencels(vl.alt_cel, vb.pencel);
		see_cmap();
		zoom_it();
		dirties();
	}
}
