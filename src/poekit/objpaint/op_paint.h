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
 * render's own model-view-projection, so the test holds for any camera. */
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
 * point in v->hit for the limit modes.  false, and v->hit invalid, when
 * the pixel itself is protected, outside the render, or there is no mask,
 * render or active texture. */
bool op_paint_stroke_begin(OpView* v, const OpModel* m, int x, int y, Bitmap* mask);

#endif /* OP_PAINT_H */
