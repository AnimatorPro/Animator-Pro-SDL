/* op_view.h - objpaint.poe: what the views show, and the view options.
 *
 * The texture view's picture is the active texture through its own colours:
 * each view pixel inside the texture's rectangle is rgb[texel] of the
 * texture's shadow copy, at the view's zoom and pan; outside it, the
 * surround.  Over it, unless the render is clean or the wire option is off,
 * the UV edges of the triangles that use the active texture, and at zoom 4
 * and above a 3 x 3 dot on each of their vertices.  All of it is direct
 * colour: nothing is matched to a palette.
 *
 * The active part (ObjSetActivePart) is drawn in the highlight wire colour
 * in both views; with isolate on, the 3D view draws only it.
 *
 * The active texture is the current frame's (frame index = texture index).
 * The host reports pencel changes (texture_changed) before it reports a new
 * frame (frame_changed), so a changed rectangle is only remembered when it
 * arrives and read from the pencel at the next frame_changed or render, once
 * the active texture is known. */
#ifndef OP_VIEW_H
#define OP_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "op_camera.h"
#include "op_model.h"
#include "op_raster.h"
#include "smode.h"

/* ObjSetOption / ObjGetOption.  Colours are 0xRRGGBB. */
#define OBJ_OPT_WIRE 0         /* wires and vertex dots on (1) or off (0) */
#define OBJ_OPT_WIRE_RGB 1     /* UV wire colour */
#define OBJ_OPT_DOT_RGB 2      /* vertex dot colour */
#define OBJ_OPT_SURROUND_RGB 3 /* outside the texture in the 2D view */
#define OBJ_OPT_BACKFACES 4    /* 3D view: draw back faces (1) or cull them (0) */
#define OBJ_OPT_AFFINE 5       /* 3D view: affine texture mapping (1) */
#define OBJ_OPT_GRAD_TOP_RGB 6 /* 3D view background, top row */
#define OBJ_OPT_GRAD_BOTTOM_RGB 7 /* and bottom row */
#define OBJ_OPT_UP_Y 8 /* 3D view: the model is Y-up (1), turned to Z-up */
/* Read only: 1 once the camera was framed, moved or restored, 0 while it
 * is the default. */
#define OBJ_OPT_CAMERA_PLACED 9
#define OBJ_OPT_ISOLATE 10 /* 3D view: only the active part (1) */
#define OBJ_OPT_ACTIVE_WIRE_RGB 11 /* the active part's wire colour */
#define OBJ_OPT_PAINT_BACKFACES 12 /* 3D painting reaches back faces (1) */
/* 3D painting: faces seen at more than this angle (degrees, 0 .. 90) from
 * their normal are protected; 90 turns the test off. */
#define OBJ_OPT_GLANCING_CUTOFF 13
/* 3D painting: a bake may write this many texels (0 .. 4, whole) past a
 * triangle's UV edge into texels no triangle covers (design 7.5). */
#define OBJ_OPT_SEAM_PADDING 14
/* 3D painting, "paint only the surface first touched" (design 7.3): the
 * limit mode (OP_LIMIT_*), the normal cone's angle (degrees, 0 .. 180),
 * the plane's distance (percent of the model's box diagonal, 0 .. 100),
 * and connected only: 1 on, 0 off, -1 the mode's default (on for the cone
 * and the plane, off for the others). */
#define OBJ_OPT_LIMIT_MODE 15
#define OBJ_OPT_LIMIT_ANGLE 16
#define OBJ_OPT_LIMIT_DISTANCE 17
#define OBJ_OPT_LIMIT_CONNECTED 18
/* 3D painting, "Texel-Size Brush" (design 7.2): at a stroke's start the
 * brush is scaled by the screen pixels per texel at the pen-down (1 on,
 * 0 off). */
#define OBJ_OPT_TEXEL_BRUSH 19

/* Limit modes.  T0 is the triangle under the pen-down pixel, n0 its
 * normal and p0 the hit point; a pixel on triangle T at point p is
 * paintable when: */
#define OP_LIMIT_OFF 0      /* (no extra test) */
#define OP_LIMIT_PART 1     /* T.part == T0.part */
#define OP_LIMIT_MATERIAL 2 /* T.material == T0.material */
#define OP_LIMIT_ISLAND 3   /* T.island == T0.island */
#define OP_LIMIT_CONE 4     /* angle(T.normal, n0) <= the angle */
#define OP_LIMIT_PLANE 5    /* |(p - p0) . n0| <= the distance */
#define OP_LIMIT_COUNT 6

/* ObjPartCount, ObjSetActivePart, ObjPick kinds. */
#define OBJ_PART_GROUP OP_PART_GROUP
#define OBJ_PART_MATERIAL OP_PART_MATERIAL
/* ObjPick only: the texture (frame) a face shows. */
#define OBJ_PICK_TEXTURE 2

/* Defaults (design 6.5). */
#define OP_WIRE_RGB 0xDCDCDCu
#define OP_ACTIVE_WIRE_RGB 0xFFFFFFu
#define OP_DOT_RGB 0xFF0000u
#define OP_SURROUND_RGB 0x000000u

/* The glancing cutoff's default (design 7.3), degrees. */
#define OP_GLANCING_CUTOFF 80.0

/* The seam padding's default and largest value (design 7.5), texels. */
#define OP_SEAM_PADDING 1
#define OP_SEAM_PADDING_MAX 4

/* The limit options' defaults (design 7.3): degrees, and percent of the
 * model's box diagonal. */
#define OP_LIMIT_ANGLE 45.0
#define OP_LIMIT_DISTANCE 2.0

/* Vertex dots are drawn from this zoom up; they are 3 x 3. */
#define OP_DOT_MIN_SCALE 4

/* Where a 3D stroke first touched the model (op_paint_stroke_begin): the
 * pen-down pixel, its triangle, the triangle's unit normal and the point
 * the view ray through the pixel centre meets its plane, in model
 * coordinates. */
typedef struct OpStrokeHit {
	bool valid;
	int x, y;
	uint32_t tri;
	double normal[3];
	double point[3];
} OpStrokeHit;

typedef struct OpView {
	int active; /* texture index of the current frame, -1 for none */
	bool wire;
	uint32_t wire_rgb, dot_rgb, surround_rgb;
	bool backfaces, affine;
	uint32_t grad_top_rgb, grad_bottom_rgb;
	bool up_y;
	bool isolate;
	uint32_t active_wire_rgb;
	int part_kind, part_ix; /* the active part; part_ix -1 for none */
	OpCamera camera; /* the 3D view's */
	OpRaster* raster; /* the 3D view's buffers; NULL: it shows the surround */
	bool paint_backfaces;
	double glancing_cutoff; /* degrees */
	int seam_padding;       /* texels, 0 .. OP_SEAM_PADDING_MAX */
	int limit_mode;         /* OP_LIMIT_* */
	double limit_angle;     /* degrees, 0 .. 180 */
	double limit_distance;  /* percent of the box diagonal, 0 .. 100 */
	int limit_connected;    /* 1, 0, or -1 for the mode's default */
	bool texel_brush;       /* scale the brush to texels at a stroke's start */
	OpStrokeHit hit;        /* the current 3D stroke's first touch */
	/* the current 3D stroke's paint mask, as op_paint_stroke_begin set it:
	 * one byte per pixel, 1 = protected; the bake re-tests it */
	uint8_t* stroke_mask;
	size_t stroke_mask_cap;
	int stroke_mask_w, stroke_mask_h;
	/* pencel rectangle changed since it was last read */
	Rcel* pending_src;
	int pend_x0, pend_y0, pend_x1, pend_y1; /* x1 <= x0: nothing */
} OpView;

void op_view_init(OpView* v);

/* Free what v holds (the stroke mask) and init it again. */
void op_view_free(OpView* v);

/* Err_bad_input for an unknown option or a colour outside 0 .. 0xFFFFFF;
 * nothing changes then. */
Errcode op_view_set_option(OpView* v, int option, double value);

/* -1 for an unknown option. */
double op_view_get_option(const OpView* v, int option);

/* The rasterizer's options for the 3D view: the flags from the options, the
 * gradient's ends, and the slot of the active texture (Kd without one). */
void op_view_raster_opts(const OpView* v, const OpModel* m, OpRasterOpts* o);

/* The rasterizer's wireframe options for the 3D view. */
void op_view_wire_opts(const OpView* v, OpWireOpts* w);

/* ObjSetActivePart: part ix of kind (OBJ_PART_GROUP, OBJ_PART_MATERIAL)
 * becomes the active one; ix -1, an unknown kind or a part m does not have
 * leave none active (false for the last two). */
bool op_view_set_active_part(OpView* v, const OpModel* m, int kind, int ix);

/* ObjPick: the part of kind under pixel (x, y) of the 3D view's last
 * render, from its item buffer, or for OBJ_PICK_TEXTURE the texture the
 * face there was drawn with (-1 for one drawn flat); -1 on the background,
 * outside the view, with no render, or for an unknown kind.  x, y are in the rendered
 * picture: in the split layout, mode_click's x less the divider's 2
 * columns. */
int op_view_pick(const OpView* v, const OpModel* m, int x, int y, int kind);

/* brush_footprint (design 7.2a): the pixels of the 3D view's last render
 * a brush stamped with its centre (cx, cy) at pixel (x, y) would paint in
 * a stroke begun there: op_paint_brush_set's set, every test of the paint
 * mask and the limit mode applied.  Writes the outline of that set (set
 * pixels with a 4-neighbour outside it) and then, unless it is already
 * there, the centre pixel (x, y), as view coordinates, up to capacity
 * points; returns the count.  0 when the set is empty: such a stroke would
 * be refused, there is no render or no active texture. */
int op_view_brush_footprint(const OpView* v, OpModel* m, int x, int y, const uint8_t* brush, int bw,
							int bh, int cx, int cy, Short_xy* out, int capacity);

/* ObjGetState / ObjSetState: the view options and the camera as one line
 * of "key=value" words, "wire=1 wire_rgb=dcdcdc dot_rgb=ff0000
 * surround_rgb=000000 backfaces=0 affine=0 grad_top=87ceeb
 * grad_bottom=0047ab up_y=0 isolate=0 active_wire_rgb=ffffff
 * paint_backfaces=0 glancing=80 seam_padding=1 limit=0 limit_angle=45
 * limit_dist=2 limit_connected=-1 texel_brush=0" (colours in hex, glancing and the
 * limit's angle and distance as %.17g) and, once the camera is
 * placed, its words (op_camera_state), for the script to keep between runs.
 * Setting takes the words it knows and skips the others, so a state written
 * by a later version still loads; a known word with a bad value is
 * Err_bad_input and then nothing changes.  Any camera word places the
 * camera. */
#define OP_STATE_SIZE 512
Errcode op_view_get_state(const OpView* v, char* buf, int size);
Errcode op_view_set_state(OpView* v, const char* state);

/* texture_changed: remember that src changed inside rect (pencel
 * coordinates). */
void op_view_texture_changed(OpView* v, Rcel* src, const Rectangle* rect);

/* frame_changed: frame_ix's texture becomes the active one, its palette and
 * rgb[] are rebuilt from cmap, every texture's to_active[] is rebuilt for
 * that palette (op_paint_rebuild_to_active), and what changed is read into
 * its shadow copy. */
void op_view_frame_changed(OpView* v, OpModel* m, int frame_ix, const Cmap* cmap);

/* Read what changed into the active texture's shadow copy (allocating it if
 * the texture has none yet).  Nothing for no active texture, or a source
 * that is not the texture size. */
void op_view_flush(OpView* v, OpModel* m);

/* The scene the 3D view's near and far planes and ObjFrame fit: the whole
 * model's box (turned for up_y), a unit box at the origin with no model. */
void op_view_scene_sphere(const OpView* v, const OpModel* m, OpSphere* s);

/* render: the picture of a view of kind SMODE_VIEW_TEXTURE or
 * SMODE_VIEW_PROXY into out.  flags SMODE_RENDER_CLEAN: no wires or dots.
 * The proxy view is the model rasterized into v->raster through the camera
 * (op_camera_mvp at out's size, the scene sphere) over the gradient, then,
 * with the wire option on and not clean, its wireframe; with
 * no raster, or when the rasterizer cannot render, the gradient alone (the
 * surround with no raster at all). */
void op_view_render(OpView* v, OpModel* m, int kind, const AniModeDirect* out,
					const AniModeTexXform* tx, unsigned flags);

#endif /* OP_VIEW_H */
