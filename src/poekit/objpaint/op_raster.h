/* op_raster.h - objpaint.poe: the software rasterizer of the 3D view
 * (design 6.1, 6.2, 6.5).
 *
 * The model through a 4 x 4 model-view-projection into a view: the picture
 * goes to the host's direct-colour buffer, and the module keeps, per view
 * pixel, a depth (1/w, larger is nearer, 0 for background), an item
 * (triangle index + 1, 0 for background) and the texel the pixel sampled
 * (x, y; OP_RASTER_NO_TEXEL for background and flat faces).  Every model
 * pixel written to the picture writes all three, so they always agree.
 *
 * Clip space is OpenGL's: a point is in front of the near plane when
 * z >= -w, and the view is -w <= x, y <= w with y up.  Pixel (x, y), rows
 * from the top, has its centre at x + 0.5, y + 0.5.
 *
 * - Faces are culled in clip space unless OP_RASTER_BACKFACES is set: a
 *   face is front-facing when it is counter-clockwise on the screen.
 * - Only the near plane is clipped (Sutherland-Hodgman).  X and Y are
 *   scissored to the view; a triangle reaching beyond 2^20 pixels is also
 *   clipped to that guard band, which nothing on the view can tell.
 * - Corners are snapped to 28.4 fixed point and covered with integer edge
 *   functions and the top-left fill rule, so triangles sharing an edge cover
 *   each pixel along it exactly once.
 * - Texture coordinates are perspective-correct, divided at every pixel,
 *   from per-triangle plane equations of u/w, v/w and 1/w (kept for the
 *   bake: op_raster_plane).  OP_RASTER_AFFINE interpolates u and v linearly
 *   on the screen instead, per triangle; depth stays perspective.
 * - The texel is the nearest one, wrapped, v flipped (op_uv_texel); its
 *   colour is the sampling texture's own rgb[].  Index 0 of a texture with
 *   alpha on is not drawn at all.
 * - A triangle's texture is its material's texture in the shown slot, else
 *   its Kd texture; with neither (or no shadow copy yet) it is flat Kd, and
 *   a face without UVs is flat (128, 128, 128).
 * - Behind the model is a vertical gradient, one colour per row,
 *   interpolated in 8-bit RGB from the top colour to the bottom one.
 *
 * Arithmetic after projection is integer or IEEE double without contraction
 * (the module is built with -ffp-contract=off, /fp:precise), and no libm
 * function but floor and fabs is used, so the output is the same on every
 * target. */
#ifndef OP_RASTER_H
#define OP_RASTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "op_model.h"
#include "smode.h"

/* Flags of OpRasterOpts. */
#define OP_RASTER_BACKFACES 1u /* draw back faces too */
#define OP_RASTER_AFFINE 2u    /* affine texture mapping */

/* The gradient's default ends (design 6.5). */
#define OP_GRAD_TOP_RGB 0x87CEEBu
#define OP_GRAD_BOTTOM_RGB 0x0047ABu

/* Faces without UVs. */
#define OP_NO_UV_RGB 0x808080u

/* Texel coordinate of a pixel that sampled no texture. */
#define OP_RASTER_NO_TEXEL 0xFFFFu

/* The largest view side the rasterizer draws. */
#define OP_RASTER_MAX_SIDE 16384

typedef struct OpRasterOpts {
	unsigned flags;     /* OP_RASTER_* */
	int slot;           /* OP_SLOT_* shown; materials without it show Kd */
	uint32_t grad_top;  /* 0xRRGGBB */
	uint32_t grad_bottom;
} OpRasterOpts;

/* A function of the pixel centre: a * (x + 0.5) + (b * (y + 0.5) + c),
 * evaluated in that order (op_plane_at) by the rasterizer. */
typedef struct OpPlane {
	double a, b, c;
} OpPlane;

static inline double op_plane_at(const OpPlane* p, int x, int y)
{
	return p->a * ((double)x + 0.5) + (p->b * ((double)y + 0.5) + p->c);
}

/* A drawn triangle's setup.  u and v are in texel units of the model's
 * texture size (x = u * tex_w, y = (1 - v) * tex_h, before wrapping);
 * at a pixel, with rw = 1 / op_plane_at(inv_w), they are
 * op_plane_at(u_w) * rw and op_plane_at(v_w) * rw, the texel their floor,
 * wrapped. */
typedef struct OpRasterPlane {
	OpPlane inv_w, u_w, v_w;
	int16_t texture; /* sampled texture, -1 for a flat face */
	bool valid;      /* set up by the last render */
} OpRasterPlane;

typedef struct OpRaster {
	int w, h;          /* size of the last render; 0 x 0 before any */
	float* depth;      /* w * h, 1/w */
	uint32_t* item;    /* w * h, triangle index + 1 */
	uint16_t* texel;   /* w * h * 2: x, y */
	size_t pixel_cap;  /* pixels the three hold */
	uint32_t* grad;    /* h colours */
	int grad_h;
	uint32_t grad_top, grad_bottom;
	OpRasterPlane* planes; /* per triangle */
	uint32_t plane_cap;
	uint32_t plane_count; /* triangles of the last render */
	double* clip;     /* 4 per position: the vertices in clip space */
	uint32_t clip_cap;
} OpRaster;

void op_raster_init(OpRaster* r);
void op_raster_free(OpRaster* r);

/* The defaults: back faces culled, perspective mapping, Kd slot, the
 * design's gradient. */
void op_raster_default_opts(OpRasterOpts* o);

/* Render m through mvp (column-major, as OpenGL: clip = mvp * (x, y, z, 1),
 * element [col * 4 + row]) into out, whose width and height are the view's.
 * The depth, item and texel buffers are resized to the view.  A view with
 * no pixels renders nothing; Err_range for a side beyond
 * OP_RASTER_MAX_SIDE, Err_no_memory when the buffers cannot be had; the
 * picture is then untouched.  Triangles that cannot be placed (bad indices,
 * non-finite coordinates, no area) are skipped. */
Errcode op_raster_render(OpRaster* r, const OpModel* m, const float mvp[16],
						 const AniModeDirect* out, const OpRasterOpts* o);

/* The setup of triangle tri from the last render, NULL when it was not
 * drawn (culled, clipped away, skipped) or out of range. */
const OpRasterPlane* op_raster_plane(const OpRaster* r, uint32_t tri);

/* The gradient's colour on row y of a view h rows high. */
uint32_t op_raster_gradient(uint32_t top, uint32_t bottom, int y, int h);

#endif /* OP_RASTER_H */
