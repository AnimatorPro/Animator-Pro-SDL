/* op_paint.h - objpaint.poe: 3D painting, the module's side (design
 * 4.12.3, 7.3).
 *
 * A stroke in the 3D view paints on an index image: the view as palette
 * indices of the active texture.  It is made from the last render's item
 * and texel buffers and the shadow copies, with no re-rasterization:
 *
 * | Pixel shows                               | Index image holds            |
 * |-------------------------------------------|------------------------------|
 * | a triangle that sampled the active texture | that texel's index           |
 * | a triangle that sampled another texture    | to_active[] of its texel     |
 * | a flat triangle (no texture, no UVs)       | the active palette's closest |
 * |                                            | index to its colour          |
 * | background within OP_INDEX_EDGE pixels     | the nearest model pixel's    |
 * | (Euclidean) of a model pixel               | index                        |
 * | other background                           | fill                         |
 *
 * Closest is the least squared RGB distance, the lowest index on a tie.
 * Among model pixels at the same distance the nearest is the one on the
 * nearest row (the pixel's own row first, then above before below), then
 * left before right.
 *
 * The paint mask of a stroke (bit set = protected) is built by
 * op_paint_stroke_begin in one pass over the item buffer.  A pixel is
 * protected when it shows the background, a triangle without UVs, a
 * triangle whose texture is not the active one, a back face (drawn with
 * culling off) unless paint_backfaces is on, or a face seen at a glancing
 * angle: the angle between the triangle's normal and the view ray through
 * the pixel centre above the cutoff (OP_GLANCING_CUTOFF degrees by default;
 * 90 turns the test off).  The view ray and the hit point come from the
 * render's own model-view-projection, so the test holds for any camera.
 *
 * With a pen-down on a paintable pixel, the limit mode (design 7.3)
 * protects more.  T0 is that pixel's triangle, n0 its unit normal and p0
 * the hit point; a pixel on triangle T at point p stays open when T is T0,
 * or:
 *
 * | Mode     | Test                                                     |
 * |----------|----------------------------------------------------------|
 * | Off      | (none)                                                   |
 * | Part     | T.part == T0.part                                        |
 * | Material | T.material == T0.material                                |
 * | Island   | T.island == T0.island                                    |
 * | Cone     | T.normal . n0 >= cos(limit_angle)                        |
 * | Plane    | |(p - p0) . n0| <= limit_distance % of the box diagonal  |
 *
 * p is where the view ray through the pixel centre meets T's plane.  With
 * connected only (on, or the default for the cone and the plane), a pixel
 * also needs its triangle reached by a flood from T0 across shared edges
 * (positions, not UVs) through triangles that show at least one pixel open
 * by every test above; an edge joins every triangle that uses it, three or
 * more on a non-manifold edge.
 *
 * The bake (design 7.4, 7.5) moves a stroke's changed indices into the
 * active texture.  For each pixel where after differs from before, which
 * the stroke's paint mask leaves open and which shows a triangle T of the
 * active texture:
 *
 * - its footprint is the quad of the UVs at the pixel's four corners, from
 *   T's perspective-correct plane equations, in texel space before
 *   wrapping (x = u * w, y = (1 - v) * h, as the rasterizer);
 * - after's index goes to every texel whose centre is inside that quad
 *   (edges included) and which is open to T: its centre is inside T's UV
 *   triangle, or the texel is T's UV island's in the island map, or no
 *   triangle covers it and its centre is within the seam padding of T's UV
 *   triangle.  Another island's texel is written only when its centre is
 *   inside T (overlapping UVs);
 * - where the pixel spans more than a texel along one of its midlines (the
 *   texels thin on the screen, as a long box's side seen end on), also to
 *   every texel that midline passes through which is open to T: few texel
 *   centres fall inside any one such pixel, and the centres alone would
 *   leave every other row of a stroke's edge unpainted;
 * - and always to the texel the pixel sampled (the render's texel buffer),
 *   so every painted pixel shows its new index after the re-render.
 *
 * Texel coordinates wrap as the rasterizer's do.  A footprint whose corners
 * cannot be placed (one at or behind the eye, or beyond 2^40 texels), or
 * whose box holds more than OP_BAKE_MAX_TILES textures' worth of texels,
 * writes the sampled texel only.  Pixels are taken row by row, left to
 * right; where two write one texel, the later one stays. */
#ifndef OP_PAINT_H
#define OP_PAINT_H

#include <stdbool.h>
#include <stdint.h>

#include "op_model.h"
#include "op_view.h"
#include "smode.h"

/* Background this close to the model (pixels) takes its edge's index. */
#define OP_INDEX_EDGE 4

/* Rebuild every texture's to_active[]: for each of its 256 entries, the
 * closest entry of the active texture's palette (the active texture's own
 * is the identity).  Nothing with no active texture. */
void op_paint_rebuild_to_active(OpModel* m, int active);

/* The index image of the 3D view's last render into target, which is the
 * view's size (pixels beyond the render are fill).  All fill with no render
 * or no active texture. */
void op_paint_render_index(const OpView* v, const OpModel* m, Rcel* target, Pixel fill);

/* A pen-down at x, y of the 3D view: set the bits of mask (cleared by the
 * caller, the view's size; bits beyond the render are set) where the
 * stroke may not paint.  Remembers the pixel's triangle, normal and hit
 * point in v->hit for the limit modes, and the mask in v->stroke_mask for
 * the bake.  false, and v->hit invalid, when
 * the pixel itself is protected, outside the render, or there is no mask,
 * render or active texture, or memory runs out.  Builds m's edge table
 * (op_model_build_edges) the first time a stroke floods. */
bool op_paint_stroke_begin(OpView* v, OpModel* m, int x, int y, Bitmap* mask);

/* The brush ring's set (design 7.2a): of a brush bw x bh (bytes, rows bw
 * apart, non-zero = on) stamped with its centre (cx, cy) at pixel (x, y) of
 * the 3D view's last render, the pixels a stroke begun at (x, y) would
 * paint: set[i] = 1 where brush[i] is on and the stroke's paint mask
 * leaves the pixel open, by every test above, the limit mode with (x, y)
 * the pen-down.  Connected only floods through the triangles open inside
 * the brush's box, not the whole view.  All zero when such a stroke would
 * be refused, with no render or active texture, or out of memory.  Builds
 * m's edge table as a stroke does.  Returns the pixels set. */
int op_paint_brush_set(const OpView* v, OpModel* m, int x, int y, const uint8_t* brush, int bw,
					   int bh, int cx, int cy, uint8_t* set);

/* A footprint box beyond this many textures' worth of texels writes only
 * the sampled texel (it bounds the work for absurd UVs). */
#define OP_BAKE_MAX_TILES 16

/* stroke_bake (smode.h): bake the stroke whose paint mask
 * op_paint_stroke_begin last set.  before and after are the view's index
 * image at the stroke's start and now, compared inside rect (view
 * coordinates); texture is the active texture's frame (the real pencel,
 * the texture's size), written with the raster calls, and the shadow copy
 * is written in the same loop.  With SMODE_BAKE_USE_MASK a texel whose bit
 * is set in user_mask (texture coordinates) is skipped; with
 * SMODE_BAKE_MAKE_MASK each texel written sets its bit, as Animator's own
 * render_dot does.  Returns the writes that changed a texel; 0 with no
 * stroke, render, active texture or shadow copy, or a texture of another
 * size. */
int op_paint_stroke_bake(OpView* v, OpModel* m, Rcel* before, Rcel* after, const Rectangle* rect,
						 Rcel* texture, Bitmap* user_mask, unsigned flags);

/* pick_index (smode.h): the index the 3D view's index image holds at
 * pixel x, y of the last render, for a pixel of the model: the texel's
 * index for the active texture, to_active[] of it for another texture, the
 * active palette's closest to a flat face's colour.  -1 on the background,
 * outside the render, or with no render or active texture. */
int op_paint_pick_index(const OpView* v, const OpModel* m, int x, int y);

/* pixels_per_texel (smode.h), for "Texel-Size Brush" (design 7.2): with
 * v->texel_brush on, the screen pixels per texel at pixel x, y of the last
 * render, 1 / sqrt of the area in texels of the pixel's footprint (the
 * quad the bake uses).  0 with the option off, on the background, on a
 * face that did not sample the active texture, or when the footprint
 * cannot be placed. */
double op_paint_pixels_per_texel(const OpView* v, const OpModel* m, int x, int y);

#endif /* OP_PAINT_H */
