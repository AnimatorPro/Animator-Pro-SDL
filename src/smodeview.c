/* smodeview.c - a script mode's views: windows covering the screen, below
 * the menus and above the pencel, through which the user paints.
 *
 * The texture view shows the pencel through the zoom machinery: it is
 * attached in place of the zoom window (zoom_attach_view), so every tool and
 * ink that works in the zoom window works in it.  The pencel stays open
 * underneath, its pixels in the view's backing store.
 *
 * The proxy view shows the module's picture of the model.  Idle, its window
 * and ref hold one fill index, so all of it shows the picture.  A pen-down
 * in it runs the pen tool on the module's index image, with the window
 * swapped in as the pencel until the tool returns, and bakes each stroke
 * into the real pencel (smode_proxy_doit); or, with Alt or Ctrl, paint
 * off, no module to paint through or an ink it refuses, it goes to
 * mode_click.  A colour pick over it asks the module for the texel's index
 * (smode_view_pick).  In the split layout its first two columns are the
 * divider, which the host draws; the module renders right of them.
 * While it is open a wait task re-renders it during a stroke in the texture
 * view, so the paint shows on the model as it goes on.  Idle over it, the
 * brush ring shows where the current brush would paint (smode.h).
 *
 * What a view shows is its true-colour picture (direct), composited by the
 * presentation loop over the window's indices: where the window still
 * holds the indices the picture was rendered over (ref), the picture
 * shows; where paint has changed them since, the palette does (present.h). */

#define INPUT_INTERNALS /* icb.mcurs_up: is the cursor drawn */
#include <math.h>
#include <string.h>

#include "ani_poco_services.h"
#include "brush.h"
#include "errcodes.h"
#include "fli.h"
#include "grid.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "mask.h"
#include "memory.h"
#include "pentools.h"
#include "present.h"
#include "rastcurs.h"
#include "redo.h"
#include "render.h"
#include "smode.h"
#include "tagrast.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#include "wndo.h"
#include "zoom.h"

/* A view's picture: view-sized, pitch the window's width. */
/* The proxy view's window and ref while idle. */
#define PROXY_FILL 0

typedef struct {
	uint32_t* direct;
	UBYTE* ref;
	UBYTE* row; /* the presentation loop's visibility scratch */
	Pj_present_view pv;
	bool layered;             /* pv is registered with the presentation loop */
	bool ref_read;            /* ref holds the window as of ref_writes */
	unsigned long ref_writes; /* pj_present_screen_writes() then */
} View_picture;

static struct {
	int layout;
	int scale;        /* texture view: 1 to 16 */
	int src_x, src_y; /* texture view: pencel pixel at its top left */
	bool attached;    /* the texture view is the zoom's window */
	int split_x;      /* SPLIT: the proxy view's left edge */
	int divider;      /* columns of divider at the proxy view's left */
	bool paint[SMODE_VIEW_COUNT];
	bool stale[SMODE_VIEW_COUNT]; /* its input changed since it rendered */
	Waitask live;                 /* the live refresh, while the proxy is open */
	long live_last;               /* when it last rendered */
	Wndo* w[SMODE_VIEW_COUNT];
	View_picture pic[SMODE_VIEW_COUNT];
	unsigned long ref_reads[SMODE_VIEW_COUNT]; /* for tests */
	unsigned long renders[SMODE_VIEW_COUNT];
} views;

/* The brush ring over the proxy view, its points in the window's
 * coordinates, and what it was asked for. */
#define RING_CAP (BRUSH_MAX_WIDTH * BRUSH_MAX_HEIGHT + 1)
#define RING_BRUSH (BRUSH_MAX_WIDTH * BRUSH_MAX_HEIGHT)

static struct {
	Pj_present_ring_px px[RING_CAP];
	Short_xy pts[RING_CAP];
	int count;
	bool valid;              /* px is the footprint of what follows */
	int x, y;                /* the cursor, window coordinates */
	unsigned long pic;       /* the picture it was taken on */
	UBYTE brush[RING_BRUSH]; /* the brush, rows bw apart */
	int bw, bh, cx, cy;
} ring;

static unsigned long proxy_pic; /* bumped by every proxy picture */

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
	views.split_x = vb.screen->wndo.width / 2;
	views.paint[SMODE_VIEW_TEXTURE] = true;
	ani_poco_register_service(SMODE_VIEW_SERVICE_NAME, SMODE_VIEW_SERVICE_ABI, &view_service);
}

/* The rectangle of the texture view the texture at views.scale fills: the
 * whole view, or where the texture is smaller than the view, the texture
 * centred in it. */
/* The texture at scale centred in w where it is smaller: box is where it
 * is drawn with source 0, 0 (all of w along an axis where it is larger). */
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
		zoom_view_box(&box);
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
static void render_module(int view, unsigned flags)
{
	View_picture* p = &views.pic[view];
	Wndo* w = views.w[view];
	AniModeDirect out;
	AniModeTexXform tx;
	const AniModeTexXform* txp = NULL;
	int off = view == SMODE_VIEW_PROXY ? views.divider : 0;

	if (w->width <= off) {
		return;
	}
	out.pixels = p->direct + off;
	out.pitch = w->width;
	out.width = w->width - off;
	out.height = w->height;
	if (view == SMODE_VIEW_TEXTURE) {
		Rectangle box;

		memset(&tx, 0, sizeof(tx));
		tx.scale = views.scale;
		tx.src_x = views.src_x;
		tx.src_y = views.src_y;
		if (views.attached) {
			zoom_view_box(&box);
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
	svc.ops->render(svc.ud, view, view, &out, txp, flags);
	if (view == SMODE_VIEW_PROXY) {
		proxy_pic++;
	}
}

/* The divider: the proxy view's first columns, in the split layout. */
static void draw_divider(int view)
{
	View_picture* p = &views.pic[view];
	Wndo* w = views.w[view];
	int x, y;

	if (view != SMODE_VIEW_PROXY) {
		return;
	}
	for (y = 0; y < w->height; y++) {
		uint32_t* dp = p->direct + (size_t)y * w->width;

		for (x = 0; x < views.divider && x < w->width; x++) {
			dp[x] = SMODE_DIVIDER_RGB;
		}
	}
}

static bool module_renders(void)
{
	return svc.ops != NULL && svc.ops->render != NULL;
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
	/* Navigation re-renders without touching the window: no window write
	 * since the last copy, no copy. */
	if (!p->ref_read || p->ref_writes != pj_present_screen_writes()) {
		for (y = 0; y < w->height; y++) {
			pj_get_hseg(w, p->ref + (size_t)y * w->width, 0, (Coor)y, w->width);
		}
		p->ref_read = true;
		p->ref_writes = pj_present_screen_writes();
		views.ref_reads[view]++;
	}
	if (module_renders()) {
		render_module(view, 0);
	} else {
		render_builtin(view);
	}
	draw_divider(view);
	views.renders[view]++;
	views.stale[view] = false;
	pj_present_invalidate();
	return Success;
}

unsigned long smode_view_ref_reads(int view)
{
	return view_ok(view) ? views.ref_reads[view] : 0;
}

unsigned long smode_view_renders(int view)
{
	return view_ok(view) ? views.renders[view] : 0;
}

static void mark_stale(void)
{
	int i;

	for (i = 0; i < SMODE_VIEW_COUNT; ++i) {
		views.stale[i] = true;
	}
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
	mark_stale();
	return Success;
}

static void service_get_view_rect(int view, Rectangle* out)
{
	if (out == NULL) {
		return;
	}
	if (smode_view_rect(view, out) >= Success && view == SMODE_VIEW_PROXY && views.divider > 0) {
		int off = views.divider < out->width ? views.divider : out->width;

		out->x = (SHORT)(out->x + off);
		out->width = (USHORT)(out->width - off);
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
	mark_stale();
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
		mark_stale();
	} else {
		note_texture_rect(rect);
	}
}

/* Tell the module of the texels changed since the last report, if any. */
static void report_texture(void)
{
	Rectangle r;
	bool texture = svc.texture_full || svc.texture.width > 0;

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
	if (svc.ops != NULL && texture && svc.ops->texture_changed != NULL) {
		svc.ops->texture_changed(svc.ud, vb.pencel, &r);
	}
}

void smode_views_drain(unsigned dirty)
{
	Rectangle r;
	bool frame;
	int i;

	if (zoom_view_take_dirty(&r)) {
		note_texture_rect(&r);
	}
	/* A frame change replaces the whole texture. */
	if (dirty & SMODE_DIRTY_FRAME) {
		svc.texture_full = true;
	}
	frame = svc.frame || (dirty & (SMODE_DIRTY_FRAME | SMODE_DIRTY_CMAP)) != 0;
	/* What every view shows follows the frame, its colours, its texels and
	 * the overlays.  A tool's texels are in the mirror's rectangle; a pan or
	 * zoom, ModeRedraw and a layout render their views themselves. */
	if (frame || svc.texture_full || svc.rerender || (dirty & SMODE_DIRTY_OVERLAY) != 0) {
		mark_stale();
	}
	svc.frame = false;
	svc.rerender = false;
	report_texture();
	if (svc.ops != NULL && frame && svc.ops->frame_changed != NULL) {
		svc.ops->frame_changed(svc.ud, vs.frame_ix, vb.pencel->cmap);
	}
	for (i = 0; i < SMODE_VIEW_COUNT; ++i) {
		if (views.w[i] != NULL && views.stale[i]) {
			smode_view_refresh(i);
		}
	}
}

bool smode_views_live_refresh(long now)
{
	Rectangle r;

	if (views.w[SMODE_VIEW_PROXY] == NULL || views.pic[SMODE_VIEW_PROXY].direct == NULL ||
		!module_renders() || svc.frame || smode_proxy_stroke_armed() ||
		now - views.live_last < SMODE_LIVE_REFRESH_MS) {
		return false;
	}
	if (zoom_view_take_dirty(&r)) {
		note_texture_rect(&r);
	}
	if (!svc.texture_full && svc.texture.width == 0) {
		return false;
	}
	report_texture();
	/* The proxy's window and ref hold the fill: only the picture changes. */
	render_module(SMODE_VIEW_PROXY, 0);
	draw_divider(SMODE_VIEW_PROXY);
	views.renders[SMODE_VIEW_PROXY]++;
	views.stale[SMODE_VIEW_PROXY] = false;
	views.live_last = now;
	pj_present_invalidate();
	return true;
}

static int live_refresh_task(Waitask* wt)
{
	(void)wt;
	smode_views_live_refresh(pj_clock_1000());
	/* the picture may have changed, or the cursor left the view */
	smode_views_track_ring();
	return 0; /* stay */
}

/*----------------------------------------------------------------------------
 * The brush ring
 *--------------------------------------------------------------------------*/

static void ring_cursor_show(Cursorhdr* ch);
static void ring_cursor_hide(Cursorhdr* ch);

/* The proxy view's cursor: the screen's, or none over a ring. */
static Cursorhdr ring_cursor = {ring_cursor_show, ring_cursor_hide, ring_cursor_show};

static Cursorhdr* plain_cursor(void)
{
	return vb.screen != NULL ? vb.screen->cursor : NULL;
}

static void ring_cursor_show(Cursorhdr* ch)
{
	Cursorhdr* plain = plain_cursor();

	(void)ch;
	smode_views_track_ring();
	if (ring.count > 0) {
		pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
	} else if (plain != NULL && plain != &ring_cursor && plain->showit != NULL) {
		plain->showit(plain);
	}
}

static void ring_set(int count)
{
	View_picture* p = &views.pic[SMODE_VIEW_PROXY];

	ring.count = count;
	p->pv.ring = count > 0 ? ring.px : NULL;
	p->pv.ring_count = count;
}

static void ring_clear(void)
{
	ring.valid = false;
	ring_set(0);
}

/* Hidden with the cursor: a pen-down is coming, or the cursor went to
 * another window. */
static void ring_cursor_hide(Cursorhdr* ch)
{
	Cursorhdr* plain = plain_cursor();

	(void)ch;
	ring_clear();
	if (plain != NULL && plain != &ring_cursor && plain->hideit != NULL) {
		plain->hideit(plain);
	} else {
		pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
	}
}

/* The proxy view's procmouse: the cursor moved over it. */
static bool proxy_swapped(void);

/* During a 3D stroke the grid snaps in the view (design 7.6): the swap
 * rescaled vl.grid to the window.  As penwin_procmouse does for the
 * pencel's window. */
static void proxy_grid(void)
{
	Wndo* w = views.w[SMODE_VIEW_PROXY];

	if (!proxy_swapped() || !vs.use_grid || vl.grid.width <= 0 || vl.grid.height <= 0 ||
		w == NULL) {
		return;
	}
	grid_flixy(&icb.mx, &icb.my);
	if (mouseon_wndo(w)) {
		icb.cx = icb.mx + icb.mset.oset.x; /* the cursor follows the grid */
		icb.cy = icb.my + icb.mset.oset.y;
		if (icb.cx == icb.lastcx && icb.cy == icb.lastcy) {
			icb.state &= ~(MMOVE);
		}
	}
}

static void proxy_procmouse(void)
{
	proxy_grid();
	smode_views_track_ring();
}

static bool texel_brush_size(int x, int y, int* size);

/* The brush a stamp at module point x, y would use, as render_brush reads
 * it, into ring's brush fields; false if it is what they hold already.
 * With "Texel-Size Brush" it is the brush a stroke begun there gets: the
 * user's is set to that size for the copy and put straight back. */
static bool ring_take_brush(int x, int y)
{
	UBYTE b[RING_BRUSH];
	int bw = 1, bh = 1, cx = 0, cy = 0, size, user = 0;
	bool scaled = vs.use_brush && texel_brush_size(x, y, &size) && size != get_brush_size();
	const Rbrush* rb;

	if (scaled) {
		user = get_brush_size();
		set_brush_size(size);
	}
	rb = vl.brush;
	b[0] = 1;
	if (vs.use_brush && rb != NULL && rb->rast != NULL && rb->width > 0 && rb->height > 0) {
		const UBYTE* plane = rb->rast->bm.bp[0];
		int bpr = rb->rast->bm.bpr;
		int row;

		bw = rb->width < BRUSH_MAX_WIDTH ? rb->width : BRUSH_MAX_WIDTH;
		bh = rb->height < BRUSH_MAX_HEIGHT ? rb->height : BRUSH_MAX_HEIGHT;
		cx = rb->cent.x;
		cy = rb->cent.y;
		for (row = 0; row < bh; row++) {
			memcpy(b + (size_t)row * bw, plane + (size_t)row * bpr, (size_t)bw);
		}
	}
	if (scaled) {
		set_brush_size(user);
	}
	if (bw == ring.bw && bh == ring.bh && cx == ring.cx && cy == ring.cy &&
		memcmp(b, ring.brush, (size_t)bw * bh) == 0) {
		return false;
	}
	memcpy(ring.brush, b, (size_t)bw * bh);
	ring.bw = bw;
	ring.bh = bh;
	ring.cx = cx;
	ring.cy = cy;
	return true;
}

/* The cursor's point in the proxy view's window if the ring is to show
 * there. */
static bool ring_wanted(int* x, int* y)
{
	Wndo* w = views.w[SMODE_VIEW_PROXY];

	if (w == NULL || views.pic[SMODE_VIEW_PROXY].direct == NULL || svc.ops == NULL ||
		svc.ops->brush_footprint == NULL || !views.paint[SMODE_VIEW_PROXY] || smode_in_tool() ||
		smode_in_callback() || vl.hide_brush || (icb.state & (MBPEN | MBRIGHT)) != 0 ||
		!mouseon_wndo(w)) {
		return false;
	}
	*x = icb.sx - w->behind.x;
	*y = icb.sy - w->behind.y;
	return *x >= views.divider;
}

void smode_views_track_ring(void)
{
	int x, y, n, i, before = ring.count;
	bool brush_new;

	if (!ring_wanted(&x, &y)) {
		ring_clear();
	} else {
		brush_new = ring_take_brush(x - views.divider, y);
		if (!ring.valid || brush_new || x != ring.x || y != ring.y || ring.pic != proxy_pic) {
			/* the module's picture starts right of the divider */
			n = svc.ops->brush_footprint(svc.ud, SMODE_VIEW_PROXY, x - views.divider, y,
										 ring.brush, ring.bw, ring.bh, ring.cx, ring.cy,
										 ring.pts, RING_CAP);
			if (n < 0) {
				n = 0;
			}
			if (n > RING_CAP) {
				n = RING_CAP;
			}
			for (i = 0; i < n; i++) {
				ring.px[i].x = ring.pts[i].x + views.divider;
				ring.px[i].y = ring.pts[i].y;
				ring.px[i].rgb = PJ_PRESENT_RING_CONTRAST;
			}
			ring_set(n);
			ring.valid = true;
			ring.x = x;
			ring.y = y;
			ring.pic = proxy_pic;
		}
	}
	/* a ring appearing or going changes the sprite under the cursor */
	if ((before > 0) != (ring.count > 0) && icb.curs == &ring_cursor && icb.mset.on &&
		icb.mcurs_up > 0) {
		if (ring.count > 0) {
			pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
		} else if (plain_cursor() != NULL && plain_cursor()->showit != NULL) {
			plain_cursor()->showit(plain_cursor());
		}
	}
}

int smode_view_ring(int* xy, int capacity)
{
	int i;

	for (i = 0; xy != NULL && i < ring.count && i < capacity; i++) {
		xy[2 * i] = ring.px[i].x;
		xy[2 * i + 1] = ring.px[i].y;
	}
	return ring.count;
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
/* Keep *src so that some of a texture size long shows in a view side long
 * with texel 0 at origin o: from the texel just showing at the far side
 * down to the last texel at the near one. */
static void clamp_source(int* src, int o, int side, int size, int scale)
{
	int lo = -((side - o + scale - 1) / scale) + 1;

	if (*src < lo) {
		*src = lo;
	}
	if (*src > size - 1) {
		*src = size - 1;
	}
}

/* Attach the texture view at the zoom and pan asked for.  The source is
 * free to go past the texture's edges (the surround shows there), as far as
 * leaves one texel in view; at source 0, 0 a texture smaller than the view
 * is centred in it. */
static Errcode attach_texture(void)
{
	Wndo* w = views.w[SMODE_VIEW_TEXTURE];
	Rectangle box;
	Errcode err;

	texture_box(w, &box);
	clamp_source(&views.src_x, box.x, w->width, vb.pencel->width, views.scale);
	clamp_source(&views.src_y, box.y, w->height, vb.pencel->height, views.scale);
	/* The surround is part of the picture: picture-class pixels (index 0)
	 * the picture covers.  The box is redrawn by attach. */
	pj_class_push(PJ_CLASS_PIC);
	pj_set_rast(w, 0);
	pj_class_pop();
	mirror_redraw_begin();
	err = zoom_attach_view_at(w, box.x, box.y, (SHORT)views.scale, (SHORT)views.src_x,
							  (SHORT)views.src_y);
	mirror_redraw_end();
	if (err < Success) {
		return err;
	}
	views.attached = true;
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

/* A view's window at r, just above the pencel (so below every menu). */
static Errcode open_view_wndo(Wndo** pw, const Rectangle* r, void* cursor)
{
	WndoInit wi;

	memset(&wi, 0, sizeof(wi));
	wi.x = r->x;
	wi.y = r->y;
	wi.width = r->width;
	wi.height = r->height;
	wi.screen = vb.screen;
	wi.over = PENWNDO;
	wi.flags = WNDO_UICLASS;
	wi.cursor = cursor;
	return open_wndo(pw, &wi);
}

/* The texture view at r, set up to look like the zoom window to the rest
 * of the program. */
static Errcode open_texture_view(const Rectangle* r)
{
	Wndo* w;
	Errcode err;

	if ((err = open_view_wndo(&w, r, &zoom_pencel_cursor)) < Success) {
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

/* The proxy view at r, divider columns of it the divider.  Its window and
 * ref hold the fill (picture class), so all of it shows the picture. */
static Errcode open_proxy_view(const Rectangle* r, int divider)
{
	Wndo* w;
	Errcode err;

	if ((err = open_view_wndo(&w, r, &ring_cursor)) < Success) {
		return err;
	}
	w->ioflags = MBPEN;
	w->doit = smode_proxy_doit;
	w->procmouse = proxy_procmouse;
	pj_class_push(PJ_CLASS_PIC);
	pj_set_rast(w, PROXY_FILL);
	pj_class_pop();
	views.w[SMODE_VIEW_PROXY] = w;
	views.divider = divider;
	memset(&ring, 0, sizeof(ring));
	if ((err = alloc_picture(SMODE_VIEW_PROXY)) < Success) {
		close_wndo(w);
		views.w[SMODE_VIEW_PROXY] = NULL;
		views.divider = 0;
		return err;
	}
	smode_view_refresh(SMODE_VIEW_PROXY);
	views.live_last = pj_clock_1000() - SMODE_LIVE_REFRESH_MS;
	init_waitask(&views.live, (FUNC)live_refresh_task, NULL, 0);
	add_waitask(&views.live);
	return Success;
}

static void close_views(void)
{
	int i;

	if (WT_ISATTACHED(&views.live)) {
		rem_waitask(&views.live);
	}
	views.divider = 0;
	memset(&ring, 0, sizeof(ring));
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
	Rectangle full, left, right;
	Errcode err;

	if (!smode_active()) {
		return Err_uninit;
	}
	switch (layout) {
		case SMODE_LAYOUT_NONE:
		case SMODE_LAYOUT_TEXTURE:
		case SMODE_LAYOUT_PROXY:
		case SMODE_LAYOUT_SPLIT:
			break;
		default:
			return Err_bad_input;
	}
	if (layout == views.layout) {
		return Success;
	}
	close_views();
	views.layout = SMODE_LAYOUT_NONE;
	smode_invalidate(SMODE_DIRTY_LAYOUT);
	full.x = full.y = 0;
	full.width = vb.screen->wndo.width;
	full.height = vb.screen->wndo.height;
	left = right = full;
	left.width = (USHORT)views.split_x;
	right.x = (SHORT)views.split_x;
	right.width = (USHORT)(full.width - views.split_x);
	switch (layout) {
		case SMODE_LAYOUT_TEXTURE:
			err = open_texture_view(&full);
			break;
		case SMODE_LAYOUT_PROXY:
			err = open_proxy_view(&full, 0);
			break;
		case SMODE_LAYOUT_SPLIT:
			if ((err = open_texture_view(&left)) >= Success &&
				(err = open_proxy_view(&right, SMODE_DIVIDER_COLS)) < Success) {
				close_views();
			}
			break;
		default:
			err = Success;
			break;
	}
	if (err < Success) {
		return err;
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

/* A pen-down in view's window w to mode_click, x, y relative to w. */
static void click_to_script(int view, Wndo* w, int mods)
{
	int buttons = 0;

	if (icb.state & MBPEN) {
		buttons |= SMODE_BUTTON_PEN;
	}
	if (icb.state & MBRIGHT) {
		buttons |= SMODE_BUTTON_RIGHT;
	}
	/* The screen's mouse settings while mode_click runs: the texture
	 * view's would turn the positions PhysicalPollInput reads into texels. */
	load_wndo_mouset(NULL);
	smode_dispatch_click(view, icb.sx - w->behind.x, icb.sy - w->behind.y, buttons, mods, NULL);
	if (views.w[view] == w) {
		load_wndo_mouset(w);
	}
}

/*----------------------------------------------------------------------------
 * 3D painting: the pencel swap and the stroke hooks (design 4.12.3)
 *
 * From a pen-down in the proxy view until its tool returns, the view's
 * window is the pencel and holds the module's index image.  The stroke
 * hooks in tti_input bake each stroke into the real pencel as it ends:
 * the swap is undone for the bake and done again after it.
 *--------------------------------------------------------------------------*/

/* What the swap replaces, as it was. */
typedef struct {
	Rcel* pencel;
	Rcel* undof;
	Bitmap* mask;
	BYTE use_mask, make_mask, multi, zoom_open;
	Wndo* zoomwndo; /* the marquees draw into it whatever zoom_open says */
	Rendata rdta;   /* the render clip and gradient rectangle */
	/* scaled to the pencel's size by reres_settings: restored, not
	 * recomputed, so nothing rounds */
	SHORT flidiag_scale, rgr, zwinw, zwinh;
	Short_xy flicent, rgc, quickcent, zwincent;
	Rectangle grid, expand_pos;
	Rectangle twin; /* the Text tool leaves its box here */
	/* pti_input marks the frame dirty; only a bake that writes should */
	char dirty_frame;
	long dirty_strokes;
} Pencel_swap;

static struct {
	bool armed;   /* the tool is running */
	bool swapped; /* the window is the pencel now */
	bool refused; /* stroke_begin refused a pen-down */
	Wndo* w;
	int off;           /* the divider: the module's x is the window's less off */
	int mw, mh;        /* the module's picture's size */
	Rcel* vundof;      /* view-sized undof; its pixels are the view's ref */
	Bitmap* vmask;     /* view-sized paint mask (bit set = protected) */
	Rcel* before;      /* module-sized: the index image the stroke started on */
	Rcel* after;       /* module-sized: the view at the flush */
	Bitmap* mmask;     /* module-sized: what stroke_begin fills */
	Bitmap* vwritten;  /* view-sized: the pixels the tool wrote (render_record_mask) */
	Bitmap* msame;     /* module-sized: written, the colour already there */
	Rcel* same_before; /* module-sized: after, differing only at msame's pixels */
	bool any_same;
	bool brush_scaled; /* the texel-size brush set the brush for a stroke */
	int brush_size;    /* the user's size, put back at the flush */
	Pencel_swap saved;
} paint;

/* Why the pen-down mode_click is handling did not paint
 * (smode_paint_refused). */
static int refused_why;

int smode_paint_refused(void)
{
	return refused_why;
}

bool smode_proxy_stroke_armed(void)
{
	return paint.armed;
}

static bool proxy_swapped(void)
{
	return paint.swapped;
}

static bool paint_ops(void)
{
	return module_renders() && svc.ops->render_index != NULL && svc.ops->stroke_begin != NULL &&
		   svc.ops->stroke_bake != NULL;
}

static UBYTE* rcel_pixels(Rcel* r)
{
	return ((Bytemap*)r)->bm.bp[0];
}

static void free_paint_buffers(void)
{
	if (paint.vundof != NULL) {
		pj_rcel_free(paint.vundof);
	}
	if (paint.before != NULL) {
		pj_rcel_free(paint.before);
	}
	if (paint.after != NULL) {
		pj_rcel_free(paint.after);
	}
	if (paint.vmask != NULL) {
		free_mask(paint.vmask);
	}
	if (paint.mmask != NULL) {
		free_mask(paint.mmask);
	}
	if (paint.vwritten != NULL) {
		free_mask(paint.vwritten);
	}
	if (paint.msame != NULL) {
		free_mask(paint.msame);
	}
	if (paint.same_before != NULL) {
		pj_rcel_free(paint.same_before);
	}
	paint.vundof = paint.before = paint.after = paint.same_before = NULL;
	paint.vmask = paint.mmask = paint.vwritten = paint.msame = NULL;
}

static Errcode alloc_paint_buffers(Wndo* w)
{
	Errcode err;

	paint.w = w;
	paint.off = views.divider;
	paint.mw = w->width - views.divider;
	paint.mh = w->height;
	if ((err = valloc_ramcel(&paint.vundof, w->width, w->height)) < Success ||
		(err = valloc_ramcel(&paint.before, (SHORT)paint.mw, (USHORT)paint.mh)) < Success ||
		(err = valloc_ramcel(&paint.after, (SHORT)paint.mw, (USHORT)paint.mh)) < Success ||
		(err = alloc_mask(&paint.vmask, w->width, w->height)) < Success ||
		(err = alloc_mask(&paint.mmask, (USHORT)paint.mw, (USHORT)paint.mh)) < Success ||
		(err = alloc_mask(&paint.vwritten, w->width, w->height)) < Success ||
		(err = alloc_mask(&paint.msame, (USHORT)paint.mw, (USHORT)paint.mh)) < Success ||
		(err = valloc_ramcel(&paint.same_before, (SHORT)paint.mw, (USHORT)paint.mh)) < Success) {
		free_paint_buffers();
		return err;
	}
	pj_clear_rast(paint.mmask);
	pj_clear_rast(paint.vwritten);
	/* the active palette: what the indices are colours of */
	pj_cmap_copy(vb.pencel->cmap, paint.vundof->cmap);
	pj_cmap_copy(vb.pencel->cmap, paint.before->cmap);
	pj_cmap_copy(vb.pencel->cmap, paint.after->cmap);
	pj_cmap_copy(vb.pencel->cmap, paint.same_before->cmap);
	return Success;
}

/* The picture without wires, then the index image the module makes from
 * it into the window (right of the divider), into before and into the
 * view-sized undof.  With the real pencel in. */
static void load_index_image(void)
{
	Wndo* w = paint.w;

	render_module(SMODE_VIEW_PROXY, SMODE_RENDER_CLEAN);
	draw_divider(SMODE_VIEW_PROXY);
	pj_set_rast(paint.before, PROXY_FILL);
	svc.ops->render_index(svc.ud, SMODE_VIEW_PROXY, paint.before, PROXY_FILL);
	pj_class_push(PJ_CLASS_PIC);
	if (paint.off > 0) {
		pj_set_rect(w, PROXY_FILL, 0, 0, (Ucoor)paint.off, (Ucoor)w->height);
	}
	pj_blitrect(paint.before, 0, 0, w, (Coor)paint.off, 0, (Coor)paint.mw, (Coor)paint.mh);
	pj_class_pop();
	pj_blitrect(w, 0, 0, paint.vundof, 0, 0, w->width, w->height);
	if (paint.vwritten != NULL) {
		pj_clear_rast(paint.vwritten);
		pj_clear_rast(paint.msame);
		paint.any_same = false;
	}
}

static void swap_in(void)
{
	Pencel_swap* s = &paint.saved;

	s->pencel = vb.pencel;
	s->undof = undof;
	s->mask = mask_rast;
	s->use_mask = vs.use_mask;
	s->make_mask = vs.make_mask;
	s->multi = vs.multi;
	s->zoom_open = vs.zoom_open;
	s->zoomwndo = vl.zoomwndo;
	s->rdta = rdta;
	s->flidiag_scale = vl.flidiag_scale;
	s->rgr = vl.rgr;
	s->zwinw = vl.zwinw;
	s->zwinh = vl.zwinh;
	s->flicent = vl.flicent;
	s->rgc = vl.rgc;
	s->quickcent = vl.quickcent;
	s->zwincent = vl.zwincent;
	s->grid = vl.grid;
	s->expand_pos = vl.expand_pos;
	s->twin = vs.twin;
	s->dirty_frame = dirty_frame;
	s->dirty_strokes = dirty_strokes;

	vb.pencel = (Rcel*)paint.w;
	undof = paint.vundof;
	mask_rast = paint.vmask;
	render_record_mask = paint.vwritten;
	vs.use_mask = 1;
	vs.make_mask = 0;
	vs.multi = 0;
	vs.zoom_open = 0;
	vl.zoomwndo = NULL;
	set_render_clip(NULL);
	reres_settings(); /* R Grad's centre and the grid: the view's */
	/* the tools' own undo pushes would snapshot the window into the
	 * pencel's history */
	undo_modal_enter();
	paint.swapped = true;
}

static void swap_out(void)
{
	Pencel_swap* s = &paint.saved;

	if (!paint.swapped) {
		return;
	}
	undo_modal_leave();
	render_record_mask = NULL;
	vb.pencel = s->pencel;
	undof = s->undof;
	mask_rast = s->mask;
	vs.use_mask = s->use_mask;
	vs.make_mask = s->make_mask;
	vs.multi = s->multi;
	vs.zoom_open = s->zoom_open;
	vl.zoomwndo = s->zoomwndo;
	rdta = s->rdta;
	vl.flidiag_scale = s->flidiag_scale;
	vl.rgr = s->rgr;
	vl.zwinw = s->zwinw;
	vl.zwinh = s->zwinh;
	vl.flicent = s->flicent;
	vl.rgc = s->rgc;
	vl.quickcent = s->quickcent;
	vl.zwincent = s->zwincent;
	vl.grid = s->grid;
	vl.expand_pos = s->expand_pos;
	vs.twin = s->twin;
	dirty_frame = s->dirty_frame;
	dirty_strokes = s->dirty_strokes;
	paint.swapped = false;
}

/* Read the view into after and find where the stroke painted: where it
 * differs from before, and (paint.msame) where the tool wrote the colour
 * already there: the texels under such a pixel that it does not show may
 * not have that colour, so it is baked too (bake).  A protected pixel is
 * put back: Move, Text and the like blit past the mask, and what the bake
 * is given is only what may be painted. */
static bool stroke_changes(Rectangle* r)
{
	const UBYTE* b = rcel_pixels(paint.before);
	UBYTE* a;
	int x, y, x0 = paint.mw, y0 = paint.mh, x1 = -1, y1 = -1;
	bool put_back = false;

	pj_blitrect(paint.w, (Coor)paint.off, 0, paint.after, 0, 0, (Coor)paint.mw, (Coor)paint.mh);
	a = rcel_pixels(paint.after);
	for (y = 0; y < paint.mh; y++, a += paint.mw, b += paint.mw) {
		bool row = false;

		const UBYTE* wrow = paint.vwritten->bm.bp[0] + (size_t)y * paint.vwritten->bm.bpr;
		bool any_written = false;

		for (x = 0; x < paint.mw && !any_written; x++) {
			int vx = x + paint.off;

			any_written = (wrow[vx >> 3] & (0x80 >> (vx & 7))) != 0;
		}
		if (!any_written && memcmp(a, b, (size_t)paint.mw) == 0) {
			continue;
		}
		for (x = 0; x < paint.mw; x++) {
			int vx = x + paint.off;

			if (a[x] == b[x]) {
				if ((wrow[vx >> 3] & (0x80 >> (vx & 7))) == 0 ||
					pj_get_dot(paint.mmask, x, y) != 0) {
					continue;
				}
				pj_put_dot(paint.msame, 1, x, y); /* written, same colour */
				paint.any_same = true;
				row = true;
				if (x < x0) {
					x0 = x;
				}
				if (x > x1) {
					x1 = x;
				}
				continue;
			}
			if (pj_get_dot(paint.mmask, x, y) != 0) {
				a[x] = b[x];
				put_back = true;
				continue;
			}
			row = true;
			if (x < x0) {
				x0 = x;
			}
			if (x > x1) {
				x1 = x;
			}
		}
		if (row) {
			if (y < y0) {
				y0 = y;
			}
			y1 = y;
		}
	}
	if (put_back) {
		pj_class_push(PJ_CLASS_PIC);
		pj_blitrect(paint.after, 0, 0, paint.w, (Coor)paint.off, 0, (Coor)paint.mw, (Coor)paint.mh);
		pj_class_pop();
	}
	if (x1 < 0) {
		return false;
	}
	r->x = (SHORT)x0;
	r->y = (SHORT)y0;
	r->width = (USHORT)(x1 - x0 + 1);
	r->height = (USHORT)(y1 - y0 + 1);
	return true;
}

/* The stroke's change into the real pencel, as one UNDO_FRAME step unless
 * no texel changed.  With the real pencel in. */
static void bake(const Rectangle* r)
{
	unsigned flags = 0;
	Bitmap* user_mask = NULL;
	bool pushed;
	int written;

	if (vs.use_mask) {
		flags |= SMODE_BAKE_USE_MASK;
	}
	if (vs.make_mask) {
		flags |= SMODE_BAKE_MAKE_MASK;
	}
	if (flags != 0) {
		user_mask = mask_rast;
	}
	pushed = undo_begin(UNDO_FRAME) == Success;
	written = 0;
	/* first the pixels the tool wrote in the colour they already showed,
	 * as a bake of after against a copy differing only there; then the
	 * changed pixels, so where both reach a texel the change stays */
	if (paint.any_same) {
		UBYTE* sb = rcel_pixels(paint.same_before);
		const UBYTE* a = rcel_pixels(paint.after);
		int x, y;

		memcpy(sb, a, (size_t)paint.mw * (size_t)paint.mh);
		for (y = 0; y < paint.mh; y++) {
			for (x = 0; x < paint.mw; x++) {
				if (pj_get_dot(paint.msame, x, y) != 0) {
					sb[(size_t)y * paint.mw + x] = (UBYTE)(a[(size_t)y * paint.mw + x] ^ 1);
				}
			}
		}
		written += svc.ops->stroke_bake(svc.ud, paint.same_before, paint.after, r, vb.pencel,
										user_mask, flags);
	}
	written +=
		svc.ops->stroke_bake(svc.ud, paint.before, paint.after, r, vb.pencel, user_mask, flags);
	if (written <= 0) {
		if (pushed) {
			undo_pop();
		}
		return;
	}
	dirties();
	/* the module re-renders from the new texels; the texture view shows
	 * them now */
	smode_texture_changed(NULL);
	report_texture();
	if (views.attached) {
		mirror_redraw_begin();
		zoom_it();
		mirror_redraw_end();
		smode_view_refresh(SMODE_VIEW_TEXTURE);
	}
}

/* pentool_stroke_flush: at every tti_input, bake what the stroke before
 * changed. */
static void stroke_flush(void)
{
	Rectangle r;
	Rendata inner;

	if (paint.brush_scaled) {
		paint.brush_scaled = false;
		set_brush_size(paint.brush_size);
	}
	if (!paint.swapped || !stroke_changes(&r)) {
		return;
	}
	/* the tool's clip and gradient carry on after the bake */
	inner = rdta;
	swap_out();
	bake(&r);
	load_index_image();
	swap_in();
	rdta = inner;
}

/* "Texel-Size Brush" (design 7.2): the brush size for a stroke begun at
 * module point x, y, the user's brush's width scaled from texels to the
 * screen pixels per texel the module reports there; false when it reports
 * none (the option off, nothing paintable) or the brush is off. */
static bool texel_brush_size(int x, int y, int* size)
{
	double ppt, across;

	if (svc.ops == NULL || svc.ops->pixels_per_texel == NULL || !vs.use_brush) {
		return false;
	}
	ppt = svc.ops->pixels_per_texel(svc.ud, SMODE_VIEW_PROXY, x, y);
	if (!(ppt > 0.0) || ppt > 1e6) {
		return false;
	}
	across = floor((get_brush_size() + 1) * ppt + 0.5);
	*size = across > SMODE_BRUSH_SIZE_MAX + 1 ? SMODE_BRUSH_SIZE_MAX : (int)across - 1;
	if (*size < 0) {
		*size = 0;
	}
	return true;
}

/* The brush for a stroke begun at module point x, y, scaled by
 * texel_brush_size.  The flush puts the user's size back. */
static void scale_brush(int x, int y)
{
	int size;

	if (!texel_brush_size(x, y, &size)) {
		return;
	}
	paint.brush_size = get_brush_size();
	paint.brush_scaled = true;
	set_brush_size(size);
}

/* pentool_stroke_begin: the module's paint mask for a pen-down at window
 * point x, y, or a refusal. */
static bool stroke_begin(SHORT x, SHORT y)
{
	int mx = x - paint.off;
	int vx, vy;

	if (!paint.swapped) {
		return true;
	}
	pj_clear_rast(paint.mmask);
	if (mx < 0 || mx >= paint.mw || y < 0 || y >= paint.mh ||
		!svc.ops->stroke_begin(svc.ud, mx, y, paint.mmask)) {
		paint.refused = true;
		return false;
	}
	scale_brush(mx, y);
	/* the divider is never painted */
	pj_clear_rast(paint.vmask);
	for (vy = 0; vy < paint.mh; vy++) {
		for (vx = 0; vx < paint.off; vx++) {
			pj_put_dot(paint.vmask, 1, vx, vy);
		}
		for (vx = 0; vx < paint.mw; vx++) {
			if (pj_get_dot(paint.mmask, vx, vy) != 0) {
				pj_put_dot(paint.vmask, 1, vx + paint.off, vy);
			}
		}
	}
	return true;
}

/* Can a pen-down in the proxy view w paint? */
static bool proxy_paints(const Wndo* w)
{
	return views.paint[SMODE_VIEW_PROXY] && paint_ops() && vl.ptool != NULL &&
		   vl.ptool->doptool != NULL && views.pic[SMODE_VIEW_PROXY].direct != NULL &&
		   w->width > views.divider && !paint.armed;
}

/* Is the current ink one the proxy view refuses?  Scrape reads the swap
 * screen, which is the pencel's size, not the view's.  (Tile is safe:
 * its cel reads wrap, n-02-05.) */
static bool ink_refused(void)
{
	return vl.ink != NULL && (vl.ink->needs & INK_NEEDS_ALT) != 0;
}

/* Poly, Curve and Shape save their shape to poly_name, in the view's
 * coordinates here.  The user's shape (Use Last Poly, Edit Poly, Save
 * Polygon) is kept aside for the stroke and put back after it, and a
 * shape the stroke left where there was none is removed.  If it cannot be
 * put back (pj_copyfile reports why), the kept copy stays, and the next
 * stroke tries again before keeping anything. */
static char poly_kept_name[] = "=:AATEMP3D.PLY";

typedef enum { POLY_NONE, POLY_KEPT, POLY_UNTOUCHED } Poly_keep;

static Poly_keep keep_poly(void)
{
	if (pj_exists(poly_kept_name)) {
		/* the last put-back failed: the user's shape is the kept one */
		if (pj_copyfile(poly_kept_name, poly_name) < Success) {
			return POLY_UNTOUCHED;
		}
		pj_delete(poly_kept_name);
	}
	if (!pj_exists(poly_name)) {
		return POLY_NONE;
	}
	/* if it cannot be kept, leave it alone, as before */
	return pj_copyfile(poly_name, poly_kept_name) >= Success ? POLY_KEPT : POLY_UNTOUCHED;
}

static void restore_poly(Poly_keep kept)
{
	switch (kept) {
		case POLY_KEPT:
			if (pj_copyfile(poly_kept_name, poly_name) >= Success) {
				pj_delete(poly_kept_name);
			}
			break;
		case POLY_NONE:
			pj_delete(poly_name);
			break;
		default:
			break;
	}
}

/* Run the current pen tool on the proxy view's index image. */
static void proxy_stroke(Wndo* w)
{
	View_picture* p = &views.pic[SMODE_VIEW_PROXY];
	Pentool* pt = vl.ptool;
	Errcode err;
	bool refused;
	Poly_keep poly;

	memset(&paint, 0, sizeof(paint));
	if ((err = alloc_paint_buffers(w)) < Success) {
		softerr(err, "!%s", "tool_fail", pt->ot.name);
		return;
	}
	load_index_image();
	/* painted pixels show through the palette; a rubber band's erase
	 * brings the picture back */
	p->pv.ref = rcel_pixels(paint.vundof);
	swap_in();
	proxy_grid(); /* the pen-down, read before the swap */
	paint.armed = true;
	pentool_stroke_flush = stroke_flush;
	pentool_stroke_begin = stroke_begin;
	smode_set_in_tool(true);
	poly = keep_poly();
	err = pt->doptool(pt, w);
	restore_poly(poly);
	stroke_flush(); /* the last stroke */
	pentool_stroke_flush = NULL;
	pentool_stroke_begin = NULL;
	paint.armed = false;
	swap_out();
	/* the Repeat record is in view coordinates */
	clear_redo();
	smode_set_in_tool(false);
	refused = paint.refused;

	/* idle again: the fill, all picture */
	p->pv.ref = p->ref;
	pj_class_push(PJ_CLASS_PIC);
	pj_set_rast(w, PROXY_FILL);
	pj_class_pop();
	memset(p->ref, PROXY_FILL, (size_t)w->width * w->height);
	free_paint_buffers();
	memset(&paint, 0, sizeof(paint));
	views.stale[SMODE_VIEW_PROXY] = true;
	if (err < Success && err != Err_abort) {
		softerr(err, "!%s", "tool_fail", pt->ot.name);
	}
	smode_invalidate(SMODE_DIRTY_PIXELS);
	if (refused) {
		/* the refused pen-down is mode_click's, not the menu loop's */
		icb.reuse = 0;
		refused_why = SMODE_REFUSED_SURFACE;
		click_to_script(SMODE_VIEW_PROXY, w, smode_modifiers());
		refused_why = SMODE_REFUSED_NONE;
	} else {
		smode_drain();
	}
}

int smode_proxy_doit(void* wndo)
{
	Wndo* w = wndo;
	int mods;

	if (w == NULL || w != views.w[SMODE_VIEW_PROXY]) {
		return 0;
	}
	/* no ring while the pen is down: a stroke or a navigation drag */
	ring_clear();
	mods = smode_modifiers();
	/* Alt navigates, Ctrl picks: both are the script's */
	if ((mods & (SMODE_ALT | SMODE_CTRL)) || !proxy_paints(w)) {
		click_to_script(SMODE_VIEW_PROXY, w, mods);
		return 1;
	}
	if (ink_refused()) {
		refused_why = SMODE_REFUSED_INK;
		click_to_script(SMODE_VIEW_PROXY, w, mods);
		refused_why = SMODE_REFUSED_NONE;
		return 1;
	}
	proxy_stroke(w);
	return 1;
}

bool smode_view_pick(int sx, int sy, Pixel* out)
{
	Wndo* w = views.w[SMODE_VIEW_PROXY];
	int x, y, ix;

	if (w == NULL || out == NULL || !smode_active() || paint.armed) {
		return false;
	}
	x = sx - w->behind.x;
	y = sy - w->behind.y;
	if (x < views.divider || x >= w->width || y < 0 || y >= w->height ||
		!wndo_dot_visible(w, x, y) || !module_renders() || svc.ops->pick_index == NULL) {
		return false;
	}
	ix = svc.ops->pick_index(svc.ud, SMODE_VIEW_PROXY, x - views.divider, y);
	if (ix >= 0 && ix < COLORS) {
		*out = (Pixel)ix;
	}
	return true;
}

int smode_texview_doit(void* wndo)
{
	Wndo* w = wndo;
	int mods = smode_modifiers();

	if (w == NULL || w != views.w[SMODE_VIEW_TEXTURE] || !views.attached) {
		return 0;
	}
	if ((mods & SMODE_ALT) || !views.paint[SMODE_VIEW_TEXTURE]) {
		click_to_script(SMODE_VIEW_TEXTURE, w, mods);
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
