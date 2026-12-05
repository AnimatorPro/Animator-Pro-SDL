#ifndef ZOOM_H
#define ZOOM_H

#ifndef STDTYPES_H
#include "stdtypes.h"
#endif

struct button;
struct rast;
struct short_xy;

extern struct button zpan_cycle_group;

/* muparts.c */
extern void zpan_ccycle_redraw(struct button* hanger);

/* zoom.c */
extern bool check_zoom_drag(void);
extern bool curs_in_zoombox(void);
extern void get_zoomcurs_flixy(struct short_xy* xy);
extern void close_zwinmenu(void);
extern Errcode zoom_handtool(void);
extern bool y_needs_zoom(Coor y);
extern void upd_zoom_dot(Pixel c, Coor x, Coor y);

extern void zoom_put_dot(struct raster* r, Pixel c, Coor x, Coor y);
extern void both_put_dot(struct raster* r, Pixel c, Coor x, Coor y);

extern void zoom_put_hseg(struct raster* r, Pixel* pixbuf, Coor x, Coor y, Ucoor width);

extern void zoom_txlatblit(struct raster* src, Coor sx, Coor sy, Ucoor width, Ucoor height, Coor dx,
						   Coor dy, struct tcolxldat* tcxl);

extern void zoom_put_vseg(struct raster* r, Pixel* pixbuf, Coor x, Coor y, Ucoor height);

extern void zoom_blitrect(struct raster* src, Coor sx, Coor sy, Coor x, Coor y, Coor width,
						  Coor height);

extern void rect_zoom_it(Coor x, Coor y, Coor w, Coor h);
extern void rect_zoom_it_lbh(Coor x, Coor y, Coor w, Coor h, void* data);
extern void go_zoom_settings(void);
extern void zoom_it(void);
extern bool zoom_disabled(void);
extern void toggle_zoom(struct button* m);
extern void ktoggle_zoom(void);
extern bool zoom_hidden(void);
extern void unzoom(void);
extern void rezoom(void);
extern void init_zoom(void);

struct rectangle;
struct wndo;

/* A caller-owned window the zoom machinery draws into in place of the zoom
 * window.  Attach parks the user's zoom window (unzoom()) and saves its
 * scale and centre; box is the zoomed area inside w, scale 1 to 16, and
 * (src_x, src_y) the top left pencel pixel shown, clipped to the pencel.
 * Detach puts the user's settings back and calls rezoom().  The window
 * should have userid ZOOM_WNDOID and procmouse zoom_view_procmouse. */
extern Errcode zoom_attach_view(struct wndo* w, const struct rectangle* box, SHORT scale,
								SHORT src_x, SHORT src_y);
extern void zoom_detach_view(void);
extern bool zoom_view_attached(void);

/* While a view is attached vs's zoom fields (zoom_open, zoomscale, zcentx,
 * zcenty) are the view's, not the user's.  zoom_user_settings(v) puts the
 * user's own, the ones detach restores, into v: a copy of vs about to be
 * written to a settings file.  zoom_view_settings_loaded() is called after
 * vs was loaded from a settings file: what the file says about the zoom
 * becomes the user's, and vs gets the view's back.  Both do nothing when no
 * view is attached. */
struct vsettings;
extern void zoom_user_settings(struct vsettings* v);
extern void zoom_view_settings_loaded(void);

/* The zoom window's mouse processor: makes icb.mx/my pencel coordinates and
 * snaps the cursor to the fat pixel. */
extern void zoom_view_procmouse(void);

/* The pencel rectangle the mirror functions have drawn into an attached
 * view since the last call, into *out (width 0 if none).  Clears it.
 * Returns false when nothing was drawn. */
extern bool zoom_view_take_dirty(struct rectangle* out);

/* As zoom_attach_view, with the view free to pan past the pencel's edges:
 * pencel pixel (src_x, src_y) is drawn at w's point (ox, oy), which may be
 * outside w, and src may be outside the pencel.  Only the pixels that land
 * in w are drawn (zoom_view_box says where); the rest of w is left alone.
 * Err_clipped, attaching nothing, when no pixel of the pencel lands in w. */
extern Errcode zoom_attach_view_at(struct wndo* w, SHORT ox, SHORT oy, SHORT scale, SHORT src_x,
								   SHORT src_y);

/* Where an attached view draws the pencel: the rectangle of the window
 * pencel pixel (vl.zrect.x, vl.zrect.y) starts at, as wide as the pixels
 * shown (clipped to the window). */
extern void zoom_view_box(struct rectangle* out);

/* test-only: the static zoom_box rectangle */
extern struct rectangle* zoom_box_rect_for_test(void);

#endif
