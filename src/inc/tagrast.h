/* tagrast.h - tagged bytemap: a bytemap with a class plane.
 *
 * Every pixel of a tagged raster carries a class byte beside its index:
 *   PJ_CLASS_PIC - the index is a colour of the picture's palette;
 *   PJ_CLASS_UI  - the index is an entry of the UI table.
 * Plane 0 (bp[0]) holds the indices; the class plane follows it in the
 * same allocation, at bp[0] + psize.
 *
 * The library of a tagged raster wraps the bytemap library.  Every entry
 * that writes indices writes the current class over exactly the pixels it
 * writes.  Blits, swaps and zooms between two tagged rasters carry the
 * class plane with the indices; from a plain raster into a tagged one the
 * destination takes the current class; from a tagged raster into a plain
 * one the class is dropped.  tblitrect writes the class where the source
 * index is not the key colour, taken from the source when it is tagged.
 * xor_rect and xor_rast write the current class over the rectangle they
 * change: an xor drawn over the picture must be drawn in PIC class.
 */
#ifndef TAGRAST_H
#define TAGRAST_H

#ifndef RASTER_H
#include "raster.h"
#endif

struct rastlib;

enum {
	PJ_CLASS_PIC = 0,
	PJ_CLASS_UI = 1,
};

/* Deepest nesting of pj_class_push. */
#define PJ_CLASS_STACK_MAX 64

/* The class written by tagged-raster writes.  PJ_CLASS_PIC by default. */
int pj_class_current(void);

/* Make cls the current class until the matching pj_class_pop. */
void pj_class_push(int cls);

/* Restore the class current before the matching pj_class_push.  An
 * unmatched pop is ignored. */
void pj_class_pop(void);

/* pj_class_push for a draw whose class is cls unless its caller has a
 * scope open: pushes the caller's class when one is, cls otherwise.  For
 * mirrors of picture writes, such as the zoom window's, which take the
 * class the write they copy was given.  Close with pj_class_pop. */
void pj_class_push_default(int cls);

/* The default class of one drawing call, such as a window's: makes cls
 * current unless a caller's pj_class_push scope is open, in which case the
 * caller's class stays.  Returns the class to hand back to
 * pj_class_default_leave when the call ends.  Defaults nest without
 * counting as scopes, so a window drawn from inside another window's call
 * still gets its own class. */
int pj_class_default_enter(int cls);
void pj_class_default_leave(int prev);

/* Open a tagged bytemap of spec's size: one allocation holding the index
 * plane and the class plane.  Indices start 0, classes PJ_CLASS_PIC.
 * Close with pj_close_raster(). */
Errcode pj_open_tagged_bytemap(Rasthdr* spec, Bytemap* bm);

/* The library shared by all tagged bytemaps. */
struct rastlib* pj_get_tagged_bytemap_lib(void);

/* The library of a tagged screen: the tagged-bytemap entries, with
 * close_raster, set_colors, uncc64, uncc256 and wait_vsync taken from the
 * device library.  The screen raster keeps its device type and lays out
 * its planes as a tagged bytemap does: indices at bp[0], rows bpr bytes
 * apart, the class plane at bp[0] + psize. */
struct rastlib* pj_get_tagged_screen_lib(const struct rastlib* device);

/* The class plane of r (bpr and size as its index plane), or NULL when r
 * is not a tagged raster. */
UBYTE* pj_tagrast_class_plane(Raster* r);

#endif /* TAGRAST_H */
