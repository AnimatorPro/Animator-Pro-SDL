/* op_camera.h - objpaint.poe: the 3D view's orbit camera (design 6.3, 6.4).
 *
 * Boomer's editor camera (~/dev/boomer/source/engine/camera3d.c), Z-up:
 * a target, a distance and two angles in degrees,
 *
 *   eye = target + distance * (cos el * cos az, cos el * sin az, sin el),
 *   up  = (0, 0, 1),
 *
 * azimuth 45, elevation 22.5 and a vertical field of view of 45 by default.
 * Elevation stays inside +-89, so the view direction is never parallel to up.
 *
 * Boomer's rates are per pixel of its 900-pixel-high window; here they are
 * scaled by k = 900 / h for a view h pixels high, so a drag across the view
 * moves the camera as much as a drag across Boomer's window does.
 *
 * - Orbit: azimuth -= dx * 0.5 k, elevation += dy * 0.5 k, clamped;
 *   incremental.
 * - Pan: target (and so the eye) = start + right * (-dx * s) + up * (dy * s),
 *   s = 2 distance tan(vfov / 2) / h, dx, dy from the drag's start: the point
 *   under the cursor at the target's depth stays under it (Boomer's
 *   distance * 0.001 is this for its window).
 * - Dolly: distance = start - dx * start * 0.01 k, X only, from the drag's
 *   start, clamped to 0.02 R .. 50 R (R the scene radius); the range is
 *   widened to take in the distance the drag started at, so a drag never
 *   jumps.
 *
 * Framing fits a sphere (op_camera_box_sphere) in both fields of view:
 * distance = max(r / sin(vfov / 2), r / sin(hfov / 2)), target = its centre,
 * the angles unchanged.  The distance is kept at least r + 0.02 R so what is
 * framed stays clear of the near plane.
 *
 * Near and far are fitted to the scene sphere (centre C, radius R) on every
 * projection: with d the depth of C along the view direction,
 * near = max(d - R, 0.01 R), far = max(d + R, 2 near).  The depth, not the
 * distance: after a pan C is off-axis and further away than it is deep.
 *
 * "Up Axis Y" is a model rotation, (x, y, z) -> (x, -z, y), applied before
 * the camera; the camera itself does not change.  Bounds handed to the
 * sphere functions are rotated the same way.
 *
 * The maths is in double, compiled without contraction (-ffp-contract=off,
 * /fp:precise); the angles go through sin, cos and atan of the C library. */
#ifndef OP_CAMERA_H
#define OP_CAMERA_H

#include <stdbool.h>
#include <stddef.h>

#include "op_math.h"

/* ObjNavBegin's nav. */
#define OBJ_NAV_ORBIT 0
#define OBJ_NAV_PAN 1
#define OBJ_NAV_DOLLY 2
#define OP_NAV_NONE (-1)

/* Defaults and constants (design 6.3, 6.4). */
#define OP_CAM_AZIMUTH 45.0
#define OP_CAM_ELEVATION 22.5
#define OP_CAM_VFOV 45.0
#define OP_CAM_MAX_ELEVATION 89.0
#define OP_CAM_ORBIT_DEG_PER_PIXEL 0.5
#define OP_CAM_DOLLY_PER_PIXEL 0.01 /* times the start distance */
#define OP_CAM_REF_VIEW_H 900       /* the view height Boomer's rates are for */
#define OP_CAM_MIN_DIST 0.02        /* times the scene radius */
#define OP_CAM_MAX_DIST 50.0
#define OP_CAM_NEAR_MIN 0.01 /* times the scene radius */
#define OP_CAM_FRAME_MARGIN 1.1

typedef struct OpSphere {
	double c[3];
	double r; /* > 0 */
} OpSphere;

typedef struct OpCamera {
	double target[3];
	double distance;           /* > 0 */
	double azimuth, elevation; /* degrees */
	double vfov;               /* degrees */
	bool placed;               /* framed, navigated or restored: not the default */
	/* a drag */
	int nav; /* OBJ_NAV_*, OP_NAV_NONE */
	int start_x, start_y, last_x, last_y;
	double start_target[3], start_distance;
	double scene_r; /* the scene radius the dolly is clamped by */
	int view_h;     /* the view's height in pixels, for the rates */
} OpCamera;

/* Defaults: target at the origin, distance 1, Boomer's angles, unplaced. */
void op_camera_init(OpCamera* c);

void op_camera_eye(const OpCamera* c, double eye[3]);

/* The view's axes: forward (eye to target), right, and up, unit length. */
void op_camera_basis(const OpCamera* c, double fwd[3], double right[3], double up[3]);

/* The sphere framing a box: centre the box's (rotated for up_y), radius
 * 0.5 * |diagonal| * 1.1.  Each side is first widened, about the centre, to
 * at least 1% of the longest (1 when the box is a point) and to 1e-5 of the
 * centre's largest coordinate, so a flat or empty box has a sphere too.
 * false for bounds that are not finite (or a box too large to measure). */
bool op_camera_box_sphere(OpVec3 bmin, OpVec3 bmax, bool up_y, OpSphere* s);

/* Fit s in a view w x h (1 x 1 if either is not positive), keeping the
 * angles; scene_r is the scene's radius.  A drag in progress carries on
 * from the framed camera.  false, and nothing changes, for a sphere or
 * radius that is not positive and finite. */
bool op_camera_frame(OpCamera* c, const OpSphere* s, double scene_r, int w, int h);

/* The drag: begin with the scene radius (for the dolly; the distance
 * stands in for one that is not positive and finite) and the view's height
 * in pixels (900 if not positive), drag to view or screen point x, y; end.  A drag with none begun does nothing; an unknown
 * nav begins nothing. */
void op_camera_nav_begin(OpCamera* c, int nav, int x, int y, double scene_r, int view_h);
void op_camera_nav_drag(OpCamera* c, int x, int y);
void op_camera_nav_end(OpCamera* c);

/* Near and far for scene. */
void op_camera_clip(const OpCamera* c, const OpSphere* scene, double* near_d, double* far_d);

/* The column-major model-view-projection op_raster_render takes, for a view
 * w x h (aspect 1 if either is not positive): OpenGL's perspective with the
 * camera's vertical field of view and the near and far of scene, the look-at
 * view, and the up_y model rotation. */
void op_camera_mvp(const OpCamera* c, const OpSphere* scene, bool up_y, int w, int h,
				   float mvp[16]);

/* The state words: "target=x,y,z dist=d az=a el=e" (%.17g), and setting one
 * word from its value.  op_camera_set_word returns 0 for a word it does not
 * know, 1 when it took it (the camera is then placed), -1 for a bad value
 * (nothing changes): a target or distance that is not finite, a distance
 * not above 0, angles not finite.  Elevation is clamped to +-89. */
int op_camera_state(const OpCamera* c, char* buf, int size);
int op_camera_set_word(OpCamera* c, const char* key, size_t klen, const char* val, size_t vlen);

#endif /* OP_CAMERA_H */
