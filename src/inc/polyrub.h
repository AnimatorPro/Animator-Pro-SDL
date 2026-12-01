#ifndef POLYRUB_H
#define POLYRUB_H

#ifndef STDTYPES_H
#include "stdtypes.h"
#endif

struct marqihdr;
struct poly;

typedef struct mpl_data {
	int pcount;
	Poly** polys;
	Pixel* dit_colors;
	Pixel* dot_colors;
} Mpl_data;

typedef struct mpl_2p {
	Mpl_data mpl;
	Poly* polys[2];
	Pixel dit_colors[2];
	Pixel dot_colors[2];
} Mpl_2p;

/* Marqi p in dit_color and dot_color, picture colours, and mark its points
 * in pt_color (the first in pt1_color), menu colours. */
extern void rub_poly_points(Poly* p, bool closed, Pixel dit_color, Pixel dot_color, Pixel pt_color,
							Pixel pt1_color);

extern void move_poly_points(struct poly* poly, bool closed);
extern Errcode move_polys_loop(Mpl_data* data, int* pdx, int* pdy);
extern Errcode rub_move_poly(Poly* poly, Pixel color, int* pdx, int* pdy);
extern Errcode rub_size_polys(Mpl_data* mpl, int* pp, int* pq);

extern Errcode rub_keep_star_type(struct poly* p, int startype, int color, int* ptheta, int* prad,
								  int* prad2);

/* dotclass as for rubba_vertex (marqi.h). */
extern Errcode get_rub_shape(struct poly* poly, Pixel ocolor, Pixel offcolor, int dotclass);

#endif
