/* tagrast.c - tagged bytemap raster; see tagrast.h.
 *
 * Every entry works through two "shadows" of the tagged raster: plain
 * bytemaps that share its header, one whose bp[0] is the index plane and
 * one whose bp[0] is the class plane.  The index operation runs on the
 * first with the bytemap library, the matching class operation on the
 * second.  Nothing here calls a library entry of the tagged raster itself
 * except the generic decompressors and the generic two-raster calls for
 * rasters of other types, which reach it through its wrapped put_dot,
 * put_hseg and set_hline and so tag exactly what they write.
 */

#include <assert.h>
#include <string.h>

#include "errcodes.h"
#include "memory.h"
#include "present.h"
#include "rastcall.ih"
#include "tagrast.h"

/*--------------------------------------------------------------*/
/* Current class.                                               */
/*--------------------------------------------------------------*/

static int cur_class = PJ_CLASS_PIC;
static UBYTE class_stack[PJ_CLASS_STACK_MAX];
static int class_depth;

int pj_class_current(void)
{
	return cur_class;
}

void pj_class_push(int cls)
{
	assert(class_depth < PJ_CLASS_STACK_MAX);
	if (class_depth < PJ_CLASS_STACK_MAX) {
		class_stack[class_depth] = (UBYTE)cur_class;
	}
	class_depth++;
	cur_class = cls;
}

void pj_class_pop(void)
{
	if (class_depth == 0) {
		return;
	}
	class_depth--;
	if (class_depth < PJ_CLASS_STACK_MAX) {
		cur_class = class_stack[class_depth];
	}
}

void pj_class_push_default(int cls)
{
	pj_class_push(class_depth > 0 ? cur_class : cls);
}

int pj_class_default_enter(int cls)
{
	int prev = cur_class;

	if (class_depth == 0) {
		cur_class = cls;
	}
	return prev;
}

void pj_class_default_leave(int prev)
{
	cur_class = prev;
}

/*--------------------------------------------------------------*/
/* Planes and shadows.                                          */
/*--------------------------------------------------------------*/

static Rastlib tag_lib;
static int tag_lib_loaded;
static Rastlib screen_lib;
static int screen_lib_loaded;

UBYTE* pj_tagrast_class_plane(Raster* r)
{
	if (r != NULL && (r->lib == &tag_lib || (screen_lib_loaded && r->lib == &screen_lib))) {
		return r->hw.bm.bp[0] + r->hw.bm.psize;
	}
	return NULL;
}

static Rastlib* bym(void)
{
	return pj_get_bytemap_lib();
}

/* r's index plane as a plain bytemap. */
static Raster* ishadow(const Raster* r, Raster* sh)
{
	*sh = *r;
	sh->type = RT_BYTEMAP;
	sh->lib = bym();
	return sh;
}

/* r's class plane as a plain bytemap. */
static Raster* cshadow(const Raster* r, Raster* sh)
{
	ishadow(r, sh);
	sh->hw.bm.bp[0] = r->hw.bm.bp[0] + r->hw.bm.psize;
	return sh;
}

static Pixel cur(void)
{
	return (Pixel)cur_class;
}

static bool is_tagged(Raster* r)
{
	return pj_tagrast_class_plane(r) != NULL;
}

/* A raster the bytemap library addresses directly: a plain bytemap or a
 * tagged one. */
static bool byte_layout(Raster* r)
{
	return r->type == RT_BYTEMAP || is_tagged(r);
}

/* r as a plain bytemap holding its indices. */
static Raster* as_bytemap(Raster* r, Raster* sh)
{
	return is_tagged(r) ? ishadow(r, sh) : r;
}

/* A write to r: when r is the screen, it needs presenting again. */
static void written(const Raster* r)
{
	if (screen_lib_loaded && r->lib == &screen_lib) {
		pj_present_screen_written();
	}
}

static void fill_class(Raster* r, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Raster sh;

	if (is_tagged(r)) {
		bym()->set_rect(cshadow(r, &sh), cur(), x, y, w, h);
	}
}

/*--------------------------------------------------------------*/
/* Single-raster entries.                                       */
/*--------------------------------------------------------------*/

static void t_put_dot(Raster* r, Pixel c, Coor x, Coor y)
{
	Raster sh;

	written(r);
	bym()->put_dot(ishadow(r, &sh), c, x, y);
	bym()->put_dot(cshadow(r, &sh), cur(), x, y);
}

static void t_cput_dot(Raster* r, Pixel c, Coor x, Coor y)
{
	Raster sh;

	written(r);
	bym()->cput_dot(ishadow(r, &sh), c, x, y);
	bym()->cput_dot(cshadow(r, &sh), cur(), x, y);
}

static void t_put_hseg(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor w)
{
	Raster sh;

	written(r);
	bym()->put_hseg(ishadow(r, &sh), buf, x, y, w);
	bym()->set_hline(cshadow(r, &sh), cur(), x, y, w);
}

static void t_put_vseg(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor h)
{
	Raster sh;

	written(r);
	bym()->put_vseg(ishadow(r, &sh), buf, x, y, h);
	bym()->set_vline(cshadow(r, &sh), cur(), x, y, h);
}

static void t_put_rectpix(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Raster sh;

	written(r);
	bym()->put_rectpix(ishadow(r, &sh), buf, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static void t_set_hline(Raster* r, Pixel c, Coor x, Coor y, Ucoor w)
{
	Raster sh;

	written(r);
	bym()->set_hline(ishadow(r, &sh), c, x, y, w);
	bym()->set_hline(cshadow(r, &sh), cur(), x, y, w);
}

static void t_set_vline(Raster* r, Pixel c, Coor x, Coor y, Ucoor h)
{
	Raster sh;

	written(r);
	bym()->set_vline(ishadow(r, &sh), c, x, y, h);
	bym()->set_vline(cshadow(r, &sh), cur(), x, y, h);
}

static void t_set_rect(Raster* r, Pixel c, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Raster sh;

	written(r);
	bym()->set_rect(ishadow(r, &sh), c, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static void t_set_rast(Raster* r, Pixel c)
{
	Raster sh;

	written(r);
	bym()->set_rast(ishadow(r, &sh), c);
	bym()->set_rast(cshadow(r, &sh), cur());
}

/* Every pixel of the rectangle is rewritten, so all of it takes the
 * current class. */
static void t_xor_rect(Raster* r, Pixel c, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Raster sh;

	written(r);
	bym()->xor_rect(ishadow(r, &sh), c, x, y, w, h);
	fill_class(r, x, y, w, h);
}

/* Only the mask's on bits are written: the class plane gets the same mask
 * with the class as its colour. */
static void t_mask1blit(UBYTE* m, unsigned int mbpr, Coor mx, Coor my, Raster* r, Coor rx, Coor ry,
						Ucoor w, Ucoor h, Pixel on)
{
	Raster sh;

	written(r);
	bym()->mask1blit(m, mbpr, mx, my, ishadow(r, &sh), rx, ry, w, h, on);
	bym()->mask1blit(m, mbpr, mx, my, cshadow(r, &sh), rx, ry, w, h, cur());
}

/* Writes on and off colours: the whole rectangle. */
static void t_mask2blit(UBYTE* m, unsigned int mbpr, Coor mx, Coor my, Raster* r, Coor rx, Coor ry,
						Ucoor w, Ucoor h, Pixel on, Pixel off)
{
	Raster sh;

	written(r);
	bym()->mask2blit(m, mbpr, mx, my, ishadow(r, &sh), rx, ry, w, h, on, off);
	fill_class(r, rx, ry, w, h);
}

/* Decompressors run the generic versions on the tagged raster itself.
 * They write through its put_dot, put_hseg and set_hline, so the class
 * covers exactly the runs written: all of the rectangle for brun, only
 * the changed runs for the delta formats. */
static void t_unbrun_rect(Raster* r, void* buf, LONG psz, Coor x, Coor y, Ucoor w, Ucoor h)
{
	written(r);
	pj_get_grc_lib()->unbrun_rect(r, buf, psz, x, y, w, h);
}

static void t_unlccomp_rect(Raster* r, void* buf, LONG psz, Coor x, Coor y, Ucoor w, Ucoor h)
{
	written(r);
	pj_get_grc_lib()->unlccomp_rect(r, buf, psz, x, y, w, h);
}

static Errcode t_unss2_rect(Raster* r, void* buf, LONG psz, Coor x, Coor y, Ucoor w, Ucoor h)
{
	written(r);
	return pj_get_grc_lib()->unss2_rect(r, buf, psz, x, y, w, h);
}

/*--------------------------------------------------------------*/
/* Two-raster entries.                                          */
/*                                                              */
/* The library of a tagged raster is called with k = RL_TO_SAME */
/* (both tagged), RL_TO_BYTEMAP (tagged into plain bytemap),    */
/* RL_FROM_BYTEMAP (plain bytemap into tagged) or RL_TO_OTHER   */
/* (tagged with a raster of another type; the tagged raster is  */
/* the first).  When both are byte layout the work is done on   */
/* shadows; otherwise the generic call runs on the real         */
/* rasters, and reaches the tagged side only through its        */
/* wrapped single-raster entries.  Never fall back to a generic */
/* call between two byte-layout rasters: the generic swap goes  */
/* through put_hseg, which would stamp the current class on     */
/* both sides.                                                  */
/*--------------------------------------------------------------*/

static Errcode blit_k(int k, Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
					  Ucoor h)
{
	Raster a, b;

	written(d);
	if (!(byte_layout(s) && byte_layout(d))) {
		return pj_get_grc_lib()->blitrect[k](s, sx, sy, d, dx, dy, w, h);
	}
	pj_blitrect(as_bytemap(s, &a), sx, sy, as_bytemap(d, &b), dx, dy, w, h);
	if (is_tagged(d)) {
		if (is_tagged(s)) {
			pj_blitrect(cshadow(s, &a), sx, sy, cshadow(d, &b), dx, dy, w, h);
		} else {
			fill_class(d, dx, dy, w, h);
		}
	}
	return Success;
}

static void swap_k(int k, Raster* ra, Coor ax, Coor ay, Raster* rb, Coor bx, Coor by, Ucoor w,
				   Ucoor h)
{
	Raster a, b;

	written(ra);
	written(rb);
	if (!(byte_layout(ra) && byte_layout(rb))) {
		pj_get_grc_lib()->swaprect[k](ra, ax, ay, rb, bx, by, w, h);
		return;
	}
	pj__swaprect(as_bytemap(ra, &a), ax, ay, as_bytemap(rb, &b), bx, by, w, h);
	if (is_tagged(ra) && is_tagged(rb)) {
		pj__swaprect(cshadow(ra, &a), ax, ay, cshadow(rb, &b), bx, by, w, h);
	} else {
		fill_class(ra, ax, ay, w, h);
		fill_class(rb, bx, by, w, h);
	}
}

/* A keyed write from a raster of another type into a tagged one: the
 * generic tblitrect would read back and rewrite every destination pixel
 * through put_hseg, tagging the whole rectangle.  pj_tblitrect sends this
 * case here (RL_TO_OTHER of the tagged destination). */
static Errcode tblit_from_other(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
								Ucoor h, Pixel tcolor)
{
	Pixel sbuf[SBUF_SIZE / sizeof(Pixel)];
	Pixel* lbuf = sbuf;
	UBYTE* dc = pj_tagrast_class_plane(d);
	LONG dbpr = d->hw.bm.bpr;
	Ucoor x, y;

	if (w > Array_els(sbuf) && (lbuf = pj_malloc(w * sizeof(Pixel))) == NULL) {
		return Err_no_memory;
	}
	for (y = 0; y < h; y++) {
		UBYTE* irow = d->hw.bm.bp[0] + (dy + y) * dbpr + dx;
		UBYTE* crow = dc + (dy + y) * dbpr + dx;

		GET_HSEG(s, lbuf, sx, sy + y, w);
		for (x = 0; x < w; x++) {
			if (lbuf[x] != tcolor) {
				irow[x] = lbuf[x];
				crow[x] = (UBYTE)cur_class;
			}
		}
	}
	if (lbuf != sbuf) {
		pj_free(lbuf);
	}
	return Success;
}

/* The footprint is "source index is not tcolor"; where the source is
 * tagged the class is the source's.  The class pass runs first, while the
 * source indices are still unchanged, in the order that reads each source
 * class before it can be overwritten when source and destination are the
 * same raster and overlap. */
static Errcode tblit_k(int k, Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
					   Ucoor h, Pixel tcolor)
{
	Raster a, b;
	UBYTE* sc = pj_tagrast_class_plane(s);
	UBYTE* dc = pj_tagrast_class_plane(d);

	written(d);
	if (!byte_layout(s) && dc != NULL) {
		return tblit_from_other(s, sx, sy, d, dx, dy, w, h, tcolor);
	}
	if (!(byte_layout(s) && byte_layout(d))) {
		return pj_get_grc_lib()->tblitrect[k](s, sx, sy, d, dx, dy, w, h, tcolor);
	}
	if (dc != NULL) {
		const UBYTE* si = s->hw.bm.bp[0];
		LONG sbpr = s->hw.bm.bpr;
		LONG dbpr = d->hw.bm.bpr;
		bool up = s == d && dy > sy;
		bool left = s == d && dy == sy && dx > sx;
		Ucoor i, j;

		for (i = 0; i < h; i++) {
			Ucoor y = up ? h - 1 - i : i;
			const UBYTE* srow = si + (sy + y) * sbpr + sx;
			const UBYTE* crow = sc != NULL ? sc + (sy + y) * sbpr + sx : NULL;
			UBYTE* drow = dc + (dy + y) * dbpr + dx;

			for (j = 0; j < w; j++) {
				Ucoor x = left ? w - 1 - j : j;

				if (srow[x] != tcolor) {
					drow[x] = crow != NULL ? crow[x] : (UBYTE)cur_class;
				}
			}
		}
	}
	pj_tblitrect(as_bytemap(s, &a), sx, sy, as_bytemap(d, &b), dx, dy, (Coor)w, (Coor)h, tcolor);
	return Success;
}

static Errcode zoom_k(int k, Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
					  Ucoor h, LONG zx, LONG zy)
{
	Raster a, b;
	Errcode err;

	written(d);
	if (!(byte_layout(s) && byte_layout(d))) {
		return pj_get_grc_lib()->zoomblit[k](s, sx, sy, d, dx, dy, w, h, zx, zy);
	}
	err = pj_zoomblit(as_bytemap(s, &a), sx, sy, as_bytemap(d, &b), dx, dy, w, h, zx, zy);
	if (err >= Success && is_tagged(d)) {
		if (is_tagged(s)) {
			err = pj_zoomblit(cshadow(s, &a), sx, sy, cshadow(d, &b), dx, dy, w, h, zx, zy);
		} else {
			fill_class(d, dx, dy, w, h);
		}
	}
	return err;
}

/* Every pixel of the destination is rewritten, so all of it takes the
 * current class, as for xor_rect. */
static Errcode xor_k(int k, Raster* s, Raster* d)
{
	Raster a, b;

	written(d);
	if (!(byte_layout(s) && byte_layout(d))) {
		return pj_get_grc_lib()->xor_rast[k](s, d);
	}
	pj_xor_rast(as_bytemap(s, &a), as_bytemap(d, &b));
	fill_class(d, 0, 0, d->width, d->height);
	return Success;
}

#define TWO_RASTER_ENTRIES(k)                                                                     \
	static Errcode t_blit_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,  \
							  Ucoor h)                                                            \
	{                                                                                             \
		return blit_k(k, s, sx, sy, d, dx, dy, w, h);                                             \
	}                                                                                             \
	static void t_swap_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,     \
						   Ucoor h)                                                               \
	{                                                                                             \
		swap_k(k, s, sx, sy, d, dx, dy, w, h);                                                    \
	}                                                                                             \
	static Errcode t_tblit_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w, \
							   Ucoor h, Pixel tc)                                                 \
	{                                                                                             \
		return tblit_k(k, s, sx, sy, d, dx, dy, w, h, tc);                                        \
	}                                                                                             \
	static Errcode t_zoom_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,  \
							  Ucoor h, LONG zx, LONG zy)                                          \
	{                                                                                             \
		return zoom_k(k, s, sx, sy, d, dx, dy, w, h, zx, zy);                                     \
	}                                                                                             \
	static Errcode t_xor_##k(Raster* s, Raster* d)                                                \
	{                                                                                             \
		return xor_k(k, s, d);                                                                    \
	}

TWO_RASTER_ENTRIES(RL_TO_SAME)
TWO_RASTER_ENTRIES(RL_TO_BYTEMAP)
TWO_RASTER_ENTRIES(RL_FROM_BYTEMAP)
TWO_RASTER_ENTRIES(RL_TO_OTHER)

/*--------------------------------------------------------------*/
/* The library and the raster.                                  */
/*--------------------------------------------------------------*/

static Errcode close_tagged(Raster* r)
{
	if (r->type != RT_TAGGED_BYTEMAP) {
		return Err_rast_type;
	}
	pj_freez(&r->hw.bm.bp[0]);
	return Success;
}

Rastlib* pj_get_tagged_bytemap_lib(void)
{
	if (!tag_lib_loaded) {
		tag_lib = *bym();
		tag_lib.close_raster = close_tagged;
		tag_lib.put_dot = t_put_dot;
		tag_lib.cput_dot = t_cput_dot;
		tag_lib.put_hseg = t_put_hseg;
		tag_lib.put_vseg = t_put_vseg;
		tag_lib.put_rectpix = t_put_rectpix;
		tag_lib.set_hline = t_set_hline;
		tag_lib.set_vline = t_set_vline;
		tag_lib.set_rect = t_set_rect;
		tag_lib.set_rast = t_set_rast;
		tag_lib.xor_rect = t_xor_rect;
		tag_lib.mask1blit = t_mask1blit;
		tag_lib.mask2blit = t_mask2blit;
		tag_lib.unbrun_rect = t_unbrun_rect;
		tag_lib.unlccomp_rect = t_unlccomp_rect;
		tag_lib.unss2_rect = t_unss2_rect;
#define SET_ENTRIES(k)                  \
	tag_lib.blitrect[k] = t_blit_##k;   \
	tag_lib.swaprect[k] = t_swap_##k;   \
	tag_lib.tblitrect[k] = t_tblit_##k; \
	tag_lib.zoomblit[k] = t_zoom_##k;   \
	tag_lib.xor_rast[k] = t_xor_##k;
		SET_ENTRIES(RL_TO_SAME)
		SET_ENTRIES(RL_TO_BYTEMAP)
		SET_ENTRIES(RL_FROM_BYTEMAP)
		SET_ENTRIES(RL_TO_OTHER)
#undef SET_ENTRIES
		tag_lib_loaded = 1;
	}
	return &tag_lib;
}

Rastlib* pj_get_tagged_screen_lib(const Rastlib* device)
{
	if (!screen_lib_loaded) {
		screen_lib = *pj_get_tagged_bytemap_lib();
		screen_lib.close_raster = device->close_raster;
		screen_lib.set_colors = device->set_colors;
		screen_lib.uncc64 = device->uncc64;
		screen_lib.uncc256 = device->uncc256;
		screen_lib.wait_vsync = device->wait_vsync;
		screen_lib_loaded = 1;
	}
	return &screen_lib;
}

Errcode pj_open_tagged_bytemap(Rasthdr* spec, Bytemap* bm)
{
	if (!spec->width || !spec->height) {
		return Err_bad_input;
	}
	if ((void*)bm != (void*)spec) {
		*((Rasthdr*)bm) = *spec;
	}
	memset(&bm->bm, 0, sizeof(bm->bm));
	bm->type = RT_TAGGED_BYTEMAP;
	bm->pdepth = 8;
	bm->lib = pj_get_tagged_bytemap_lib();
	bm->bm.num_planes = 1;
	bm->bm.bpr = Bytemap_bpr(bm->width);
	bm->bm.psize = (ULONG)bm->bm.bpr * bm->height;
	if ((bm->bm.bp[0] = pj_malloc(2 * (size_t)bm->bm.psize)) == NULL) {
		return Err_no_memory;
	}
	memset(bm->bm.bp[0], 0, (size_t)bm->bm.psize);
	memset(bm->bm.bp[0] + bm->bm.psize, PJ_CLASS_PIC, bm->bm.psize);
	return Success;
}
