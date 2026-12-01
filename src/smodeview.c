/* smodeview.c - a script mode's views: windows covering the screen, below
 * the menus and above the pencel, through which the user paints.
 *
 * The texture view shows the pencel through the zoom machinery: it is
 * attached in place of the zoom window (zoom_attach_view), so every tool and
 * ink that works in the zoom window works in it.  The pencel stays open
 * underneath, its pixels in the view's backing store.
 *
 * What a view shows is its true-colour picture (direct), composited by the
 * presentation loop over the window's indices: where the window still
 * holds the indices the picture was rendered over (ref), the picture
 * shows; where paint has changed them since, the palette does (present.h). */

#include <string.h>

#include "errcodes.h"
#include "input.h"
#include "jimk.h"
#include "memory.h"
#include "pentools.h"
#include "present.h"
#include "rastcurs.h"
#include "smode.h"
#include "tagrast.h"
#include "wndo.h"
#include "zoom.h"

/* A view's picture: view-sized, pitch the window's width. */
typedef struct {
	uint32_t* direct;
	UBYTE* ref;
	UBYTE* row; /* the presentation loop's visibility scratch */
	Pj_present_view pv;
	bool layered; /* pv is registered with the presentation loop */
} View_picture;

static struct {
	int layout;
	int scale;        /* texture view: 1 to 16 */
	int src_x, src_y; /* texture view: pencel pixel at its top left */
	bool attached;    /* the texture view is the zoom's window */
	bool paint[SMODE_VIEW_COUNT];
	Wndo* w[SMODE_VIEW_COUNT];
	View_picture pic[SMODE_VIEW_COUNT];
} views;

static bool view_ok(int view)
{
	return view >= 0 && view < SMODE_VIEW_COUNT;
}

void smode_views_begin(void)
{
	memset(&views, 0, sizeof(views));
	views.layout = SMODE_LAYOUT_NONE;
	views.scale = 1;
	views.paint[SMODE_VIEW_TEXTURE] = true;
}

/* The rectangle of the texture view the texture at views.scale fills: the
 * whole view, or where the texture is smaller than the view, the texture
 * centred in it. */
static void texture_box(const Wndo* w, Rectangle* box)
{
	long tw = (long)vb.pencel->width * views.scale;
	long th = (long)vb.pencel->height * views.scale;

	box->width = (SHORT)(tw < w->width ? tw : w->width);
	box->height = (SHORT)(th < w->height ? th : w->height);
	box->x = (SHORT)((w->width - box->width) / 2);
	box->y = (SHORT)((w->height - box->height) / 2);
}

/*----------------------------------------------------------------------------
 * The true-colour picture
 *--------------------------------------------------------------------------*/

static void picture_visible_row(void* data, int vy, uint8_t* out)
{
	wndo_visible_row((Wndo*)data, (Coor)vy, out);
}

static void free_picture(int view)
{
	View_picture* p = &views.pic[view];

	if (p->layered) {
		pj_present_remove_view(&p->pv);
	}
	pj_gentle_free(p->direct);
	pj_gentle_free(p->ref);
	pj_gentle_free(p->row);
	memset(p, 0, sizeof(*p));
}

/* Buffers for view's open window, registered with the presentation loop
 * (empty until the first refresh, ref all 0 and direct black). */
static Errcode alloc_picture(int view)
{
	View_picture* p = &views.pic[view];
	Wndo* w = views.w[view];
	size_t n = (size_t)w->width * w->height;

	memset(p, 0, sizeof(*p));
	p->direct = pj_zalloc(n * sizeof(uint32_t));
	p->ref = pj_zalloc(n);
	p->row = pj_zalloc(w->width);
	if (p->direct == NULL || p->ref == NULL || p->row == NULL) {
		free_picture(view);
		return Err_no_memory;
	}
	p->pv.x = w->behind.x;
	p->pv.y = w->behind.y;
	p->pv.w = w->width;
	p->pv.h = w->height;
	p->pv.direct = p->direct;
	p->pv.ref = p->ref;
	p->pv.visible_row = picture_visible_row;
	p->pv.visible_data = w;
	p->pv.row = p->row;
	if (pj_present_add_view(&p->pv) < 0) {
		free_picture(view);
		return Err_no_memory;
	}
	p->layered = true;
	return Success;
}

/* The built-in renderer: the window through the screen palette inside the
 * texture's rectangle, the surround outside it.  Reads ref, which holds the
 * window's indices. */
static void render_builtin(int view)
{
	View_picture* p = &views.pic[view];
	Wndo* w = views.w[view];
	const uint32_t* pal = pj_present_table(); /* the picture palette half */
	Rectangle box;
	int x, y;

	box.x = box.y = box.width = box.height = 0;
	if (view == SMODE_VIEW_TEXTURE && views.attached) {
		texture_box(w, &box);
	}
	for (y = 0; y < w->height; y++) {
		const UBYTE* rp = p->ref + (size_t)y * w->width;
		uint32_t* dp = p->direct + (size_t)y * w->width;
		bool rows_in = y >= box.y && y < box.y + box.height;

		for (x = 0; x < w->width; x++) {
			if (rows_in && x >= box.x && x < box.x + box.width) {
				dp[x] = pal[rp[x]] & 0xFFFFFFu;
			} else {
				dp[x] = SMODE_SURROUND_RGB;
			}
		}
	}
}

Errcode smode_view_refresh(int view)
{
	View_picture* p;
	Wndo* w;
	int y;

	if (!view_ok(view)) {
		return Err_bad_input;
	}
	w = views.w[view];
	p = &views.pic[view];
	if (w == NULL || p->ref == NULL) {
		return Err_not_found;
	}
	for (y = 0; y < w->height; y++) {
		pj_get_hseg(w, p->ref + (size_t)y * w->width, 0, (Coor)y, w->width);
	}
	render_builtin(view);
	return Success;
}

void smode_views_refresh(void)
{
	int i;

	for (i = 0; i < SMODE_VIEW_COUNT; ++i) {
		if (views.w[i] != NULL) {
			smode_view_refresh(i);
		}
	}
}

Errcode smode_view_buffers(int view, uint32_t** direct, UBYTE** ref)
{
	*direct = NULL;
	*ref = NULL;
	if (!view_ok(view) || views.w[view] == NULL || views.pic[view].direct == NULL) {
		return Err_not_found;
	}
	*direct = views.pic[view].direct;
	*ref = views.pic[view].ref;
	return Success;
}

/*----------------------------------------------------------------------------
 * The texture view
 *--------------------------------------------------------------------------*/

/* Point the zoom at the texture view at views.scale and source, and render
 * its picture. */
static Errcode attach_texture(void)
{
	Wndo* w = views.w[SMODE_VIEW_TEXTURE];
	Rectangle box;
	Errcode err;

	texture_box(w, &box);
	/* The surround is part of the picture: picture-class pixels (index 0)
	 * the picture covers.  The box is redrawn by attach. */
	pj_class_push(PJ_CLASS_PIC);
	pj_set_rast(w, 0);
	pj_class_pop();
	err = zoom_attach_view(w, &box, (SHORT)views.scale, (SHORT)views.src_x, (SHORT)views.src_y);
	if (err < Success) {
		return err;
	}
	views.attached = true;
	views.src_x = vl.zrect.x;
	views.src_y = vl.zrect.y;
	smode_view_refresh(SMODE_VIEW_TEXTURE);
	return Success;
}

static void detach_texture(void)
{
	if (views.attached) {
		views.attached = false;
		zoom_detach_view();
	}
}

/* A window covering the screen, just above the pencel (so below every
 * menu), set up to look like the zoom window to the rest of the program. */
static Errcode open_texture_view(void)
{
	WndoInit wi;
	Wndo* w;
	Errcode err;

	memset(&wi, 0, sizeof(wi));
	wi.x = 0;
	wi.y = 0;
	wi.width = vb.screen->wndo.width;
	wi.height = vb.screen->wndo.height;
	wi.screen = vb.screen;
	wi.over = PENWNDO;
	wi.flags = WNDO_UICLASS;
	wi.cursor = &zoom_pencel_cursor;
	if ((err = open_wndo(&w, &wi)) < Success) {
		return err;
	}
	w->userid = ZOOM_WNDOID;
	w->ioflags = MBPEN;
	w->doit = smode_texview_doit;
	w->procmouse = zoom_view_procmouse;
	views.w[SMODE_VIEW_TEXTURE] = w;
	if ((err = alloc_picture(SMODE_VIEW_TEXTURE)) < Success || (err = attach_texture()) < Success) {
		free_picture(SMODE_VIEW_TEXTURE);
		close_wndo(w);
		views.w[SMODE_VIEW_TEXTURE] = NULL;
	}
	return err;
}

static void close_views(void)
{
	int i;

	detach_texture();
	for (i = 0; i < SMODE_VIEW_COUNT; ++i) {
		free_picture(i);
		if (views.w[i] != NULL) {
			close_wndo(views.w[i]);
			views.w[i] = NULL;
		}
	}
}

void smode_views_end(void)
{
	close_views();
	views.layout = SMODE_LAYOUT_NONE;
}

Errcode smode_set_layout(int layout)
{
	Errcode err;

	if (!smode_active()) {
		return Err_uninit;
	}
	switch (layout) {
		case SMODE_LAYOUT_NONE:
		case SMODE_LAYOUT_TEXTURE:
			break;
		case SMODE_LAYOUT_PROXY:
		case SMODE_LAYOUT_SPLIT:
			return Err_unimpl;
		default:
			return Err_bad_input;
	}
	if (layout == views.layout) {
		return Success;
	}
	close_views();
	views.layout = SMODE_LAYOUT_NONE;
	smode_invalidate(SMODE_DIRTY_LAYOUT);
	if (layout == SMODE_LAYOUT_TEXTURE) {
		if ((err = open_texture_view()) < Success) {
			return err;
		}
	}
	views.layout = layout;
	return Success;
}

int smode_layout(void)
{
	return views.layout;
}

Wndo* smode_view_wndo(int view)
{
	return view_ok(view) ? views.w[view] : NULL;
}

Errcode smode_view_rect(int view, Rectangle* r)
{
	Wndo* w = smode_view_wndo(view);

	if (w == NULL) {
		r->x = r->y = r->width = r->height = 0;
		return Err_not_found;
	}
	r->x = w->behind.x;
	r->y = w->behind.y;
	r->width = w->width;
	r->height = w->height;
	return Success;
}

int smode_view_at(int x, int y)
{
	Rectangle r;
	int i;

	for (i = 0; i < SMODE_VIEW_COUNT; ++i) {
		if (smode_view_rect(i, &r) >= Success && x >= r.x && x < r.x + r.width && y >= r.y &&
			y < r.y + r.height) {
			return i;
		}
	}
	return -1;
}

Errcode smode_set_texture_zoom(int scale, int src_x, int src_y)
{
	Errcode err;

	if (!smode_active()) {
		return Err_uninit;
	}
	if (scale < 1 || scale > 16) {
		return Err_bad_input;
	}
	views.scale = scale;
	views.src_x = src_x;
	views.src_y = src_y;
	if (views.w[SMODE_VIEW_TEXTURE] == NULL) {
		return Success;
	}
	detach_texture();
	if ((err = attach_texture()) < Success) {
		/* nothing is shown: give the view up */
		close_views();
		views.layout = SMODE_LAYOUT_NONE;
		smode_invalidate(SMODE_DIRTY_LAYOUT);
	}
	return err;
}

void smode_texture_zoom(int* scale, int* src_x, int* src_y)
{
	*scale = views.scale;
	*src_x = views.src_x;
	*src_y = views.src_y;
}

Errcode smode_set_paint(int view, bool enabled)
{
	if (!view_ok(view)) {
		return Err_bad_input;
	}
	views.paint[view] = enabled;
	return Success;
}

bool smode_paint(int view)
{
	return view_ok(view) && views.paint[view];
}

Errcode smode_redraw(int view)
{
	if (!view_ok(view)) {
		return Err_bad_input;
	}
	if (views.w[view] == NULL) {
		return Err_not_found;
	}
	if (view == SMODE_VIEW_TEXTURE && views.attached) {
		zoom_it();
	}
	return smode_view_refresh(view);
}

int smode_modifiers(void)
{
	int mods = 0;

	if (icb.state & KBSHIFT) {
		mods |= SMODE_SHIFT;
	}
	if (icb.state & KBCTRL) {
		mods |= SMODE_CTRL;
	}
	if (icb.state & KBALT) {
		mods |= SMODE_ALT;
	}
	return mods;
}

int smode_texview_doit(void* wndo)
{
	Wndo* w = wndo;
	int mods = smode_modifiers();
	int buttons = 0;

	if (w == NULL || w != views.w[SMODE_VIEW_TEXTURE] || !views.attached) {
		return 0;
	}
	if ((mods & SMODE_ALT) || !views.paint[SMODE_VIEW_TEXTURE]) {
		if (icb.state & MBPEN) {
			buttons |= SMODE_BUTTON_PEN;
		}
		if (icb.state & MBRIGHT) {
			buttons |= SMODE_BUTTON_RIGHT;
		}
		smode_dispatch_click(SMODE_VIEW_TEXTURE, icb.sx - w->behind.x, icb.sy - w->behind.y,
							 buttons, mods, NULL);
		return 1;
	}
	if (!curs_in_zoombox()) {
		return 1; /* the surround: not the texture */
	}
	smode_set_in_tool(true);
	do_pen_tool(w);
	smode_set_in_tool(false);
	smode_invalidate(SMODE_DIRTY_PIXELS);
	smode_drain();
	return 1;
}
