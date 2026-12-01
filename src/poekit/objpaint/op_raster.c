/* op_raster.c - objpaint.poe: the software rasterizer of the 3D view
 * (design 6.1, 6.2, 6.5).  See op_raster.h for what it draws.
 *
 * Per triangle:
 *   1. its corners in clip space (transformed once per position);
 *   2. culling by the sign of det [x y w] of the corners, which is the
 *      triangle's orientation on the screen wherever it is visible;
 *   3. the plane equations of 1/w, u/w and v/w on the screen, solved from
 *      the same 3 x 3 matrix, so they need no projected corner and hold for
 *      the whole triangle however it is clipped;
 *   4. Sutherland-Hodgman against the near plane, and against a guard band
 *      2^20 pixels out when a corner is beyond it, the new corner always
 *      computed from the inside end of the edge so that two triangles
 *      sharing the edge get the same point;
 *   5. corners snapped to 28.4, the polygon fanned into triangles, and each
 *      row's span found exactly from the integer edge functions with the
 *      top-left rule;
 *   6. per pixel: 1/w from its plane, the z-test, u and v divided out, the
 *      nearest texel, alpha discard, and the writes. */
#include "op_raster.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The guard band, in pixels from the view's centre. */
#define GUARD_PX 1048576.0

/* Texel coordinates beyond this land on texel 0 (as op_uv_texel). */
#define TEXEL_LIMIT 1099511627776.0 /* 2^40 */

/* A corner while clipping: clip space, and u, v in texel units. */
typedef struct {
	double x, y, z, w, u, v;
} CVert;

/* At most 3 corners plus one per plane clipped (near and four guard). */
#define MAX_POLY 8

/* What a triangle draws with. */
typedef struct {
	uint32_t item;
	const OpRasterPlane* pl;
	const OpTexture* tex; /* NULL for flat */
	uint32_t flat_rgb;
	bool affine;
	OpPlane au, av; /* affine u and v, per fan triangle */
} Shade;

void op_raster_init(OpRaster* r)
{
	memset(r, 0, sizeof(*r));
}

void op_raster_free(OpRaster* r)
{
	free(r->depth);
	free(r->item);
	free(r->texel);
	free(r->grad);
	free(r->planes);
	free(r->clip);
	op_raster_init(r);
}

void op_raster_default_opts(OpRasterOpts* o)
{
	memset(o, 0, sizeof(*o));
	o->slot = OP_SLOT_KD;
	o->grad_top = OP_GRAD_TOP_RGB;
	o->grad_bottom = OP_GRAD_BOTTOM_RGB;
}

const OpRasterPlane* op_raster_plane(const OpRaster* r, uint32_t tri)
{
	if (r->planes == NULL || tri >= r->plane_count || !r->planes[tri].valid) {
		return NULL;
	}
	return &r->planes[tri];
}

uint32_t op_raster_gradient(uint32_t top, uint32_t bottom, int y, int h)
{
	uint32_t c = 0;
	int sh;

	if (h <= 1 || y <= 0) {
		return top & 0xFFFFFFu;
	}
	if (y >= h - 1) {
		return bottom & 0xFFFFFFu;
	}
	for (sh = 0; sh <= 16; sh += 8) {
		long t = (long)((top >> sh) & 0xff), b = (long)((bottom >> sh) & 0xff);
		long v = (t * (h - 1 - y) + b * y + (h - 1) / 2) / (h - 1);

		c |= (uint32_t)v << sh;
	}
	return c;
}

/*----------------------------------------------------------------------------
 * Buffers
 *--------------------------------------------------------------------------*/

/* Grow *p to hold n elements of size bytes (contents not kept). */
static bool grow(void** p, size_t n, size_t size)
{
	void* q;

	if (n == 0) {
		n = 1;
	}
	if (n > SIZE_MAX / size) {
		return false;
	}
	q = malloc(n * size);
	if (q == NULL) {
		return false;
	}
	free(*p);
	*p = q;
	return true;
}

static Errcode ensure_buffers(OpRaster* r, const OpModel* m, int w, int h)
{
	size_t n = (size_t)w * (size_t)h;

	if (n > r->pixel_cap) {
		if (n > SIZE_MAX / 2 || !grow((void**)&r->depth, n, sizeof(float)) ||
			!grow((void**)&r->item, n, sizeof(uint32_t)) ||
			!grow((void**)&r->texel, n * 2, sizeof(uint16_t))) {
			/* the three go together: drop them all */
			free(r->depth);
			free(r->item);
			free(r->texel);
			r->depth = NULL;
			r->item = NULL;
			r->texel = NULL;
			r->pixel_cap = 0;
			r->w = r->h = 0;
			return Err_no_memory;
		}
		r->pixel_cap = n;
	}
	if (m->tri_count > r->plane_cap || r->planes == NULL) {
		if (!grow((void**)&r->planes, m->tri_count, sizeof(OpRasterPlane))) {
			return Err_no_memory;
		}
		r->plane_cap = m->tri_count;
	}
	if (m->pos_count > r->clip_cap || r->clip == NULL) {
		if ((size_t)m->pos_count > SIZE_MAX / 4 ||
			!grow((void**)&r->clip, (size_t)m->pos_count * 4, sizeof(double))) {
			return Err_no_memory;
		}
		r->clip_cap = m->pos_count;
	}
	if (r->grad == NULL || r->grad_h != h) {
		if (!grow((void**)&r->grad, (size_t)h, sizeof(uint32_t))) {
			r->grad_h = 0;
			return Err_no_memory;
		}
		r->grad_h = 0; /* filled by the caller */
	}
	return Success;
}

static void fill_background(OpRaster* r, const AniModeDirect* out, const OpRasterOpts* o)
{
	size_t n = (size_t)r->w * (size_t)r->h;
	int x, y;

	if (r->grad_h != r->h || r->grad_top != o->grad_top || r->grad_bottom != o->grad_bottom) {
		for (y = 0; y < r->h; y++) {
			r->grad[y] = op_raster_gradient(o->grad_top, o->grad_bottom, y, r->h);
		}
		r->grad_h = r->h;
		r->grad_top = o->grad_top;
		r->grad_bottom = o->grad_bottom;
	}
	for (y = 0; y < r->h; y++) {
		uint32_t* row = out->pixels + (size_t)y * (size_t)out->pitch;
		uint32_t c = r->grad[y];

		for (x = 0; x < r->w; x++) {
			row[x] = c;
		}
	}
	memset(r->depth, 0, n * sizeof(float));
	memset(r->item, 0, n * sizeof(uint32_t));
	memset(r->texel, 0xFF, n * 2 * sizeof(uint16_t));
}

/*----------------------------------------------------------------------------
 * Setup
 *--------------------------------------------------------------------------*/

static bool finite3(const double* c)
{
	return isfinite(c[0]) && isfinite(c[1]) && isfinite(c[2]) && isfinite(c[3]);
}

static uint32_t kd_rgb(const float kd[3])
{
	uint32_t c = 0;
	int i;

	for (i = 0; i < 3; i++) {
		double v = (double)kd[i] * 255.0 + 0.5;
		uint32_t b;

		if (!(v >= 0.0)) {
			b = 0;
		} else if (v >= 255.0) {
			b = 255;
		} else {
			b = (uint32_t)v;
		}
		c = (c << 8) | b;
	}
	return c;
}

/* The texture triangle t samples with the shown slot, NULL for flat (then
 * *rgb is its colour). */
static const OpTexture* tri_texture(const OpModel* m, const OpTri* t, int slot, uint32_t* rgb)
{
	const OpMaterial* mat;
	int ix;

	*rgb = OP_NO_UV_RGB;
	if (t->t[0] >= m->uv_count || t->t[1] >= m->uv_count || t->t[2] >= m->uv_count ||
		t->material >= m->material_count) {
		return NULL;
	}
	mat = &m->materials[t->material];
	*rgb = kd_rgb(mat->kd);
	ix = op_model_material_texture(m, t->material, slot);
	if (ix < 0) {
		ix = op_model_material_texture(m, t->material, OP_SLOT_KD);
	}
	if (ix < 0 || m->textures[ix].pixels == NULL || m->tex_w <= 0 || m->tex_h <= 0 ||
		m->tex_w > OP_MAX_TEX_SIDE || m->tex_h > OP_MAX_TEX_SIDE) {
		return NULL;
	}
	return &m->textures[ix];
}

/* Plane equations of 1/w, u/w and v/w over the pixel grid of a w x h view
 * for corners c[i] (clip x, y, w at [0], [1], [3]) with texel coordinates
 * u[i], v[i].  With rows (x_i, y_i, w_i) of M, a quantity f/w at NDC (X, Y)
 * is q . (X, Y, 1) where M q = f.  False when M is singular (the triangle is
 * edge-on to the eye, or has no area), when the result is not finite, or,
 * with cull, when det M is not positive: det M has the sign of the
 * triangle's orientation on the screen, positive counter-clockwise. */
static bool setup_planes(const double* c[3], const double u[3], const double v[3], int w, int h,
						 bool cull, OpRasterPlane* pl)
{
	double m00 = c[0][0], m01 = c[0][1], m02 = c[0][3];
	double m10 = c[1][0], m11 = c[1][1], m12 = c[1][3];
	double m20 = c[2][0], m21 = c[2][1], m22 = c[2][3];
	double inv[3][3], d, rd;
	const double* f[3];
	double ones[3] = {1.0, 1.0, 1.0};
	OpPlane* out[3];
	int k;

	/* adjugate: inv = adj(M) / det */
	inv[0][0] = m11 * m22 - m12 * m21;
	inv[0][1] = m02 * m21 - m01 * m22;
	inv[0][2] = m01 * m12 - m02 * m11;
	inv[1][0] = m12 * m20 - m10 * m22;
	inv[1][1] = m00 * m22 - m02 * m20;
	inv[1][2] = m02 * m10 - m00 * m12;
	inv[2][0] = m10 * m21 - m11 * m20;
	inv[2][1] = m01 * m20 - m00 * m21;
	inv[2][2] = m00 * m11 - m01 * m10;
	d = m00 * inv[0][0] + m01 * inv[1][0] + m02 * inv[2][0];
	if (!(d != 0.0) || !isfinite(d) || (cull && !(d > 0.0))) {
		return false;
	}
	rd = 1.0 / d;
	f[0] = ones;
	f[1] = u;
	f[2] = v;
	out[0] = &pl->inv_w;
	out[1] = &pl->u_w;
	out[2] = &pl->v_w;
	for (k = 0; k < 3; k++) {
		double A = (inv[0][0] * f[k][0] + inv[0][1] * f[k][1] + inv[0][2] * f[k][2]) * rd;
		double B = (inv[1][0] * f[k][0] + inv[1][1] * f[k][1] + inv[1][2] * f[k][2]) * rd;
		double C = (inv[2][0] * f[k][0] + inv[2][1] * f[k][1] + inv[2][2] * f[k][2]) * rd;

		/* X = 2 px / w - 1, Y = 1 - 2 py / h */
		out[k]->a = 2.0 * A / (double)w;
		out[k]->b = -2.0 * B / (double)h;
		out[k]->c = C - A + B;
		if (!isfinite(out[k]->a) || !isfinite(out[k]->b) || !isfinite(out[k]->c)) {
			return false;
		}
	}
	return true;
}

/* Signed distance of a corner from clip plane p: 0 near (z >= -w), then
 * the guard band's x <= gx w, x >= -gx w, y <= gy w, y >= -gy w. */
static double plane_dist(const CVert* a, int p, double gx, double gy)
{
	switch (p) {
		case 0:
			return a->z + a->w;
		case 1:
			return gx * a->w - a->x;
		case 2:
			return gx * a->w + a->x;
		case 3:
			return gy * a->w - a->y;
		default:
			return gy * a->w + a->y;
	}
}

/* Where edge in-out crosses the plane, computed from the inside corner. */
static CVert cross_at(const CVert* in, const CVert* outv, double din, double dout)
{
	double t = din / (din - dout);
	CVert r;

	r.x = in->x + t * (outv->x - in->x);
	r.y = in->y + t * (outv->y - in->y);
	r.z = in->z + t * (outv->z - in->z);
	r.w = in->w + t * (outv->w - in->w);
	r.u = in->u + t * (outv->u - in->u);
	r.v = in->v + t * (outv->v - in->v);
	return r;
}

/* Clip poly (n corners) to plane p in place; returns the new count. */
static int clip_poly(CVert* poly, int n, int p, double gx, double gy)
{
	CVert tmp[MAX_POLY];
	double d[MAX_POLY];
	int i, k = 0;

	for (i = 0; i < n; i++) {
		d[i] = plane_dist(&poly[i], p, gx, gy);
	}
	for (i = 0; i < n; i++) {
		int j = (i + 1) % n;
		bool in_i = d[i] >= 0.0, in_j = d[j] >= 0.0;

		if (in_i && k < MAX_POLY) {
			tmp[k++] = poly[i];
		}
		if (in_i != in_j && k < MAX_POLY) {
			tmp[k++] = in_i ? cross_at(&poly[i], &poly[j], d[i], d[j])
							: cross_at(&poly[j], &poly[i], d[j], d[i]);
		}
	}
	memcpy(poly, tmp, sizeof(CVert) * (size_t)k);
	return k;
}

/*----------------------------------------------------------------------------
 * Coverage
 *--------------------------------------------------------------------------*/

static int64_t floor_div(int64_t a, int64_t b) /* b > 0 */
{
	int64_t q = a / b;

	return (a % b != 0 && a < 0) ? q - 1 : q;
}

static int64_t ceil_div(int64_t a, int64_t b) /* b > 0 */
{
	return -floor_div(-a, b);
}

/* The texel of coordinate f in a side of n texels, wrapped; mask is n - 1
 * when n is a power of two, else 0. */
static int texel_of(double f, int n, int mask)
{
	double fl = floor(f);

	if (fl >= 0.0 && fl < (double)n) {
		return (int)fl;
	}
	if (!(fl > -TEXEL_LIMIT && fl < TEXEL_LIMIT)) {
		return 0;
	}
	if (mask != 0) {
		return (int)((long long)fl & (long long)mask);
	}
	return op_wrap((long long)fl, n);
}

static int pow2_mask(int n)
{
	return n > 1 && (n & (n - 1)) == 0 ? n - 1 : 0;
}

static void shade_span(OpRaster* r, const OpModel* m, const AniModeDirect* out, const Shade* s,
					   int y, int x0, int x1)
{
	const OpRasterPlane* pl = s->pl;
	double cy = (double)y + 0.5;
	double iw_row = pl->inv_w.b * cy + pl->inv_w.c;
	double u_row = pl->u_w.b * cy + pl->u_w.c;
	double v_row = pl->v_w.b * cy + pl->v_w.c;
	double au_row = s->au.b * cy + s->au.c;
	double av_row = s->av.b * cy + s->av.c;
	size_t base = (size_t)y * (size_t)r->w;
	int mask_x = pow2_mask(m->tex_w), mask_y = pow2_mask(m->tex_h);
	uint32_t* row = out->pixels + (size_t)y * (size_t)out->pitch;
	int x;

	for (x = x0; x <= x1; x++) {
		double cx = (double)x + 0.5;
		double iw = pl->inv_w.a * cx + iw_row;
		size_t i = base + (size_t)x;
		uint32_t c;
		uint16_t tx = OP_RASTER_NO_TEXEL, ty = OP_RASTER_NO_TEXEL;

		if (!(iw > (double)r->depth[i])) {
			continue;
		}
		if (s->tex != NULL) {
			double fu, fv;
			int ix, iy;
			uint8_t idx;

			if (s->affine) {
				fu = s->au.a * cx + au_row;
				fv = s->av.a * cx + av_row;
			} else {
				double rw = 1.0 / iw;

				fu = (pl->u_w.a * cx + u_row) * rw;
				fv = (pl->v_w.a * cx + v_row) * rw;
			}
			ix = texel_of(fu, m->tex_w, mask_x);
			iy = texel_of(fv, m->tex_h, mask_y);
			idx = s->tex->pixels[(size_t)iy * (size_t)m->tex_w + (size_t)ix];
			if (idx == 0 && s->tex->alpha) {
				continue;
			}
			c = s->tex->rgb[idx] & 0xFFFFFFu;
			tx = (uint16_t)ix;
			ty = (uint16_t)iy;
		} else {
			c = s->flat_rgb;
		}
		row[x] = c;
		r->depth[i] = (float)iw;
		r->item[i] = s->item;
		r->texel[i * 2] = tx;
		r->texel[i * 2 + 1] = ty;
	}
}

/* An affine plane of attribute f through three screen points (pixels). */
static bool affine_plane(const double* sx, const double* sy, const double* f, OpPlane* p)
{
	double d = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
	double df1 = f[1] - f[0], df2 = f[2] - f[0];

	if (!(d != 0.0)) {
		return false;
	}
	p->a = (df1 * (sy[2] - sy[0]) - df2 * (sy[1] - sy[0])) / d;
	p->b = (df2 * (sx[1] - sx[0]) - df1 * (sx[2] - sx[0])) / d;
	/* value at a pixel centre (cx, cy) is a cx + (b cy + c) */
	p->c = f[0] - p->a * sx[0] - p->b * sy[0];
	return isfinite(p->a) && isfinite(p->b) && isfinite(p->c);
}

/* Fill the triangle with corners (X[i], Y[i]) in 28.4.  Returns whether it
 * had area. */
static bool fill_tri(OpRaster* r, const OpModel* m, const AniModeDirect* out, Shade* s,
					 const int64_t* Xin, const int64_t* Yin, const CVert* const* cv)
{
	int64_t X[3], Y[3], dX[3], dY[3], bias[3], area;
	int64_t minX, maxX, minY, maxY, x0, x1, y0, y1, y;
	int k;

	X[0] = Xin[0], Y[0] = Yin[0];
	area = (Xin[1] - Xin[0]) * (Yin[2] - Yin[0]) - (Yin[1] - Yin[0]) * (Xin[2] - Xin[0]);
	if (area == 0) {
		return false;
	}
	/* positive area: inside is where every edge function is positive */
	if (area > 0) {
		X[1] = Xin[1], Y[1] = Yin[1], X[2] = Xin[2], Y[2] = Yin[2];
	} else {
		X[1] = Xin[2], Y[1] = Yin[2], X[2] = Xin[1], Y[2] = Yin[1];
	}
	if (s->affine) {
		double sx[3], sy[3], fu[3], fv[3];

		for (k = 0; k < 3; k++) {
			sx[k] = (double)Xin[k] / 16.0;
			sy[k] = (double)Yin[k] / 16.0;
			fu[k] = cv[k]->u;
			fv[k] = cv[k]->v;
		}
		if (!affine_plane(sx, sy, fu, &s->au) || !affine_plane(sx, sy, fv, &s->av)) {
			return false;
		}
	}
	for (k = 0; k < 3; k++) {
		int j = (k + 1) % 3;

		dX[k] = X[j] - X[k];
		dY[k] = Y[j] - Y[k];
		/* top-left rule: an edge's own pixels belong to it only if it is a
		 * top edge (horizontal, going right) or a left edge (going up) */
		bias[k] = ((dY[k] == 0 && dX[k] > 0) || dY[k] < 0) ? 0 : 1;
	}
	minX = maxX = X[0];
	minY = maxY = Y[0];
	for (k = 1; k < 3; k++) {
		minX = X[k] < minX ? X[k] : minX;
		maxX = X[k] > maxX ? X[k] : maxX;
		minY = Y[k] < minY ? Y[k] : minY;
		maxY = Y[k] > maxY ? Y[k] : maxY;
	}
	/* pixel centres 16 i + 8 inside the box, on the view */
	x0 = ceil_div(minX - 8, 16);
	x1 = floor_div(maxX - 8, 16);
	y0 = ceil_div(minY - 8, 16);
	y1 = floor_div(maxY - 8, 16);
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > r->w - 1 ? r->w - 1 : x1;
	y1 = y1 > r->h - 1 ? r->h - 1 : y1;
	for (y = y0; y <= y1; y++) {
		int64_t py = 16 * y + 8, lo = x0, hi = x1;

		for (k = 0; k < 3 && lo <= hi; k++) {
			/* E(x) = dX (py - Y) - dY (16 x + 8 - X) >= bias */
			int64_t e0 = dX[k] * (py - Y[k]) - dY[k] * (8 - X[k]);

			if (dY[k] == 0) {
				if (e0 < bias[k]) {
					hi = lo - 1;
				}
			} else if (dY[k] > 0) {
				int64_t lim = floor_div(e0 - bias[k], 16 * dY[k]);

				hi = lim < hi ? lim : hi;
			} else {
				int64_t lim = ceil_div(bias[k] - e0, -16 * dY[k]);

				lo = lim > lo ? lim : lo;
			}
		}
		if (lo <= hi) {
			shade_span(r, m, out, s, (int)y, (int)lo, (int)hi);
		}
	}
	return true;
}

/* Set up and draw triangle ti. */
static void draw_tri(OpRaster* r, const OpModel* m, const AniModeDirect* out,
					 const OpRasterOpts* o, uint32_t ti, double gx, double gy)
{
	const OpTri* t = &m->tris[ti];
	OpRasterPlane* pl = &r->planes[ti];
	const double* c[3];
	double u[3], v[3];
	CVert poly[MAX_POLY];
	int64_t SX[MAX_POLY], SY[MAX_POLY];
	Shade s;
	int n, k, p;
	bool any = false, guard = false;

	pl->valid = false;
	pl->texture = -1;
	for (k = 0; k < 3; k++) {
		if (t->v[k] >= m->pos_count) {
			return;
		}
		c[k] = &r->clip[(size_t)t->v[k] * 4];
		if (!finite3(c[k])) {
			return;
		}
	}
	memset(&s, 0, sizeof(s));
	s.tex = tri_texture(m, t, o->slot, &s.flat_rgb);
	for (k = 0; k < 3; k++) {
		if (s.tex != NULL) {
			const OpUv* uv = &m->uv[t->t[k]];

			u[k] = op_uv_x(uv->u, m->tex_w);
			v[k] = op_uv_y(uv->v, m->tex_h);
			if (!isfinite(u[k]) || !isfinite(v[k])) {
				s.tex = NULL;
			}
		}
	}
	if (s.tex == NULL) {
		u[0] = u[1] = u[2] = v[0] = v[1] = v[2] = 0.0;
	}
	if (!setup_planes(c, u, v, r->w, r->h, (o->flags & OP_RASTER_BACKFACES) == 0, pl)) {
		return;
	}
	pl->texture = s.tex != NULL ? (int16_t)(s.tex - m->textures) : (int16_t)-1;
	s.item = ti + 1;
	s.pl = pl;
	s.affine = s.tex != NULL && (o->flags & OP_RASTER_AFFINE) != 0;

	for (k = 0; k < 3; k++) {
		poly[k].x = c[k][0];
		poly[k].y = c[k][1];
		poly[k].z = c[k][2];
		poly[k].w = c[k][3];
		poly[k].u = u[k];
		poly[k].v = v[k];
	}
	n = 3;
	if (!(poly[0].z + poly[0].w >= 0.0 && poly[1].z + poly[1].w >= 0.0 &&
		  poly[2].z + poly[2].w >= 0.0)) {
		n = clip_poly(poly, 3, 0, gx, gy);
	}
	for (k = 0; k < n && !guard; k++) {
		guard = !(fabs(poly[k].x) <= gx * poly[k].w && fabs(poly[k].y) <= gy * poly[k].w);
	}
	for (p = 1; guard && p <= 4 && n >= 3; p++) {
		n = clip_poly(poly, n, p, gx, gy);
	}
	if (n < 3) {
		return;
	}
	for (k = 0; k < n; k++) {
		double sx = (poly[k].x / poly[k].w + 1.0) * (0.5 * (double)r->w);
		double sy = (1.0 - poly[k].y / poly[k].w) * (0.5 * (double)r->h);
		double lim = GUARD_PX * 2.0 + (double)OP_RASTER_MAX_SIDE;

		if (!(fabs(sx) <= lim && fabs(sy) <= lim)) {
			return;
		}
		SX[k] = (int64_t)floor(sx * 16.0 + 0.5);
		SY[k] = (int64_t)floor(sy * 16.0 + 0.5);
	}
	for (k = 1; k + 1 < n; k++) {
		int64_t X[3], Y[3];
		const CVert* cv[3];

		X[0] = SX[0], Y[0] = SY[0], cv[0] = &poly[0];
		X[1] = SX[k], Y[1] = SY[k], cv[1] = &poly[k];
		X[2] = SX[k + 1], Y[2] = SY[k + 1], cv[2] = &poly[k + 1];
		any |= fill_tri(r, m, out, &s, X, Y, cv);
	}
	pl->valid = any;
}

/*----------------------------------------------------------------------------
 * Render
 *--------------------------------------------------------------------------*/

Errcode op_raster_render(OpRaster* r, const OpModel* m, const float mvp[16],
						 const AniModeDirect* out, const OpRasterOpts* o)
{
	double M[16], gx, gy;
	uint32_t i;
	Errcode err;

	if (r == NULL || m == NULL || mvp == NULL || out == NULL || o == NULL) {
		return Err_bad_input;
	}
	r->plane_count = 0;
	if (out->width <= 0 || out->height <= 0) {
		r->w = r->h = 0;
		return Success;
	}
	if (out->width > OP_RASTER_MAX_SIDE || out->height > OP_RASTER_MAX_SIDE) {
		return Err_range;
	}
	if (out->pixels == NULL || out->pitch < out->width) {
		return Err_bad_input;
	}
	err = ensure_buffers(r, m, out->width, out->height);
	if (err < Success) {
		return err;
	}
	r->w = out->width;
	r->h = out->height;
	fill_background(r, out, o);
	if (m->tri_count == 0 || m->tris == NULL || m->pos == NULL) {
		return Success;
	}

	for (i = 0; i < 16; i++) {
		M[i] = (double)mvp[i];
	}
	for (i = 0; i < m->pos_count; i++) {
		const OpVec3* p = &m->pos[i];
		double x = p->x, y = p->y, z = p->z;
		double* c = &r->clip[(size_t)i * 4];
		int row;

		for (row = 0; row < 4; row++) {
			c[row] = M[row] * x + M[4 + row] * y + M[8 + row] * z + M[12 + row];
		}
	}
	/* |x / w| <= gx keeps a corner within GUARD_PX pixels of the centre */
	gx = 2.0 * GUARD_PX / (double)r->w;
	gy = 2.0 * GUARD_PX / (double)r->h;
	r->plane_count = m->tri_count;
	for (i = 0; i < m->tri_count; i++) {
		draw_tri(r, m, out, o, i, gx, gy);
	}
	return Success;
}
