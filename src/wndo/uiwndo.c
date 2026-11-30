/* uiwndo.c - class scopes for UI-class windows (UI_CLASS_SPIKE).
 *
 * A window flagged WNDO_UICLASS keeps its normal library (the multi-raster
 * window library or one of the one-raster libraries chosen by
 * build_all_clips), but every entry that writes pixels runs inside a UIC_UI
 * scope.  The inner library is remembered in for_the_futcha[0].
 */
#ifdef UI_CLASS_SPIKE

#include "rastlib.h"
#define WNDO_INTERNALS
#include "uiclass.h"
#include "wndo.h"

Rastlib* get_window_lib(void);
Rastlib* get_wndo_r1lib(void);
Rastlib* get_wndo_r1oslib(void);

enum { IN_WINDOW, IN_R1, IN_R1OS, IN_COUNT };

static Rastlib ui_libs[IN_COUNT];
static bool loaded;

static const Rastlib* inner(Raster* r)
{
	switch (((Wndo*)r)->for_the_futcha[0]) {
		case IN_R1:
			return get_wndo_r1lib();
		case IN_R1OS:
			return get_wndo_r1oslib();
		default:
			return get_window_lib();
	}
}

#define SCOPED(call)                       \
	do {                                   \
		int prev_ = pj_uiclass_push(UIC_UI); \
		call;                              \
		pj_uiclass_pop(prev_);             \
	} while (0)

static void u_put_dot(Raster* r, Pixel c, Coor x, Coor y)
{
	SCOPED(inner(r)->put_dot(r, c, x, y));
}

static void u_cput_dot(Raster* r, Pixel c, Coor x, Coor y)
{
	SCOPED(inner(r)->cput_dot(r, c, x, y));
}

static void u_put_hseg(Raster* r, Pixel* b, Coor x, Coor y, Ucoor w)
{
	SCOPED(inner(r)->put_hseg(r, b, x, y, w));
}

static void u_put_vseg(Raster* r, Pixel* b, Coor x, Coor y, Ucoor h)
{
	SCOPED(inner(r)->put_vseg(r, b, x, y, h));
}

static void u_put_rectpix(Raster* r, Pixel* b, Coor x, Coor y, Ucoor w, Ucoor h)
{
	SCOPED(inner(r)->put_rectpix(r, b, x, y, w, h));
}

static void u_set_hline(Raster* r, Pixel c, Coor x, Coor y, Ucoor w)
{
	SCOPED(inner(r)->set_hline(r, c, x, y, w));
}

static void u_set_vline(Raster* r, Pixel c, Coor x, Coor y, Ucoor h)
{
	SCOPED(inner(r)->set_vline(r, c, x, y, h));
}

static void u_set_rect(Raster* r, Pixel c, Coor x, Coor y, Ucoor w, Ucoor h)
{
	SCOPED(inner(r)->set_rect(r, c, x, y, w, h));
}

static void u_set_rast(Raster* r, Pixel c)
{
	SCOPED(inner(r)->set_rast(r, c));
}

static void u_xor_rect(Raster* r, Pixel c, Coor x, Coor y, Ucoor w, Ucoor h)
{
	SCOPED(inner(r)->xor_rect(r, c, x, y, w, h));
}

static void u_mask1blit(UBYTE* m, unsigned int mbpr, Coor mx, Coor my, Raster* r, Coor rx, Coor ry,
						Ucoor w, Ucoor h, Pixel on)
{
	SCOPED(inner(r)->mask1blit(m, mbpr, mx, my, r, rx, ry, w, h, on));
}

static void u_mask2blit(UBYTE* m, unsigned int mbpr, Coor mx, Coor my, Raster* r, Coor rx, Coor ry,
						Ucoor w, Ucoor h, Pixel on, Pixel off)
{
	SCOPED(inner(r)->mask2blit(m, mbpr, mx, my, r, rx, ry, w, h, on, off));
}

static void u_unbrun_rect(Raster* r, void* b, LONG ps, Coor x, Coor y, Ucoor w, Ucoor h)
{
	SCOPED(inner(r)->unbrun_rect(r, b, ps, x, y, w, h));
}

static void u_unlccomp_rect(Raster* r, void* b, LONG ps, Coor x, Coor y, Ucoor w, Ucoor h)
{
	SCOPED(inner(r)->unlccomp_rect(r, b, ps, x, y, w, h));
}

static Errcode u_unss2_rect(Raster* r, void* b, LONG ps, Coor x, Coor y, Ucoor w, Ucoor h)
{
	Errcode err;

	SCOPED(err = inner(r)->unss2_rect(r, b, ps, x, y, w, h));
	return err;
}

/* Two-raster entries: the window is the dest for RL_FROM_BYTEMAP and the
 * source otherwise.  A UI window as the source of a blit into something
 * else still runs in a UI scope; only writes into tagged rasters that do
 * not copy classes from a tagged source see it. */
#define OWNER(k, s, d) ((k) == RL_FROM_BYTEMAP ? (d) : (s))

#define U_K(k)                                                                             \
	static Errcode u_blit_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,    \
							  Ucoor w, Ucoor h)                                            \
	{                                                                                      \
		Errcode err;                                                                       \
		SCOPED(err = inner(OWNER(k, s, d))->blitrect[k](s, sx, sy, d, dx, dy, w, h));      \
		return err;                                                                        \
	}                                                                                      \
	static void u_swap_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,       \
						   Ucoor w, Ucoor h)                                               \
	{                                                                                      \
		SCOPED(inner(OWNER(k, s, d))->swaprect[k](s, sx, sy, d, dx, dy, w, h));            \
	}                                                                                      \
	static Errcode u_tblit_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,   \
							   Ucoor w, Ucoor h, Pixel tc)                                 \
	{                                                                                      \
		Errcode err;                                                                       \
		SCOPED(err = inner(OWNER(k, s, d))->tblitrect[k](s, sx, sy, d, dx, dy, w, h, tc)); \
		return err;                                                                        \
	}                                                                                      \
	static Errcode u_zoom_##k(Raster* s, Coor sx, Coor sy, Raster* d, Coor dx, Coor dy,    \
							  Ucoor w, Ucoor h, LONG zx, LONG zy)                          \
	{                                                                                      \
		Errcode err;                                                                       \
		SCOPED(err = inner(OWNER(k, s, d))->zoomblit[k](s, sx, sy, d, dx, dy, w, h, zx,    \
														zy));                              \
		return err;                                                                        \
	}

U_K(0)
U_K(1)
U_K(2)
U_K(3)

static void load(void)
{
	int i;

	for (i = 0; i < IN_COUNT; i++) {
		Rastlib* lib = &ui_libs[i];

		*lib = *(i == IN_R1 ? get_wndo_r1lib() : i == IN_R1OS ? get_wndo_r1oslib() : get_window_lib());
		lib->put_dot = u_put_dot;
		lib->cput_dot = u_cput_dot;
		lib->put_hseg = u_put_hseg;
		lib->put_vseg = u_put_vseg;
		lib->put_rectpix = u_put_rectpix;
		lib->set_hline = u_set_hline;
		lib->set_vline = u_set_vline;
		lib->set_rect = u_set_rect;
		lib->set_rast = u_set_rast;
		lib->xor_rect = u_xor_rect;
		lib->mask1blit = u_mask1blit;
		lib->mask2blit = u_mask2blit;
		lib->unbrun_rect = u_unbrun_rect;
		lib->unlccomp_rect = u_unlccomp_rect;
		lib->unss2_rect = u_unss2_rect;
#define SET_K(k)                   \
	lib->blitrect[k] = u_blit_##k; \
	lib->swaprect[k] = u_swap_##k; \
	lib->tblitrect[k] = u_tblit_##k; \
	lib->zoomblit[k] = u_zoom_##k;
		SET_K(0)
		SET_K(1)
		SET_K(2)
		SET_K(3)
#undef SET_K
	}
	loaded = true;
}

void uiwndo_wrap_lib(Wndo* w)
{
	int which;

	if (!(w->flags & WNDO_UICLASS)) {
		return;
	}
	if (!loaded) {
		load();
	}
	if (w->lib == get_wndo_r1lib()) {
		which = IN_R1;
	} else if (w->lib == get_wndo_r1oslib()) {
		which = IN_R1OS;
	} else if (w->lib == get_window_lib()) {
		which = IN_WINDOW;
	} else {
		return; /* already wrapped */
	}
	w->for_the_futcha[0] = which;
	w->lib = &ui_libs[which];
}

#else
/* ISO C wants at least one declaration in a translation unit. */
typedef int uiwndo_spike_off;
#endif /* UI_CLASS_SPIKE */
