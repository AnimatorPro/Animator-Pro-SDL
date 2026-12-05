/* test_camera.c - the 3D view's orbit camera (op_camera.c): Boomer's
 * spherical eye, orbit, pan and dolly drags, framing, the near and far
 * planes fitted to the scene, the Y-up model rotation and the camera's part
 * of the state string.  Values come from libm's sin and cos, so they are
 * compared with tolerances. */
#include "minunit.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "op_camera.h"
#include "op_view.h"

int test_camera_run(void);

#define PI 3.14159265358979323846
#define RAD(d) ((d) * PI / 180.0)
#define TOL 1e-9

static OpCamera cam;

static void camera_setup(void)
{
	op_camera_init(&cam);
}

static void camera_teardown(void)
{
}

static bool near_eq(double a, double b, double tol)
{
	return fabs(a - b) <= tol * (1.0 + fabs(b));
}

/* clip = mvp * (x, y, z, 1), column-major */
static void xform(const float mvp[16], double x, double y, double z, double clip[4])
{
	int r;

	for (r = 0; r < 4; r++) {
		clip[r] = (double)mvp[r] * x + (double)mvp[4 + r] * y + (double)mvp[8 + r] * z +
				  (double)mvp[12 + r];
	}
}

static OpSphere sphere(double x, double y, double z, double r)
{
	OpSphere s;

	s.c[0] = x;
	s.c[1] = y;
	s.c[2] = z;
	s.r = r;
	return s;
}

static void place(double tx, double ty, double tz, double dist, double az, double el)
{
	cam.target[0] = tx;
	cam.target[1] = ty;
	cam.target[2] = tz;
	cam.distance = dist;
	cam.azimuth = az;
	cam.elevation = el;
}

MU_TEST(camera_eye_position_matches_boomer_spherical_formula)
{
	double eye[3], f[3], rt[3], up[3], clip[4];
	float mvp[16];
	OpSphere scene = sphere(1, 2, 3, 2);
	int el;

	/* Boomer's defaults */
	mu_check(cam.azimuth == 45.0);
	mu_check(cam.elevation == 22.5);
	mu_check(cam.vfov == 45.0);
	mu_check(!cam.placed);
	mu_assert_int_eq(OP_NAV_NONE, cam.nav);

	place(1, 2, 3, 10, 30, 60);
	op_camera_eye(&cam, eye);
	mu_check(near_eq(eye[0], 1 + 10 * cos(RAD(60)) * cos(RAD(30)), TOL));
	mu_check(near_eq(eye[1], 2 + 10 * cos(RAD(60)) * sin(RAD(30)), TOL));
	mu_check(near_eq(eye[2], 3 + 10 * sin(RAD(60)), TOL));

	/* the target is the middle of the view, and up (Z) is up on the screen */
	op_camera_mvp(&cam, &scene, false, 64, 48, mvp);
	xform(mvp, 1, 2, 3, clip);
	mu_check(clip[3] > 0);
	mu_check(fabs(clip[0] / clip[3]) < 1e-5 && fabs(clip[1] / clip[3]) < 1e-5);
	xform(mvp, 1, 2, 3.5, clip);
	mu_check(clip[1] / clip[3] > 0.01);

	/* at the poles the axes stay orthonormal and finite */
	for (el = -89; el <= 89; el += 178) {
		place(0, 0, 0, 5, 123, (double)el);
		op_camera_basis(&cam, f, rt, up);
		mu_check(near_eq(f[0] * f[0] + f[1] * f[1] + f[2] * f[2], 1, 1e-12));
		mu_check(near_eq(rt[0] * rt[0] + rt[1] * rt[1] + rt[2] * rt[2], 1, 1e-12));
		mu_check(near_eq(up[0] * up[0] + up[1] * up[1] + up[2] * up[2], 1, 1e-12));
		mu_check(fabs(f[0] * rt[0] + f[1] * rt[1] + f[2] * rt[2]) < 1e-12);
		mu_check(fabs(up[0] * rt[0] + up[1] * rt[1] + up[2] * rt[2]) < 1e-12);
		mu_check(fabs(rt[2]) < 1e-12); /* right stays level */
		mu_check(up[2] > 0);
		op_camera_mvp(&cam, &scene, false, 64, 48, mvp);
		mu_check(isfinite(mvp[0]) && isfinite(mvp[5]) && isfinite(mvp[10]) && isfinite(mvp[14]));
	}
}

MU_TEST(camera_orbit_half_degree_per_pixel_and_elevation_clamps_at_89)
{
	/* no drag begun: nothing */
	op_camera_nav_drag(&cam, 50, 50);
	mu_check(cam.azimuth == 45.0 && cam.elevation == 22.5);

	op_camera_nav_begin(&cam, OBJ_NAV_ORBIT, 100, 100, 1.0, OP_CAM_REF_VIEW_H);
	mu_assert_int_eq(OBJ_NAV_ORBIT, cam.nav);
	op_camera_nav_drag(&cam, 110, 100);
	mu_check(near_eq(cam.azimuth, 40.0, TOL));
	mu_check(near_eq(cam.elevation, 22.5, TOL));
	op_camera_nav_drag(&cam, 110, 120);
	mu_check(near_eq(cam.azimuth, 40.0, TOL));
	mu_check(near_eq(cam.elevation, 32.5, TOL));
	/* incremental: the same point again moves nothing */
	op_camera_nav_drag(&cam, 110, 120);
	mu_check(near_eq(cam.elevation, 32.5, TOL));
	/* clamped at +89, and coming back starts from the clamp */
	op_camera_nav_drag(&cam, 110, 1000);
	mu_check(cam.elevation == 89.0);
	op_camera_nav_drag(&cam, 110, 990);
	mu_check(near_eq(cam.elevation, 84.0, TOL));
	op_camera_nav_drag(&cam, 110, -5000);
	mu_check(cam.elevation == -89.0);
	/* orbit leaves target and distance alone */
	mu_check(cam.target[0] == 0 && cam.target[1] == 0 && cam.target[2] == 0);
	mu_check(cam.distance == 1.0);
	mu_check(cam.placed);
	/* a long spin keeps azimuth bounded */
	op_camera_nav_drag(&cam, 110 - 7200 * 2, -5000);
	mu_check(fabs(cam.azimuth) <= 360.0);
	mu_check(near_eq(fmod(cam.azimuth + 720.0, 360.0), 40.0, 1e-9));
	op_camera_nav_end(&cam);
	mu_assert_int_eq(OP_NAV_NONE, cam.nav);
	op_camera_nav_drag(&cam, 0, 0);
	mu_check(cam.elevation == -89.0);

	/* an unknown nav begins nothing */
	op_camera_nav_begin(&cam, 7, 0, 0, 1.0, OP_CAM_REF_VIEW_H);
	mu_assert_int_eq(OP_NAV_NONE, cam.nav);
}

MU_TEST(camera_rates_scale_with_the_view_height)
{
	/* a view a fifth of Boomer's 900 turns five times as far per pixel */
	op_camera_nav_begin(&cam, OBJ_NAV_ORBIT, 0, 0, 1.0, 180);
	op_camera_nav_drag(&cam, 2, 2);
	mu_check(near_eq(cam.azimuth, 40.0, TOL));
	mu_check(near_eq(cam.elevation, 27.5, TOL));
	op_camera_nav_end(&cam);

	place(0, 0, 0, 100, 45, 22.5);
	op_camera_nav_begin(&cam, OBJ_NAV_DOLLY, 0, 0, 10.0, 180);
	op_camera_nav_drag(&cam, 2, 0);
	mu_check(near_eq(cam.distance, 90.0, TOL));
	op_camera_nav_end(&cam);

	/* no height: Boomer's rates */
	place(0, 0, 0, 100, 45, 22.5);
	op_camera_nav_begin(&cam, OBJ_NAV_ORBIT, 0, 0, 1.0, 0);
	op_camera_nav_drag(&cam, 10, 0);
	mu_check(near_eq(cam.azimuth, 40.0, TOL));
	op_camera_nav_end(&cam);
}

/* Screen x, y of a world point in a w x h view. */
static void screen_of(const float mvp[16], const double p[3], int w, int h, double* sx, double* sy)
{
	double c[4];

	xform(mvp, p[0], p[1], p[2], c);
	*sx = (c[0] / c[3] + 1.0) * 0.5 * w;
	*sy = (1.0 - c[1] / c[3]) * 0.5 * h;
}

MU_TEST(camera_pan_keeps_the_point_under_the_cursor)
{
	OpSphere scene = sphere(0, 0, 0, 1);
	double p[3], x0, y0, x1, y1;
	float mvp[16];
	int w = 320, h = 170;

	place(0.3, -0.2, 0.1, 7, 30, 15);
	memcpy(p, cam.target, sizeof(p));
	op_camera_mvp(&cam, &scene, false, w, h, mvp);
	screen_of(mvp, p, w, h, &x0, &y0);
	op_camera_nav_begin(&cam, OBJ_NAV_PAN, 100, 100, 1.0, h);
	op_camera_nav_drag(&cam, 117, 91);
	op_camera_mvp(&cam, &scene, false, w, h, mvp);
	screen_of(mvp, p, w, h, &x1, &y1);
	mu_check(near_eq(x1 - x0, 17.0, 1e-4));
	mu_check(near_eq(y1 - y0, -9.0, 1e-4));
	op_camera_nav_end(&cam);
}

MU_TEST(camera_pan_scales_with_distance_and_is_measured_from_drag_start)
{
	double f[3], rt[3], up[3], eye0[3], eye[3];
	/* a pixel is the view's height at the target over its pixels */
	double s = 2.0 * 100.0 * tan(RAD(22.5)) / 200.0;
	int i;

	place(1, 2, 3, 100, 45, 22.5);
	op_camera_basis(&cam, f, rt, up);
	op_camera_eye(&cam, eye0);
	op_camera_nav_begin(&cam, OBJ_NAV_PAN, 10, 10, 1.0, 200);
	op_camera_nav_drag(&cam, 20, 10); /* dx 10: right * -10 s */
	for (i = 0; i < 3; i++) {
		mu_check(near_eq(cam.target[i], (i + 1) - rt[i] * 10 * s, TOL));
	}
	/* from the start, not incremental */
	op_camera_nav_drag(&cam, 20, 10);
	for (i = 0; i < 3; i++) {
		mu_check(near_eq(cam.target[i], (i + 1) - rt[i] * 10 * s, TOL));
	}
	op_camera_nav_drag(&cam, 10, 30); /* dy 20: up * 20 s */
	for (i = 0; i < 3; i++) {
		mu_check(near_eq(cam.target[i], (i + 1) + up[i] * 20 * s, TOL));
	}
	/* the eye moves with the target; angles and distance stay */
	op_camera_eye(&cam, eye);
	for (i = 0; i < 3; i++) {
		mu_check(near_eq(eye[i] - eye0[i], up[i] * 20 * s, 1e-9));
	}
	mu_check(cam.azimuth == 45.0 && cam.elevation == 22.5 && cam.distance == 100.0);
	op_camera_nav_end(&cam);

	/* twice the distance, twice the step */
	place(0, 0, 0, 200, 45, 22.5);
	op_camera_nav_begin(&cam, OBJ_NAV_PAN, 0, 0, 1.0, 200);
	op_camera_nav_drag(&cam, 10, 0);
	for (i = 0; i < 3; i++) {
		mu_check(near_eq(cam.target[i], -rt[i] * 20 * s, TOL));
	}
	op_camera_nav_end(&cam);
}

MU_TEST(camera_dolly_one_percent_of_start_distance_per_pixel_and_clamps)
{
	place(0, 0, 0, 100, 45, 22.5);
	op_camera_nav_begin(&cam, OBJ_NAV_DOLLY, 0, 0, 10.0, OP_CAM_REF_VIEW_H);
	op_camera_nav_drag(&cam, 10, 0);
	mu_check(near_eq(cam.distance, 90.0, TOL));
	op_camera_nav_drag(&cam, 10, 77); /* Y is ignored, and from the start */
	mu_check(near_eq(cam.distance, 90.0, TOL));
	op_camera_nav_drag(&cam, -20, 0);
	mu_check(near_eq(cam.distance, 120.0, TOL));
	op_camera_nav_drag(&cam, 1000, 0); /* 0.02 R */
	mu_check(near_eq(cam.distance, 0.2, TOL));
	op_camera_nav_drag(&cam, -100000, 0); /* 50 R */
	mu_check(near_eq(cam.distance, 500.0, TOL));
	op_camera_nav_drag(&cam, 2147483647, 0);
	mu_check(near_eq(cam.distance, 0.2, TOL));
	op_camera_nav_drag(&cam, -2147483647 - 1, 0);
	mu_check(near_eq(cam.distance, 500.0, TOL));
	mu_check(cam.azimuth == 45.0 && cam.elevation == 22.5);
	op_camera_nav_end(&cam);

	/* a camera already beyond the range does not jump when a dolly begins */
	place(0, 0, 0, 1000, 45, 22.5);
	op_camera_nav_begin(&cam, OBJ_NAV_DOLLY, 0, 0, 10.0, OP_CAM_REF_VIEW_H);
	op_camera_nav_drag(&cam, 0, 0);
	mu_check(cam.distance == 1000.0);
	op_camera_nav_drag(&cam, 10, 0);
	mu_check(near_eq(cam.distance, 900.0, TOL));
	op_camera_nav_end(&cam);

	/* no scene radius to speak of: the distance stays positive */
	op_camera_nav_begin(&cam, OBJ_NAV_DOLLY, 0, 0, 0.0, OP_CAM_REF_VIEW_H);
	op_camera_nav_drag(&cam, 1000, 0);
	mu_check(cam.distance > 0 && isfinite(cam.distance));
	op_camera_nav_end(&cam);
}

/* Every corner of the box is inside the view and in front of the near
 * plane. */
static bool box_in_view(OpVec3 lo, OpVec3 hi, const OpSphere* scene, int w, int h)
{
	float mvp[16];
	int k;

	op_camera_mvp(&cam, scene, false, w, h, mvp);
	for (k = 0; k < 8; k++) {
		double clip[4];

		xform(mvp, (k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z, clip);
		if (!(clip[3] > 0 && fabs(clip[0]) <= clip[3] && fabs(clip[1]) <= clip[3] &&
			  clip[2] >= -clip[3] && clip[2] <= clip[3])) {
			return false;
		}
	}
	return true;
}

MU_TEST(camera_frame_fits_bounding_sphere_in_both_fovs_and_keeps_orientation)
{
	OpVec3 lo = op_v3(-1, -2, -3), hi = op_v3(3, 2, 1);
	OpSphere s;
	double r = 0.5 * sqrt(48.0) * 1.1;
	double hfov;

	mu_check(op_camera_box_sphere(lo, hi, false, &s));
	mu_check(near_eq(s.c[0], 1, TOL) && near_eq(s.c[1], 0, TOL) && fabs(s.c[2] + 1) < TOL);
	mu_check(near_eq(s.r, r, 1e-7));

	place(9, 9, 9, 3, 30, -40);
	/* a wide view: the vertical angle decides */
	mu_check(op_camera_frame(&cam, &s, s.r, 200, 100));
	mu_check(near_eq(cam.distance, s.r / sin(RAD(22.5)), 1e-12));
	mu_check(near_eq(cam.target[0], 1, TOL) && fabs(cam.target[1]) < TOL &&
			 fabs(cam.target[2] + 1) < TOL);
	mu_check(cam.azimuth == 30.0 && cam.elevation == -40.0);
	mu_check(cam.placed);
	mu_check(box_in_view(lo, hi, &s, 200, 100));

	/* a tall view: the horizontal angle decides */
	hfov = 2.0 * atan(tan(RAD(22.5)) * 0.5);
	mu_check(op_camera_frame(&cam, &s, s.r, 100, 200));
	mu_check(near_eq(cam.distance, s.r / sin(hfov / 2.0), 1e-12));
	mu_check(cam.distance > s.r / sin(RAD(22.5)));
	mu_check(box_in_view(lo, hi, &s, 100, 200));

	/* no size: square */
	mu_check(op_camera_frame(&cam, &s, s.r, 0, 0));
	mu_check(near_eq(cam.distance, s.r / sin(RAD(22.5)), 1e-12));

	/* a drag in progress carries on from the framed camera */
	place(0, 0, 0, 50, 30, 10);
	op_camera_nav_begin(&cam, OBJ_NAV_DOLLY, 0, 0, s.r, OP_CAM_REF_VIEW_H);
	op_camera_nav_drag(&cam, 10, 0);
	mu_check(op_camera_frame(&cam, &s, s.r, 100, 100));
	op_camera_nav_drag(&cam, 10, 0);
	mu_check(near_eq(cam.distance, s.r / sin(RAD(22.5)), 1e-12));
	op_camera_nav_end(&cam);

	/* a small part of a big scene stays clear of the near plane */
	{
		OpVec3 plo = op_v3(0, 0, 0), phi = op_v3(0.001f, 0.001f, 0.001f);
		OpSphere part, scene = sphere(0, 0, 0, 1000);

		mu_check(op_camera_box_sphere(plo, phi, false, &part));
		mu_check(op_camera_frame(&cam, &part, scene.r, 64, 48));
		mu_check(cam.distance >= part.r + 0.02 * scene.r);
		mu_check(box_in_view(plo, phi, &scene, 64, 48));
	}
}

MU_TEST(camera_frame_of_a_flat_part_does_not_divide_by_zero)
{
	OpSphere s;
	OpVec3 big = op_v3(1e30f, 1e30f, 1e30f);
	OpCamera before;

	/* flat in Z: the thin side is widened to 1% of the longest */
	mu_check(op_camera_box_sphere(op_v3(0, 0, 5), op_v3(2, 4, 5), false, &s));
	mu_check(near_eq(s.r, 0.5 * sqrt(4.0 + 16.0 + 0.04 * 0.04) * 1.1, 1e-6));
	mu_check(near_eq(s.c[2], 5.0, TOL));
	mu_check(op_camera_frame(&cam, &s, s.r, 64, 48));
	mu_check(isfinite(cam.distance) && cam.distance > 0);

	/* a single point, and the empty model's zero box */
	mu_check(op_camera_box_sphere(op_v3(3, 3, 3), op_v3(3, 3, 3), false, &s));
	mu_check(s.r > 0 && isfinite(s.r));
	mu_check(op_camera_frame(&cam, &s, s.r, 64, 48));
	mu_check(isfinite(cam.distance) && cam.distance > 0);
	mu_check(near_eq(cam.target[0], 3, TOL));
	mu_check(op_camera_box_sphere(op_v3(0, 0, 0), op_v3(0, 0, 0), false, &s));
	mu_check(near_eq(s.r, 0.5 * sqrt(3.0) * 1.1, 1e-9));

	/* a point far from the origin is widened past float resolution */
	mu_check(op_camera_box_sphere(op_v3(1e6f, 0, 0), op_v3(1e6f, 0, 0), false, &s));
	mu_check(s.r >= 1e6 * 1e-5 * 0.5);

	/* bounds that are not finite, or too big to measure: refused */
	mu_check(!op_camera_box_sphere(op_v3(NAN, 0, 0), op_v3(1, 1, 1), false, &s));
	mu_check(!op_camera_box_sphere(op_v3(0, 0, 0), op_v3(INFINITY, 1, 1), false, &s));
	mu_check(op_camera_box_sphere(op_v3(-1e30f, -1e30f, -1e30f), big, false, &s));
	mu_check(isfinite(s.r));

	/* a bad sphere changes nothing */
	before = cam;
	s = sphere(0, 0, 0, 0);
	mu_check(!op_camera_frame(&cam, &s, 1, 64, 48));
	s = sphere(NAN, 0, 0, 1);
	mu_check(!op_camera_frame(&cam, &s, 1, 64, 48));
	s = sphere(0, 0, 0, 1);
	mu_check(!op_camera_frame(&cam, &s, -1, 64, 48));
	mu_check(memcmp(&before, &cam, sizeof(cam)) == 0);
}

MU_TEST(camera_near_far_follow_the_scene_sphere)
{
	OpSphere scene = sphere(1, 2, 3, 10);
	double n, f, clip[4], eye[3], fw[3], rt[3], up[3];
	float mvp[16];

	place(1, 2, 3, 30, 10, 20);
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(near_eq(n, 20, 1e-9));
	mu_check(near_eq(f, 40, 1e-9));

	/* inside the sphere: near is 1% of the radius */
	cam.distance = 5;
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(near_eq(n, 0.1, 1e-9));
	mu_check(near_eq(f, 15, 1e-9));

	/* panned off centre: the centre's depth along the view counts, not its
	 * distance (which would put near in front of the scene's nearest point) */
	place(1, 2, 3 + 10, 30, 0, 0); /* eye at (31, 2, 13) looking along -x */
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(near_eq(n, 20, 1e-9));
	mu_check(near_eq(f, 40, 1e-9));
	place(1, 2 + 25, 3, 30, 0, 0); /* far off to the side */
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(near_eq(n, 20, 1e-9));
	mu_check(near_eq(f, 40, 1e-9));

	/* the scene behind the eye: still a valid pair */
	place(1 - 50, 2, 3, 30, 0, 0); /* eye at (-19, 2, 3) looking along -x */
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(n > 0 && f > n);

	/* and the projection uses them: points at near and far along the view
	 * axis land on z/w = -1 and +1 */
	place(1, 2, 3, 30, 10, 20);
	op_camera_eye(&cam, eye);
	op_camera_basis(&cam, fw, rt, up);
	op_camera_mvp(&cam, &scene, false, 64, 48, mvp);
	xform(mvp, eye[0] + fw[0] * 20, eye[1] + fw[1] * 20, eye[2] + fw[2] * 20, clip);
	mu_check(fabs(clip[2] / clip[3] + 1.0) < 1e-4);
	xform(mvp, eye[0] + fw[0] * 40, eye[1] + fw[1] * 40, eye[2] + fw[2] * 40, clip);
	mu_check(fabs(clip[2] / clip[3] - 1.0) < 1e-4);

	/* extreme zoom: still near > 0 and far > near */
	cam.distance = 1e-6;
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(n > 0 && f > n);
	cam.distance = 1e9;
	op_camera_clip(&cam, &scene, &n, &f);
	mu_check(n > 0 && f > n);
	op_camera_mvp(&cam, &scene, false, 64, 48, mvp);
	xform(mvp, 1, 2, 3, clip);
	mu_check(clip[3] > 0 && fabs(clip[2]) <= clip[3]);
}

MU_TEST(up_axis_y_rotates_the_model_not_the_camera)
{
	OpView v;
	OpSphere a, b, scene = sphere(0.5, -1, 2, 4);
	OpCamera before;
	float m0[16], m1[16];
	static const double pts[3][3] = {{0, 1, 0}, {1, 2, 3}, {-2, 0.5, -1}};
	int i, k;

	op_view_init(&v);
	mu_check(op_view_get_option(&v, OBJ_OPT_UP_Y) == 0.0);
	place(0.5, -1, 2, 12, 70, 15);
	v.camera = cam;
	before = v.camera;
	mu_assert_int_eq(Success, op_view_set_option(&v, OBJ_OPT_UP_Y, 1.0));
	mu_check(op_view_get_option(&v, OBJ_OPT_UP_Y) == 1.0);
	mu_check(memcmp(&before, &v.camera, sizeof(before)) == 0);

	/* the model goes (x, y, z) -> (x, -z, y) before the camera */
	op_camera_mvp(&cam, &scene, true, 64, 48, m1);
	op_camera_mvp(&cam, &scene, false, 64, 48, m0);
	for (i = 0; i < 3; i++) {
		double c0[4], c1[4];

		xform(m1, pts[i][0], pts[i][1], pts[i][2], c1);
		xform(m0, pts[i][0], -pts[i][2], pts[i][1], c0);
		for (k = 0; k < 4; k++) {
			mu_check(fabs(c0[k] - c1[k]) < 1e-5 * (1 + fabs(c0[k])));
		}
	}
	/* a Y-up model's top (its +Y) faces the Z-up camera's up */
	{
		double c[4];

		place(0, 0, 0, 10, 45, 0);
		scene = sphere(0, 0, 0, 1);
		op_camera_mvp(&cam, &scene, true, 64, 48, m1);
		xform(m1, 0, 1, 0, c);
		mu_check(c[1] / c[3] > 0.01);
	}

	/* bounds turn with the model */
	mu_check(op_camera_box_sphere(op_v3(0, 1, 2), op_v3(2, 3, 6), false, &a));
	mu_check(op_camera_box_sphere(op_v3(0, 1, 2), op_v3(2, 3, 6), true, &b));
	mu_check(near_eq(b.c[0], a.c[0], TOL));
	mu_check(near_eq(b.c[1], -a.c[2], TOL));
	mu_check(near_eq(b.c[2], a.c[1], TOL));
	mu_check(near_eq(b.r, a.r, TOL));
}

MU_TEST(camera_state_string_round_trips)
{
	OpView v, w;
	char buf[OP_STATE_SIZE];
	char expect[OP_STATE_SIZE];
	int i;

	op_view_init(&v);
	/* an unplaced camera writes no camera words */
	mu_assert_int_eq(Success, op_view_get_state(&v, buf, sizeof(buf)));
	mu_assert_string_eq(
		"wire=1 wire_rgb=dcdcdc dot_rgb=ff0000 surround_rgb=000000 backfaces=0 "
		"affine=0 grad_top=87ceeb grad_bottom=0047ab up_y=0 isolate=0 active_wire_rgb=ffffff "
		"paint_backfaces=0 glancing=80 seam_padding=1 limit=0 limit_angle=45 limit_dist=2 "
		"limit_connected=-1 texel_brush=0",
		buf);
	mu_check(op_view_get_option(&v, OBJ_OPT_CAMERA_PLACED) == 0.0);

	v.camera.target[0] = 0.1;
	v.camera.target[1] = -1.0 / 3.0;
	v.camera.target[2] = 12345.678901234567;
	v.camera.distance = 2.0 / 7.0;
	v.camera.azimuth = -123.456789;
	v.camera.elevation = 88.99999999;
	v.camera.placed = true;
	mu_assert_int_eq(Success, op_view_set_option(&v, OBJ_OPT_UP_Y, 1.0));
	mu_check(op_view_get_option(&v, OBJ_OPT_CAMERA_PLACED) == 1.0);
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&v, OBJ_OPT_CAMERA_PLACED, 0.0));
	mu_assert_int_eq(Success, op_view_get_state(&v, buf, sizeof(buf)));
	snprintf(expect, sizeof(expect),
			 "wire=1 wire_rgb=dcdcdc dot_rgb=ff0000 surround_rgb=000000 backfaces=0 "
			 "affine=0 grad_top=87ceeb grad_bottom=0047ab up_y=1 isolate=0 "
			 "active_wire_rgb=ffffff paint_backfaces=0 glancing=80 seam_padding=1 limit=0 "
			 "limit_angle=45 limit_dist=2 limit_connected=-1 texel_brush=0 "
			 "target=%.17g,%.17g,%.17g "
			 "dist=%.17g az=%.17g el=%.17g",
			 0.1, -1.0 / 3.0, 12345.678901234567, 2.0 / 7.0, -123.456789, 88.99999999);
	mu_assert_string_eq(expect, buf);

	op_view_init(&w);
	mu_assert_int_eq(Success, op_view_set_state(&w, buf));
	mu_check(w.up_y);
	mu_check(w.camera.placed);
	for (i = 0; i < 3; i++) {
		mu_check(w.camera.target[i] == v.camera.target[i]);
	}
	mu_check(w.camera.distance == v.camera.distance);
	mu_check(w.camera.azimuth == v.camera.azimuth);
	mu_check(w.camera.elevation == v.camera.elevation);

	/* the longest values still fit the documented size */
	v.camera.target[0] = v.camera.target[1] = v.camera.target[2] = -1.2345678901234567e-300;
	v.camera.distance = 1.2345678901234567e+300;
	v.camera.azimuth = -1.2345678901234567e-300;
	v.camera.elevation = -1.2345678901234567e-300;
	mu_assert_int_eq(Success, op_view_get_state(&v, buf, sizeof(buf)));

	/* bad camera values change nothing */
	op_view_init(&w);
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 dist=0"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 dist=-1"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 dist=inf"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 el=nan"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 az=1x"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 target=1,2"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 target=1,2,3,4"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 target=1,,3"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "wire=0 up_y=2"));
	mu_check(w.wire && !w.camera.placed && w.camera.distance == 1.0);
	/* an elevation past the pole is clamped */
	mu_assert_int_eq(Success, op_view_set_state(&w, "el=95"));
	mu_check(w.camera.elevation == 89.0 && w.camera.placed);
	mu_assert_int_eq(Success, op_view_set_state(&w, "el=-1e300"));
	mu_check(w.camera.elevation == -89.0);
	/* a state without camera words leaves the camera alone */
	mu_assert_int_eq(Success, op_view_set_state(&w, "dist=4 az=10"));
	mu_assert_int_eq(Success, op_view_set_state(&w, "wire=1"));
	mu_check(w.camera.distance == 4.0 && w.camera.azimuth == 10.0);
}

MU_TEST_SUITE(camera_suite)
{
	MU_SUITE_CONFIGURE(&camera_setup, &camera_teardown);
	MU_RUN_TEST(camera_eye_position_matches_boomer_spherical_formula);
	MU_RUN_TEST(camera_orbit_half_degree_per_pixel_and_elevation_clamps_at_89);
	MU_RUN_TEST(camera_pan_scales_with_distance_and_is_measured_from_drag_start);
	MU_RUN_TEST(camera_rates_scale_with_the_view_height);
	MU_RUN_TEST(camera_pan_keeps_the_point_under_the_cursor);
	MU_RUN_TEST(camera_dolly_one_percent_of_start_distance_per_pixel_and_clamps);
	MU_RUN_TEST(camera_frame_fits_bounding_sphere_in_both_fovs_and_keeps_orientation);
	MU_RUN_TEST(camera_frame_of_a_flat_part_does_not_divide_by_zero);
	MU_RUN_TEST(camera_near_far_follow_the_scene_sphere);
	MU_RUN_TEST(up_axis_y_rotates_the_model_not_the_camera);
	MU_RUN_TEST(camera_state_string_round_trips);
}

int test_camera_run(void)
{
	MU_RUN_SUITE(camera_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
