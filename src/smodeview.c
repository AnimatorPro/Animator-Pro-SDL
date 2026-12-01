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

#include "ani_poco_services.h"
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

/* The native view service: the module's ops, and what the next drain is to
 * tell it. */
static struct {
	const AniModeViewOps* ops;
	void* ud;
	bool texture_full; /* report the whole pencel */
	Rectangle texture; /* else this pencel rectangle (width 0: nothing) */
	bool frame;        /* report the frame */
	bool rerender;     /* re-render the views */
} svc;

static bool view_ok(int view)
{
	return view >= 0 && view < SMODE_VIEW_COUNT;
}

static Errcode service_set_ops(const AniModeViewOps* ops, void* ud);
static void service_get_view_rect(int view, Rectangle* out);

static const AniModeViewService view_service = {
	SMODE_VIEW_SERVICE_ABI,
	service_set_ops,
	service_get_view_rect,
};

void smode_views_begin(void)
{
	memset(&views, 0, sizeof(views));
	memset(&svc, 0, sizeof(svc));
	views.layout = SMODE_LAYOUT_NONE;
	views.scale = 1;
	views.paint[SMODE_VIEW_TEXTURE] = true;
	ani_poco_register_service(SMODE_VIEW_SERVICE_NAME, SMODE_VIEW_SERVICE_ABI, &view_service);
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

/* The module's renderer, through the service's render op. */
static void render_module(int view)
{
	View_picture* p = &views.pic[view];
	Wndo* w = views.w[view];
	AniModeDirect out;
	AniModeTexXform tx;
	const AniModeTexXform* txp = NULL;

	out.pixels = p->direct;
	out.pitch = w->width;
	out.width = w->width;
	out.height = w->height;
	if (view == SMODE_VIEW_TEXTURE) {
		Rectangle box;

		memset(&tx, 0, sizeof(tx));
		tx.scale = views.scale;
		tx.src_x = views.src_x;
		tx.src_y = views.src_y;
		if (views.attached) {
			texture_box(w, &box);
			tx.scale = vs.zoomscale;
			tx.src_x = vl.zrect.x;
			tx.src_y = vl.zrect.y;
			tx.box_x = box.x;
			tx.box_y = box.y;
			tx.box_w = box.width;
			tx.box_h = box.height;
		}
		tx.tex_w = vb.pencel->width;
		tx.tex_h = vb.pencel->height;
		txp = &tx;
	}
	svc.ops->render(svc.ud, view, view, &out, txp, 0);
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
	if (svc.ops != NULL && svc.ops->render != NULL) {
		render_module(view);
	} else {
		render_builtin(view);
	}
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

/*----------------------------------------------------------------------------
 * The native view service
 *--------------------------------------------------------------------------*/

static Errcode service_set_ops(const AniModeViewOps* ops, void* ud)
{
	if (!smode_active()) {
		return Err_uninit;
	}
	svc.ops = ops;
	svc.ud = ops != NULL ? ud : NULL;
	/* The next drain gives a new module the whole picture and the frame,
	 * and re-renders either way. */
	svc.texture_full = ops != NULL;
	svc.frame = ops != NULL;
	svc.rerender = true;
	return Success;
}

static void service_get_view_rect(int view, Rectangle* out)
{
	if (out != NULL) {
		smode_view_rect(view, out);
	}
}

const AniModeViewService* smode_view_service(void)
{
	return &view_service;
}

const AniModeViewOps* smode_view_ops(void)
{
	return svc.ops;
}

/* Add r, clipped to the pencel, to the rectangle the next drain reports. */
static void note_texture_rect(const Rectangle* r)
{
	long x0 = r->x, y0 = r->y;
	long x1 = x0 + r->width, y1 = y0 + r->height;

	if (x0 < 0) {
		x0 = 0;
	}
	if (y0 < 0) {
		y0 = 0;
	}
	if (x1 > vb.pencel->width) {
		x1 = vb.pencel->width;
	}
	if (y1 > vb.pencel->height) {
		y1 = vb.pencel->height;
	}
	if (x1 <= x0 || y1 <= y0) {
		return;
	}
	if (svc.texture.width > 0) {
		long tx1 = (long)svc.texture.x + svc.texture.width;
		long ty1 = (long)svc.texture.y + svc.texture.height;

		if (svc.texture.x < x0) {
			x0 = svc.texture.x;
		}
		if (svc.texture.y < y0) {
			y0 = svc.texture.y;
		}
		if (tx1 > x1) {
			x1 = tx1;
		}
		if (ty1 > y1) {
			y1 = ty1;
		}
	}
	svc.texture.x = (SHORT)x0;
	svc.texture.y = (SHORT)y0;
	svc.texture.width = (USHORT)(x1 - x0);
	svc.texture.height = (USHORT)(y1 - y0);
}

void smode_texture_changed(const Rectangle* rect)
{
	if (!smode_active()) {
		return;
	}
	if (rect == NULL) {
		svc.texture_full = true;
	} else {
		note_texture_rect(rect);
	}
}

void smode_views_drain(unsigned dirty)
{
	Rectangle r;
	bool texture;
	bool frame;
	bool any;

	if (zoom_view_take_dirty(&r)) {
		note_texture_rect(&r);
	}
	/* A frame change replaces the whole texture. */
	if (dirty & SMODE_DIRTY_FRAME) {
		svc.texture_full = true;
	}
	texture = svc.texture_full || svc.texture.width > 0;
	frame = svc.frame || (dirty & (SMODE_DIRTY_FRAME | SMODE_DIRTY_CMAP)) != 0;
	any = texture || frame || svc.rerender || (dirty & ~SMODE_DIRTY_INK) != 0;
	if (svc.texture_full) {
		r.x = r.y = 0;
		r.width = vb.pencel->width;
		r.height = vb.pencel->height;
	} else {
		r = svc.texture;
	}
	svc.texture_full = false;
	svc.texture.x = svc.texture.y = 0;
	svc.texture.width = svc.texture.height = 0;
	svc.frame = false;
	svc.rerender = false;
	if (svc.ops != NULL && texture && svc.ops->texture_changed != NULL) {
		svc.ops->texture_changed(svc.ud, vb.pencel, &r);
	}
	if (svc.ops != NULL && frame && svc.ops->frame_changed != NULL) {
		svc.ops->frame_changed(svc.ud, vs.frame_ix, vb.pencel->cmap);
	}
	if (any) {
		/* the views' pictures and refs follow the frame, its colours and
		 * the windows' pixels (after a tool, an undo, a frame change) */
		smode_views_refresh();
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

static void note_texture_rect(const Rectangle* r);

/* Redrawing the zoom mirror from the pencel (zoom_it, attach) changes no
 * texel, though the mirror counts it as drawn: keep what was drawn before
 * it, and drop what it adds. */
static void mirror_redraw_begin(void)
{
	Rectangle r;

	if (zoom_view_take_dirty(&r)) {
		note_texture_rect(&r);
	}
}

static void mirror_redraw_end(void)
{
	zoom_view_take_dirty(NULL);
}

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
	mirror_redraw_begin();
	err = zoom_attach_view(w, &box, (SHORT)views.scale, (SHORT)views.src_x, (SHORT)views.src_y);
	mirror_redraw_end();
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
	ani_poco_unregister_service(SMODE_VIEW_SERVICE_NAME);
	memset(&svc, 0, sizeof(svc));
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
		mirror_redraw_begin();
		zoom_it();
		mirror_redraw_end();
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
		/* The screen's mouse settings while mode_click runs: the view's
		 * would turn the positions PhysicalPollInput reads into texels. */
		load_wndo_mouset(NULL);
		smode_dispatch_click(SMODE_VIEW_TEXTURE, icb.sx - w->behind.x, icb.sy - w->behind.y,
							 buttons, mods, NULL);
		if (views.w[SMODE_VIEW_TEXTURE] == w) {
			load_wndo_mouset(w);
		}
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
