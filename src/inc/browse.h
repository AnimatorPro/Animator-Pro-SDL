#ifndef BROWSE_H
#define BROWSE_H

#ifndef STDTYPES_H
#include "stdtypes.h"
#endif

struct fli_frame;
struct raster;
struct rcel;
struct rectangle;

/* browse.c */
extern void go_browse(void);
extern Errcode go_browse_cels(void);

/* pstamp.c */
extern bool pj_frame_has_pstamp(struct fli_frame* frame);

/* The stamp index of a cel's clear pixels; stamp colours are the 6x6x6
 * cube, 0-215. */
#define PSTAMP_CLEAR 255

/* The postage stamp of the flic or cel at name in a new Rcel (free with
 * pj_rcel_free): the whole first frame shrunk to fit width x height at its
 * own aspect ratio (pj_get_stampsize), each pixel an index into the 6x6x6
 * cube (red * 36 + green * 6 + blue).  A flic's stored stamp is used when
 * it is at least as big as the stamp.  With cel set, the pixels of the
 * cel's clear colour are PSTAMP_CLEAR. */
extern Errcode make_postage_stamp(const char* name, USHORT width, USHORT height, bool cel,
								  struct rcel** stamp);

extern Errcode postage_stamp(struct raster* r, char* name, SHORT x, SHORT y, USHORT width,
							 USHORT height, struct rectangle* actual);

#endif
