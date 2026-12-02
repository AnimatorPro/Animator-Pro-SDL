#define PROCBLIT_INTERNALS
#include "rastlib.h"
#include "gfx.h"
#include "memory.h"
#include "errcodes.h"
#include "ptrmacro.h"
#include "procblit.h"

/* Whether pline is a keyed line procedure: one that leaves the destination
 * alone where the source is data's key colour. */
static bool keyed(Procline pline)
{
	return pline == pj_tbli_line || pline == tbli_xlatline;
}

/* Write back row, or for a keyed pline only the runs it wrote (source not
 * the key colour).  On a tagged raster (the screen) a write stamps the
 * current class too, so rewriting the clear pixels of a keyed blit would
 * recolour what is under them: a box around the brush cursor over a menu,
 * a square of menu colours around the cursor over the picture. */
static void put_row(Raster* dest, const Pixel* src, Pixel* row, Coor x, Coor y, Ucoor width,
					Procline pline, const void* data)
{
	Pixel tcolor;
	Ucoor i = 0, j;

	if (!keyed(pline)) {
		PUT_HSEG(dest, row, x, y, width);
		return;
	}
	tcolor = ((const Tcolxldat*)data)->tcolor;
	while (i < width) {
		if (src[i] == tcolor) {
			i++;
			continue;
		}
		j = i + 1;
		while (j < width && src[j] != tcolor) {
			j++;
		}
		PUT_HSEG(dest, row + i, x + i, y, j - i);
		i = j;
	}
}

Errcode procblit(Raster* src, /* doesn't really need to be a ramrast. */
				 Coor src_x, Coor src_y, Raster* dest, Coor dest_x, Coor dest_y, Ucoor width,
				 Ucoor height, Procline pline, void* data)
{
	Pixel *src_buf, *dest_buf;
	Pixel stack_buf[512];

	if ((width = pj_lclip2rects(&src_x, &dest_x, width, src->width, dest->width)) <= 0) {
		return (Err_clipped);
	}
	if ((height = pj_lclip2rects(&src_y, &dest_y, height, src->height, dest->height)) <= 0) {
		return (Err_clipped);
	}

	if (src->type == RT_BYTEMAP) {
#define Src ((Bytemap*)src)

		if (width <= Array_els(stack_buf)) {
			dest_buf = stack_buf;
		} else if ((dest_buf = pj_malloc(sizeof(Pixel) * width)) == NULL) {
			return (Err_no_memory);
		}

		src_buf = Src->bm.bp[0] + src_y * Src->bm.bpr + src_x;
		while (height--) {
			GET_HSEG(dest, dest_buf, dest_x, dest_y, width);
			(*pline)(src_buf, dest_buf, width, data);
			put_row(dest, src_buf, dest_buf, dest_x, dest_y++, width, pline, data);
			src_buf += Src->bm.bpr;
		}
#undef Src
	} else {
		if (width <= Array_els(stack_buf) / 2) {
			dest_buf = stack_buf;
		} else if ((dest_buf = pj_malloc(2 * sizeof(Pixel) * width)) == NULL) {
			return (Err_no_memory);
		}
		src_buf = dest_buf + width;

		while (height--) {
			GET_HSEG(src, src_buf, src_x, src_y++, width);
			GET_HSEG(dest, dest_buf, dest_x, dest_y, width);
			(*pline)(src_buf, dest_buf, width, data);
			put_row(dest, src_buf, dest_buf, dest_x, dest_y++, width, pline, data);
		}
	}
	if (dest_buf != stack_buf) {
		pj_free(dest_buf);
	}
	return (Success);
}
