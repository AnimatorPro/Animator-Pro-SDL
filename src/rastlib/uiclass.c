/* uiclass.c - class plane spike (UI_CLASS_SPIKE); see uiclass.h.
 *
 * A tagged raster is a bytemap whose buffer holds two planes: the index
 * plane at bp[0] and the class plane at bp[0] + psize.  Its library wraps a
 * base bytemap-style library: each entry does the index operation with the
 * base and the matching operation on the class plane with the current
 * class, through a "shadow" bytemap whose bp[0] is the class plane.
 */
#ifdef UI_CLASS_SPIKE

#include <string.h>

#include "errcodes.h"
#include "memory.h"
#include "rastcall.h"
#include "uiclass.h"

/*--------------------------------------------------------------*/
/* Current class.                                               */
/*--------------------------------------------------------------*/

static int cur_class = UIC_PIC;

int pj_uiclass_get(void)
{
	return cur_class;
}

int pj_uiclass_push(int cls)
{
	int previous = cur_class;

	cur_class = cls;
	return previous;
}

void pj_uiclass_pop(int previous)
{
	cur_class = previous;
}

/*--------------------------------------------------------------*/
/* Tagged libraries and planes.                                 */
/*--------------------------------------------------------------*/

static Rastlib scr_lib, scr_base;
static bool scr_loaded;
static Rastlib tb_lib, tb_base;
static bool tb_loaded;

UBYTE* pj_uiclass_plane(const Raster* r)
{
	if (r != NULL && (r->lib == &scr_lib || r->lib == &tb_lib)) {
		return r->hw.bm.bp[0] + r->hw.bm.psize;
	}
	return NULL;
}

static const Rastlib* base_of(const Raster* r)
{
	return r->lib == &scr_lib ? &scr_base : &tb_base;
}

/* r with its index plane, as a plain bytemap. */
static Raster* ishadow(const Raster* r, Raster* sh)
{
	*sh = *r;
	sh->type = RT_BYTEMAP;
	sh->lib = pj_get_bytemap_lib();
	return sh;
}

/* r's class plane, as a plain bytemap. */
static Raster* cshadow(const Raster* r, Raster* sh)
{
	ishadow(r, sh);
	sh->hw.bm.bp[0] = pj_uiclass_plane(r);
	return sh;
}

/* A raster the bytemap library can address directly. */
static bool bytelayout(const Raster* r)
{
	return r->type == RT_BYTEMAP || pj_uiclass_plane(r) != NULL;
}

/* r as a plain bytemap for the index operation. */
static Raster* as_bytemap(Raster* r, Raster* sh)
{
	return pj_uiclass_plane(r) != NULL ? ishadow(r, sh) : r;
}

static void fill_class(Raster* r, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Raster sh;

	if (pj_uiclass_plane(r) != NULL) {
		cshadow(r, &sh);
		sh.lib->set_rect(&sh, (Pixel)cur_class, x, y, w, h);
	}
}

/*---- single raster entries ----*/

static void t_put_dot(Raster* r, Pixel c, Coor x, Coor y)
{
	Raster sh;

	base_of(r)->put_dot(r, c, x, y);
	cshadow(r, &sh)->lib->put_dot(&sh, (Pixel)cur_class, x, y);
}

static void t_cput_dot(Raster* r, Pixel c, Coor x, Coor y)
{
	Raster sh;

	base_of(r)->cput_dot(r, c, x, y);
	cshadow(r, &sh)->lib->cput_dot(&sh, (Pixel)cur_class, x, y);
}

static void t_put_hseg(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor w)
{
	Raster sh;

	base_of(r)->put_hseg(r, buf, x, y, w);
	cshadow(r, &sh)->lib->set_hline(&sh, (Pixel)cur_class, x, y, w);
}

static void t_put_vseg(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor h)
{
	Raster sh;

	base_of(r)->put_vseg(r, buf, x, y, h);
	cshadow(r, &sh)->lib->set_vline(&sh, (Pixel)cur_class, x, y, h);
}

static void t_put_rectpix(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor w, Ucoor h)
{
	base_of(r)->put_rectpix(r, buf, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static void t_set_hline(Raster* r, Pixel c, Coor x, Coor y, Ucoor w)
{
	Raster sh;

	base_of(r)->set_hline(r, c, x, y, w);
	cshadow(r, &sh)->lib->set_hline(&sh, (Pixel)cur_class, x, y, w);
}

static void t_set_vline(Raster* r, Pixel c, Coor x, Coor y, Ucoor h)
{
	Raster sh;

	base_of(r)->set_vline(r, c, x, y, h);
	cshadow(r, &sh)->lib->set_vline(&sh, (Pixel)cur_class, x, y, h);
}

static void t_set_rect(Raster* r, Pixel c, Coor x, Coor y, Ucoor w, Ucoor h)
{
	base_of(r)->set_rect(r, c, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static void t_set_rast(Raster* r, Pixel c)
{
	Raster sh;

	base_of(r)->set_rast(r, c);
	cshadow(r, &sh)->lib->set_rast(&sh, (Pixel)cur_class);
}

/* The index is changed everywhere in the rectangle, so the class is set
 * everywhere: an xor in a UI scope makes UI pixels. */
static void t_xor_rect(Raster* r, Pixel c, Coor x, Coor y, Ucoor w, Ucoor h)
{
	base_of(r)->xor_rect(r, c, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static void t_mask1blit(UBYTE* m, unsigned int mbpr, Coor mx, Coor my, Raster* r, Coor rx, Coor ry,
						Ucoor w, Ucoor h, Pixel on)
{
	Raster sh;

	base_of(r)->mask1blit(m, mbpr, mx, my, r, rx, ry, w, h, on);
	cshadow(r, &sh)->lib->mask1blit(m, mbpr, mx, my, &sh, rx, ry, w, h, (Pixel)cur_class);
}

static void t_mask2blit(UBYTE* m, unsigned int mbpr, Coor mx, Coor my, Raster* r, Coor rx, Coor ry,
						Ucoor w, Ucoor h, Pixel on, Pixel off)
{
	base_of(r)->mask2blit(m, mbpr, mx, my, r, rx, ry, w, h, on, off);
	fill_class(r, rx, ry, w, h);
}

/* Decompressors: unbrun writes the whole rectangle; lccomp and ss2 write
 * only changed runs, but the class is set over the whole rectangle. */
static void t_unbrun_rect(Raster* r, void* buf, LONG psz, Coor x, Coor y, Ucoor w, Ucoor h)
{
	base_of(r)->unbrun_rect(r, buf, psz, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static void t_unlccomp_rect(Raster* r, void* buf, LONG psz, Coor x, Coor y, Ucoor w, Ucoor h)
{
	base_of(r)->unlccomp_rect(r, buf, psz, x, y, w, h);
	fill_class(r, x, y, w, h);
}

static Errcode t_unss2_rect(Raster* r, void* buf, LONG psz, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Errcode err = base_of(r)->unss2_rect(r, buf, psz, x, y, w, h);

	fill_class(r, x, y, w, h);
	return err;
}

/*---- two raster entries ----*/

/* The raster whose library was called: dest for RL_FROM_BYTEMAP, else the
 * source (see pj_blitrect and friends). */
#define OWNER(k, s, d) ((k) == RL_FROM_BYTEMAP ? (d) : (s))

static Errcode blit_k(int k, Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
					  Ucoor h)
{
	Raster a, b;
	UBYTE* ps = pj_uiclass_plane(s);
	UBYTE* pd = pj_uiclass_plane(d);

	if (bytelayout(s) && bytelayout(d)) {
		pj_blitrect(as_bytemap(s, &a), sx, sy, as_bytemap(d, &b), dx, dy, w, h);
	} else {
		base_of(OWNER(k, s, d))->blitrect[k](s, sx, sy, d, dx, dy, w, h);
	}
	if (pd != NULL) {
		if (ps != NULL) {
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
	UBYTE* pa = pj_uiclass_plane(ra);
	UBYTE* pb = pj_uiclass_plane(rb);

	if (!(bytelayout(ra) && bytelayout(rb))) {
		/* The base goes through get_hseg/put_hseg of both rasters; the tagged
		 * side's put_hseg sets the current class. */
		base_of(OWNER(k, ra, rb))->swaprect[k](ra, ax, ay, rb, bx, by, w, h);
		return;
	}
	pj__swaprect(as_bytemap(ra, &a), ax, ay, as_bytemap(rb, &b), bx, by, w, h);
	if (pa != NULL && pb != NULL) {
		pj__swaprect(cshadow(ra, &a), ax, ay, cshadow(rb, &b), bx, by, w, h);
	} else if (pa != NULL) {
		fill_class(ra, ax, ay, w, h);
	} else if (pb != NULL) {
		fill_class(rb, bx, by, w, h);
	}
}

static Errcode tblit_k(int k, Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
					   Ucoor h, Pixel tcolor)
{
	Raster a, b;
	UBYTE* ps = pj_uiclass_plane(s);
	UBYTE* pd = pj_uiclass_plane(d);

	if (!(bytelayout(s) && bytelayout(d))) {
		return base_of(OWNER(k, s, d))->tblitrect[k](s, sx, sy, d, dx, dy, w, h, tcolor);
	}
	if (pd != NULL) {
		/* Class where the index will be written: source index != tcolor. */
		const UBYTE* si = s->hw.bm.bp[0];
		LONG sbpr = s->hw.bm.bpr;
		LONG dbpr = d->hw.bm.bpr;
		Ucoor x, y;

		for (y = 0; y < h; y++) {
			const UBYTE* srow = si + (sy + y) * sbpr + sx;
			const UBYTE* crow = ps != NULL ? ps + (sy + y) * sbpr + sx : NULL;
			UBYTE* drow = pd + (dy + y) * dbpr + dx;

			for (x = 0; x < w; x++) {
				if (srow[x] != tcolor) {
					drow[x] = crow != NULL ? crow[x] : (UBYTE)cur_class;
				}
			}
		}
	}
	pj_tblitrect(as_bytemap(s, &a), sx, sy, as_bytemap(d, &b), dx, dy, w, h, tcolor);
	return Success;
}

static Errcode zoom_k(int k, Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy, Ucoor w,
					  Ucoor h, LONG zx, LONG zy)
{
	Raster a, b;
	UBYTE* ps = pj_uiclass_plane(s);
	UBYTE* pd = pj_uiclass_plane(d);
	Errcode err;

	if (bytelayout(s) && bytelayout(d)) {
		err = pj_zoomblit(as_bytemap(s, &a), sx, sy, as_bytemap(d, &b), dx, dy, w, h, zx, zy);
	} else {
		err = base_of(OWNER(k, s, d))->zoomblit[k](s, sx, sy, d, dx, dy, w, h, zx, zy);
	}
	if (pd != NULL) {
		if (ps != NULL) {
			pj_zoomblit(cshadow(s, &a), sx, sy, cshadow(d, &b), dx, dy, w, h, zx, zy);
		} else {
			fill_class(d, dx, dy, w, h);
		}
	}
	return err;
}

static Errcode xor_k(int k, Raster* s, Raster* d)
{
	Errcode err = base_of(OWNER(k, s, d))->xor_rast[k](s, d);

	fill_class(d, 0, 0, d->width, d->height);
	return err;
}

#define BLIT_K(k)                                                                           \
	static Errcode t_blit_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,     \
							  Ucoor w, Ucoor h)                                             \
	{                                                                                       \
		return blit_k(k, s, sx, sy, d, dx, dy, w, h);                                       \
	}                                                                                       \
	static void t_swap_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,        \
						   Ucoor w, Ucoor h)                                                \
	{                                                                                       \
		swap_k(k, s, sx, sy, d, dx, dy, w, h);                                              \
	}                                                                                       \
	static Errcode t_tblit_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,    \
							   Ucoor w, Ucoor h, Pixel tc)                                  \
	{                                                                                       \
		return tblit_k(k, s, sx, sy, d, dx, dy, w, h, tc);                                  \
	}                                                                                       \
	static Errcode t_zoom_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,     \
							  Ucoor w, Ucoor h, LONG zx, LONG zy)                           \
	{                                                                                       \
		return zoom_k(k, s, sx, sy, d, dx, dy, w, h, zx, zy);                               \
	}                                                                                       \
	static Errcode t_xor_##k(Raster* s, Raster* d)                                          \
	{                                                                                       \
		return xor_k(k, s, d);                                                              \
	}

BLIT_K(0)
BLIT_K(1)
BLIT_K(2)
BLIT_K(3)

static void wrap(Rastlib* lib, const Rastlib* base)
{
	*lib = *base;
	lib->put_dot = t_put_dot;
	lib->cput_dot = t_cput_dot;
	lib->put_hseg = t_put_hseg;
	lib->put_vseg = t_put_vseg;
	lib->put_rectpix = t_put_rectpix;
	lib->set_hline = t_set_hline;
	lib->set_vline = t_set_vline;
	lib->set_rect = t_set_rect;
	lib->set_rast = t_set_rast;
	lib->xor_rect = t_xor_rect;
	lib->mask1blit = t_mask1blit;
	lib->mask2blit = t_mask2blit;
	lib->unbrun_rect = t_unbrun_rect;
	lib->unlccomp_rect = t_unlccomp_rect;
	lib->unss2_rect = t_unss2_rect;
#define SET_K(k)                    \
	lib->blitrect[k] = t_blit_##k;  \
	lib->swaprect[k] = t_swap_##k;  \
	lib->tblitrect[k] = t_tblit_##k; \
	lib->zoomblit[k] = t_zoom_##k;  \
	lib->xor_rast[k] = t_xor_##k;
	SET_K(0)
	SET_K(1)
	SET_K(2)
	SET_K(3)
#undef SET_K
}

Rastlib* pj_uiclass_screen_lib(const Rastlib* base)
{
	if (!scr_loaded) {
		scr_base = *base;
		pj_set_grc_calls(&scr_base);
		wrap(&scr_lib, &scr_base);
		scr_loaded = true;
	}
	return &scr_lib;
}

static Errcode close_tagged(Raster* r)
{
	if (r->hw.bm.bp[0] != NULL) {
		pj_free(r->hw.bm.bp[0]);
		r->hw.bm.bp[0] = NULL;
	}
	return Success;
}

static Rastlib* tagged_bytemap_lib(void)
{
	if (!tb_loaded) {
		tb_base = *pj_get_bytemap_lib();
		wrap(&tb_lib, &tb_base);
		tb_lib.close_raster = close_tagged;
		tb_loaded = true;
	}
	return &tb_lib;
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
	bm->lib = tagged_bytemap_lib();
	bm->bm.num_planes = 1;
	bm->bm.bpr = Bytemap_bpr(bm->width);
	bm->bm.psize = (ULONG)bm->bm.bpr * bm->height;
	if ((bm->bm.bp[0] = pj_malloc(2 * (size_t)bm->bm.psize)) == NULL) {
		return Err_no_memory;
	}
	memset(bm->bm.bp[0] + bm->bm.psize, UIC_PIC, bm->bm.psize);
	return Success;
}

/*--------------------------------------------------------------*/
/* UI table, cursor sprite and presentation.                    */
/*--------------------------------------------------------------*/

static uint32_t menu_rgb[5] = {0x000000, 0x646464, 0xa0a0a0, 0xffffff, 0xff0000};
static Pixel ccolor_index;
static Raster* the_screen;

static struct {
	Raster* cel;
	int x, y;
	bool visible;
	Pixel xlat[256];
} sprite;

void pj_uiclass_set_menu_rgb(const UBYTE rgb[5][3])
{
	int i;

	for (i = 0; i < 5; i++) {
		menu_rgb[i] = ((uint32_t)rgb[i][0] << 16) | ((uint32_t)rgb[i][1] << 8) | rgb[i][2];
	}
}

void pj_uiclass_set_ccolor(Pixel pic_index)
{
	ccolor_index = pic_index;
}

void pj_uiclass_sprite_set(Raster* cel, int x, int y, const Pixel* xlat)
{
	sprite.cel = cel;
	sprite.x = x;
	sprite.y = y;
	sprite.visible = cel != NULL;
	if (xlat != NULL) {
		memcpy(sprite.xlat, xlat, sizeof(sprite.xlat));
	}
}

void pj_uiclass_sprite_hide(void)
{
	sprite.visible = false;
}

void pj_uiclass_set_screen(Raster* screen)
{
	the_screen = screen;
}

Raster* pj_uiclass_screen(void)
{
	return the_screen;
}

void pj_uiclass_present(const UBYTE* index, const UBYTE* cls, int src_pitch, int w, int h,
						const uint32_t pic[256], uint32_t* out, int out_pitch)
{
	uint32_t table[512];
	int i, x, y;

	for (i = 0; i < 256; i++) {
		table[i] = 0xff000000u | pic[i];
		table[256 + i] = 0xff000000u | pic[i];
	}
	table[256 + 250] = 0xff000000u | pic[ccolor_index];
	for (i = 0; i < 5; i++) {
		table[256 + 251 + i] = 0xff000000u | menu_rgb[i];
	}

	for (y = 0; y < h; y++) {
		const UBYTE* ip = index + (size_t)y * src_pitch;
		const UBYTE* cp = cls + (size_t)y * src_pitch;
		uint32_t* op = out + (size_t)y * out_pitch;

		for (x = 0; x < w; x++) {
			op[x] = table[((unsigned)cp[x] << 8) | ip[x]];
		}
	}

	if (sprite.visible && sprite.cel != NULL) {
		Raster* c = sprite.cel;
		int cx, cy;

		for (cy = 0; cy < c->height; cy++) {
			y = sprite.y + cy;
			if (y < 0 || y >= h) {
				continue;
			}
			for (cx = 0; cx < c->width; cx++) {
				Pixel p;

				x = sprite.x + cx;
				if (x < 0 || x >= w) {
					continue;
				}
				p = GET_DOT(c, cx, cy);
				if (p == 0) {
					continue;
				}
				if (p >= 251) {
					out[(size_t)y * out_pitch + x] = table[256 + p];
				} else {
					out[(size_t)y * out_pitch + x] = table[sprite.xlat[p]];
				}
			}
		}
	}
}

#else
/* ISO C wants at least one declaration in a translation unit. */
typedef int uiclass_spike_off;
#endif /* UI_CLASS_SPIKE */
