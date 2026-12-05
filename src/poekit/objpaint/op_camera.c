/* op_camera.c - objpaint.poe: the 3D view's orbit camera (design 6.3, 6.4).
 *
 * Boomer's camera kept as target, distance and two angles; the eye and the
 * view's axes are derived from them whenever they are needed, so a pan
 * moves only the target and the eye follows.  See op_camera.h. */
#include "op_camera.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OP_PI 3.14159265358979323846

static double rad(double deg)
{
	return deg * (OP_PI / 180.0);
}

static double clamp_d(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static double clamp_elevation(double el)
{
	return clamp_d(el, -OP_CAM_MAX_ELEVATION, OP_CAM_MAX_ELEVATION);
}

static void normalize3(double v[3])
{
	double len = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);

	if (len > 0.0 && isfinite(len)) {
		v[0] /= len;
		v[1] /= len;
		v[2] /= len;
	}
}

void op_camera_init(OpCamera* c)
{
	memset(c, 0, sizeof(*c));
	c->distance = 1.0;
	c->azimuth = OP_CAM_AZIMUTH;
	c->elevation = OP_CAM_ELEVATION;
	c->vfov = OP_CAM_VFOV;
	c->nav = OP_NAV_NONE;
}

/* The unit vector from the target to the eye. */
static void offset_dir(const OpCamera* c, double d[3])
{
	double ce = cos(rad(c->elevation));

	d[0] = ce * cos(rad(c->azimuth));
	d[1] = ce * sin(rad(c->azimuth));
	d[2] = sin(rad(c->elevation));
}

void op_camera_eye(const OpCamera* c, double eye[3])
{
	double d[3];
	int i;

	offset_dir(c, d);
	for (i = 0; i < 3; i++) {
		eye[i] = c->target[i] + c->distance * d[i];
	}
}

void op_camera_basis(const OpCamera* c, double fwd[3], double right[3], double up[3])
{
	double d[3];

	offset_dir(c, d);
	fwd[0] = -d[0];
	fwd[1] = -d[1];
	fwd[2] = -d[2];
	/* right = fwd x (0, 0, 1), normalised: level, and taken from the
	 * azimuth alone so it is defined even straight up or down */
	right[0] = -sin(rad(c->azimuth));
	right[1] = cos(rad(c->azimuth));
	right[2] = 0.0;
	/* up = right x fwd */
	up[0] = right[1] * fwd[2] - right[2] * fwd[1];
	up[1] = right[2] * fwd[0] - right[0] * fwd[2];
	up[2] = right[0] * fwd[1] - right[1] * fwd[0];
	normalize3(up);
}

/*----------------------------------------------------------------------------
 * Framing
 *--------------------------------------------------------------------------*/

bool op_camera_box_sphere(OpVec3 bmin, OpVec3 bmax, bool up_y, OpSphere* s)
{
	double lo[3], hi[3], c[3], e[3], big = 0.0, scale = 0.0, floor_e, d2;
	int i;

	lo[0] = bmin.x;
	lo[1] = bmin.y;
	lo[2] = bmin.z;
	hi[0] = bmax.x;
	hi[1] = bmax.y;
	hi[2] = bmax.z;
	for (i = 0; i < 3; i++) {
		if (!isfinite(lo[i]) || !isfinite(hi[i])) {
			return false;
		}
		if (hi[i] < lo[i]) {
			double t = lo[i];

			lo[i] = hi[i];
			hi[i] = t;
		}
		c[i] = (lo[i] + hi[i]) * 0.5;
		e[i] = hi[i] - lo[i];
		if (e[i] > big) {
			big = e[i];
		}
		if (fabs(c[i]) > scale) {
			scale = fabs(c[i]);
		}
	}
	floor_e = big > 0.0 ? big * 0.01 : 1.0;
	if (scale * 1e-5 > floor_e) {
		floor_e = scale * 1e-5;
	}
	d2 = 0.0;
	for (i = 0; i < 3; i++) {
		if (e[i] < floor_e) {
			e[i] = floor_e;
		}
		d2 += e[i] * e[i];
	}
	s->r = 0.5 * sqrt(d2) * OP_CAM_FRAME_MARGIN;
	if (!(s->r > 0.0) || !isfinite(s->r)) {
		return false;
	}
	if (up_y) { /* (x, y, z) -> (x, -z, y) */
		s->c[0] = c[0];
		s->c[1] = -c[2];
		s->c[2] = c[1];
	} else {
		s->c[0] = c[0];
		s->c[1] = c[1];
		s->c[2] = c[2];
	}
	return true;
}

static bool sphere_ok(const OpSphere* s)
{
	return s != NULL && isfinite(s->c[0]) && isfinite(s->c[1]) && isfinite(s->c[2]) && s->r > 0.0 &&
		   isfinite(s->r);
}

/* Width over height, 1 for a view with no size. */
static double aspect_of(int w, int h)
{
	return (w > 0 && h > 0) ? (double)w / (double)h : 1.0;
}

bool op_camera_frame(OpCamera* c, const OpSphere* s, double scene_r, int w, int h)
{
	double half_v = rad(c->vfov) * 0.5;
	double half_h = atan(tan(half_v) * aspect_of(w, h));
	double fit_v, fit_h, dist;

	if (!sphere_ok(s) || !(scene_r > 0.0) || !isfinite(scene_r)) {
		return false;
	}
	fit_v = s->r / sin(half_v);
	fit_h = s->r / sin(half_h);
	dist = fit_v > fit_h ? fit_v : fit_h;
	/* what is framed stays clear of the near plane (at least 0.01 R) */
	if (dist < s->r + OP_CAM_MIN_DIST * scene_r) {
		dist = s->r + OP_CAM_MIN_DIST * scene_r;
	}
	if (!isfinite(dist)) {
		return false;
	}
	c->target[0] = s->c[0];
	c->target[1] = s->c[1];
	c->target[2] = s->c[2];
	c->distance = dist;
	c->placed = true;
	/* a drag in flight carries on from here rather than snapping back */
	memcpy(c->start_target, c->target, sizeof(c->target));
	c->start_distance = dist;
	c->start_x = c->last_x;
	c->start_y = c->last_y;
	return true;
}

/*----------------------------------------------------------------------------
 * Navigation
 *--------------------------------------------------------------------------*/

void op_camera_nav_begin(OpCamera* c, int nav, int x, int y, double scene_r, int view_h)
{
	if (nav != OBJ_NAV_ORBIT && nav != OBJ_NAV_PAN && nav != OBJ_NAV_DOLLY) {
		c->nav = OP_NAV_NONE;
		return;
	}
	c->nav = nav;
	c->start_x = c->last_x = x;
	c->start_y = c->last_y = y;
	memcpy(c->start_target, c->target, sizeof(c->target));
	c->start_distance = c->distance;
	/* with no scene to measure, the dolly's range is about where it starts */
	c->scene_r = (scene_r > 0.0 && isfinite(scene_r)) ? scene_r : c->distance;
	c->view_h = view_h > 0 ? view_h : OP_CAM_REF_VIEW_H;
}

/* Boomer's per-pixel rates are for its 900-pixel window; a view of h pixels
 * scales them by 900 / h, so a drag across the view turns, pans or dollies
 * as much as one across Boomer's. */
static double pixel_scale(const OpCamera* c)
{
	return (double)OP_CAM_REF_VIEW_H / (double)(c->view_h > 0 ? c->view_h : OP_CAM_REF_VIEW_H);
}

void op_camera_nav_drag(OpCamera* c, int x, int y)
{
	/* in double: a delta of two ints does not overflow */
	double dx = (double)x - (double)c->start_x;
	double dy = (double)y - (double)c->start_y;
	double deg = OP_CAM_ORBIT_DEG_PER_PIXEL * pixel_scale(c);

	switch (c->nav) {
		case OBJ_NAV_ORBIT: {
			double ix = (double)x - (double)c->last_x;
			double iy = (double)y - (double)c->last_y;
			double az = c->azimuth - ix * deg;

			/* fmod is exact: wrapping keeps a long spin's precision */
			az = fmod(az, 360.0);
			if (az > 180.0) {
				az -= 360.0;
			} else if (az <= -180.0) {
				az += 360.0;
			}
			c->azimuth = az;
			c->elevation = clamp_elevation(c->elevation + iy * deg);
			break;
		}
		case OBJ_NAV_PAN: {
			/* one pixel is the view's height at the target over its pixels,
			 * so the point under the cursor at the target's depth follows it */
			double f[3], r[3], u[3];
			double s = 2.0 * c->distance * tan(rad(c->vfov) * 0.5) / (double)c->view_h;
			int i;

			op_camera_basis(c, f, r, u);
			for (i = 0; i < 3; i++) {
				c->target[i] = c->start_target[i] + (r[i] * (-dx * s) + u[i] * (dy * s));
			}
			break;
		}
		case OBJ_NAV_DOLLY: {
			double start = c->start_distance;
			double lo = OP_CAM_MIN_DIST * c->scene_r, hi = OP_CAM_MAX_DIST * c->scene_r;
			double d = start - dx * (start * OP_CAM_DOLLY_PER_PIXEL * pixel_scale(c));

			/* the range takes in where the drag began, so it never jumps */
			if (start < lo) {
				lo = start;
			}
			if (start > hi) {
				hi = start;
			}
			c->distance = clamp_d(d, lo, hi);
			break;
		}
		default:
			return;
	}
	c->last_x = x;
	c->last_y = y;
	c->placed = true;
}

void op_camera_nav_end(OpCamera* c)
{
	c->nav = OP_NAV_NONE;
}

/*----------------------------------------------------------------------------
 * Projection
 *--------------------------------------------------------------------------*/

void op_camera_clip(const OpCamera* c, const OpSphere* scene, double* near_d, double* far_d)
{
	double eye[3], f[3], r[3], u[3], depth, sr = scene->r;
	int i;

	/* the planes are square to the view: what matters is the centre's
	 * depth along forward, not its distance, which is larger off-axis */
	op_camera_eye(c, eye);
	op_camera_basis(c, f, r, u);
	depth = 0.0;
	for (i = 0; i < 3; i++) {
		depth += (scene->c[i] - eye[i]) * f[i];
	}
	*near_d = depth - sr;
	if (*near_d < OP_CAM_NEAR_MIN * sr) {
		*near_d = OP_CAM_NEAR_MIN * sr;
	}
	*far_d = depth + sr;
	if (*far_d < *near_d * 2.0) {
		*far_d = *near_d * 2.0; /* the scene is behind the eye: any valid pair */
	}
}

/* a * b, 4 x 4 column-major */
static void mat_mul(const double a[16], const double b[16], double out[16])
{
	int col, row, k;

	for (col = 0; col < 4; col++) {
		for (row = 0; row < 4; row++) {
			double sum = 0.0;

			for (k = 0; k < 4; k++) {
				sum += a[k * 4 + row] * b[col * 4 + k];
			}
			out[col * 4 + row] = sum;
		}
	}
}

void op_camera_mvp(const OpCamera* c, const OpSphere* scene, bool up_y, int w, int h, float mvp[16])
{
	double eye[3], f[3], r[3], u[3], n, fa, t, proj[16], view[16], model[16], pv[16], out[16];
	int i;

	op_camera_eye(c, eye);
	op_camera_basis(c, f, r, u);
	op_camera_clip(c, scene, &n, &fa);

	memset(proj, 0, sizeof(proj));
	t = 1.0 / tan(rad(c->vfov) * 0.5);
	proj[0] = t / aspect_of(w, h);
	proj[5] = t;
	proj[10] = (fa + n) / (n - fa);
	proj[11] = -1.0;
	proj[14] = 2.0 * fa * n / (n - fa);

	/* rows: right, up, -forward; translated by -eye */
	memset(view, 0, sizeof(view));
	for (i = 0; i < 3; i++) {
		view[i * 4 + 0] = r[i];
		view[i * 4 + 1] = u[i];
		view[i * 4 + 2] = -f[i];
	}
	view[12] = -(r[0] * eye[0] + r[1] * eye[1] + r[2] * eye[2]);
	view[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
	view[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
	view[15] = 1.0;

	memset(model, 0, sizeof(model));
	if (up_y) { /* (x, y, z) -> (x, -z, y): y feeds z, z feeds -y */
		model[0] = 1.0;
		model[6] = 1.0;
		model[9] = -1.0;
	} else {
		model[0] = model[5] = model[10] = 1.0;
	}
	model[15] = 1.0;

	mat_mul(proj, view, pv);
	mat_mul(pv, model, out);
	for (i = 0; i < 16; i++) {
		mvp[i] = (float)out[i];
	}
}

/*----------------------------------------------------------------------------
 * State words
 *--------------------------------------------------------------------------*/

int op_camera_state(const OpCamera* c, char* buf, int size)
{
	return snprintf(buf, (size_t)(size > 0 ? size : 0),
					"target=%.17g,%.17g,%.17g dist=%.17g az=%.17g el=%.17g", c->target[0],
					c->target[1], c->target[2], c->distance, c->azimuth, c->elevation);
}

/* One finite number, all of s[0 .. n). */
static bool parse_double(const char* s, size_t n, double* out)
{
	char tmp[64];
	char* end;

	if (n == 0 || n >= sizeof(tmp)) {
		return false;
	}
	memcpy(tmp, s, n);
	tmp[n] = '\0';
	errno = 0;
	*out = strtod(tmp, &end);
	return end == tmp + n && isfinite(*out);
}

static bool key_is(const char* key, size_t klen, const char* name)
{
	return strlen(name) == klen && memcmp(key, name, klen) == 0;
}

int op_camera_set_word(OpCamera* c, const char* key, size_t klen, const char* val, size_t vlen)
{
	double v;

	if (key_is(key, klen, "target")) {
		double t[3];
		const char* p = val;
		const char* end = val + vlen;
		int i;

		for (i = 0; i < 3; i++) {
			const char* comma = memchr(p, ',', (size_t)(end - p));
			const char* stop = (i < 2) ? comma : end;

			if (stop == NULL || (i == 2 && comma != NULL) ||
				!parse_double(p, (size_t)(stop - p), &t[i])) {
				return -1;
			}
			p = stop + (i < 2 ? 1 : 0);
		}
		memcpy(c->target, t, sizeof(t));
	} else if (key_is(key, klen, "dist")) {
		if (!parse_double(val, vlen, &v) || !(v > 0.0)) {
			return -1;
		}
		c->distance = v;
	} else if (key_is(key, klen, "az")) {
		if (!parse_double(val, vlen, &v)) {
			return -1;
		}
		c->azimuth = v;
	} else if (key_is(key, klen, "el")) {
		if (!parse_double(val, vlen, &v)) {
			return -1;
		}
		c->elevation = clamp_elevation(v);
	} else {
		return 0;
	}
	c->placed = true;
	return 1;
}
