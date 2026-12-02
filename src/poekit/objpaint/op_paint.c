/* op_paint.c - objpaint.poe: the index image, the paint mask and the bake
 * of a 3D stroke (design 4.12.3, 7.3, 7.4).  See op_paint.h.
 *
 * They read only the last render's item and texel buffers, its triangle
 * setups and projection, the model, the shadow copies and indexed rasters:
 * never a picture.
 *
 * The edge extension is exact Euclidean: per row, the signed offset to the
 * nearest model pixel within OP_INDEX_EDGE on that row (left first on a
 * tie); a background pixel then takes the best of the rows within
 * OP_INDEX_EDGE above and below, dy^2 + dx^2 <= OP_INDEX_EDGE^2.
 *
 * The view ray through a pixel centre is where the two planes of clip
 * space x = X w and y = Y w (X, Y the centre in NDC) meet, from the rows
 * of the render's model-view-projection, so it is in model coordinates and
 * holds for a perspective or a parallel projection alike. */
#include "op_paint.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "rastcall.h"

/* Least squared RGB distance in pal to (r, g, b), the lowest index on a
 * tie. */
static uint8_t closest_in(const uint8_t pal[256][3], int r, int g, int b)
{
	long best = -1;
	int k, bi = 0;

	for (k = 0; k < 256; k++) {
		long dr = (long)pal[k][0] - r, dg = (long)pal[k][1] - g, db = (long)pal[k][2] - b;
		long d = dr * dr + dg * dg + db * db;

		if (best < 0 || d < best) {
			best = d;
			bi = k;
			if (d == 0) {
				break;
			}
		}
	}
	return (uint8_t)bi;
}

void op_paint_rebuild_to_active(OpModel* m, int active)
{
	const OpTexture* a;
	int t, k;

	if (m == NULL || active < 0 || active >= m->texture_count) {
		return;
	}
	a = &m->textures[active];
	for (t = 0; t < m->texture_count; t++) {
		OpTexture* tex = &m->textures[t];

		for (k = 0; k < 256; k++) {
			tex->to_active[k] = t == active
									? (uint8_t)k
									: closest_in(a->pal, tex->pal[k][0], tex->pal[k][1], tex->pal[k][2]);
		}
	}
}

/* The render is there and is of m. */
static bool render_ok(const OpView* v, const OpModel* m)
{
	const OpRaster* r = v->raster;

	return r != NULL && r->item != NULL && r->texel != NULL && r->planes != NULL && r->w > 0 &&
		   r->h > 0 && r->plane_count == m->tri_count && m->tri_count > 0;
}

static bool active_ok(const OpView* v, const OpModel* m)
{
	return v->active >= 0 && v->active < m->texture_count;
}

/*----------------------------------------------------------------------------
 * The index image
 *--------------------------------------------------------------------------*/

#define NO_OFF 127 /* no model pixel within OP_INDEX_EDGE on the row */

/* The index a model pixel i (showing triangle it - 1) holds; flat[] the
 * active palette's closest to each material's flat colour, the last entry
 * for a face without UVs or material. */
static uint8_t model_index(const OpRaster* r, const OpModel* m, int active, size_t i, uint32_t it,
						   const uint8_t* flat)
{
	const OpRasterPlane* p = &r->planes[it - 1];
	const OpTri* t = &m->tris[it - 1];
	int tx = r->texel[i * 2], ty = r->texel[i * 2 + 1];

	if (p->texture >= 0 && p->texture < m->texture_count && tx != OP_RASTER_NO_TEXEL &&
		tx < m->tex_w && ty < m->tex_h && m->textures[p->texture].pixels != NULL) {
		const OpTexture* tex = &m->textures[p->texture];
		uint8_t ix = tex->pixels[(size_t)ty * (size_t)m->tex_w + (size_t)tx];

		return p->texture == active ? ix : tex->to_active[ix];
	}
	if (t->material < m->material_count && t->t[0] < m->uv_count && t->t[1] < m->uv_count &&
		t->t[2] < m->uv_count) {
		return flat[t->material];
	}
	return flat[m->material_count];
}

/* The image of an r->w x r->h render into idx (the same size). */
static bool index_image(const OpView* v, const OpModel* m, uint8_t* idx, Pixel fill)
{
	const OpRaster* r = v->raster;
	const OpTexture* a = &m->textures[v->active];
	static const int order[2 * OP_INDEX_EDGE + 1] = {0, -1, 1, -2, 2, -3, 3, -4, 4};
	size_t n = (size_t)r->w * (size_t)r->h, i;
	int8_t* off;
	uint8_t* flat;
	int x, y, k;

	off = (int8_t*)malloc(n);
	flat = (uint8_t*)malloc((size_t)m->material_count + 1);
	if (off == NULL || flat == NULL) {
		free(off);
		free(flat);
		return false;
	}
	for (k = 0; k <= m->material_count; k++) {
		uint32_t rgb = OP_NO_UV_RGB;

		if (k < m->material_count) {
			OpTri t;

			memset(&t, 0, sizeof(t));
			t.material = (uint16_t)k;
			rgb = m->uv_count > 0 ? op_raster_flat_rgb(m, &t) : OP_NO_UV_RGB;
		}
		flat[k] = closest_in(a->pal, (int)((rgb >> 16) & 255), (int)((rgb >> 8) & 255),
							 (int)(rgb & 255));
	}
	for (i = 0; i < n; i++) {
		uint32_t it = r->item[i];

		idx[i] = it != 0 && it <= m->tri_count ? model_index(r, m, v->active, i, it, flat)
											   : (uint8_t)fill;
	}
	/* per row, the offset to the nearest model pixel */
	for (y = 0; y < r->h; y++) {
		const uint32_t* row = r->item + (size_t)y * (size_t)r->w;

		for (x = 0; x < r->w; x++) {
			int8_t o = NO_OFF;

			for (k = 0; k < 2 * OP_INDEX_EDGE + 1; k++) {
				int xx = x + order[k];

				if (xx >= 0 && xx < r->w && row[xx] != 0 && row[xx] <= m->tri_count) {
					o = (int8_t)order[k];
					break;
				}
			}
			off[(size_t)y * (size_t)r->w + (size_t)x] = o;
		}
	}
	for (y = 0; y < r->h; y++) {
		for (x = 0; x < r->w; x++) {
			size_t at = (size_t)y * (size_t)r->w + (size_t)x;
			int best = OP_INDEX_EDGE * OP_INDEX_EDGE + 1;
			size_t from = 0;

			if (off[at] == 0) {
				continue; /* a model pixel */
			}
			for (k = 0; k < 2 * OP_INDEX_EDGE + 1; k++) {
				int yy = y + order[k], d;
				size_t row_at;

				if (yy < 0 || yy >= r->h) {
					continue;
				}
				row_at = (size_t)yy * (size_t)r->w + (size_t)x;
				if (off[row_at] == NO_OFF) {
					continue;
				}
				d = order[k] * order[k] + off[row_at] * off[row_at];
				if (d < best) {
					best = d;
					from = (size_t)((ptrdiff_t)row_at + off[row_at]);
				}
			}
			if (best <= OP_INDEX_EDGE * OP_INDEX_EDGE) {
				idx[at] = idx[from];
			}
		}
	}
	free(off);
	free(flat);
	return true;
}

void op_paint_render_index(const OpView* v, const OpModel* m, Rcel* target, Pixel fill)
{
	const OpRaster* r;
	uint8_t* idx;
	int w, h, y;

	if (target == NULL) {
		return;
	}
	pj_set_rast(target, fill);
	if (v == NULL || m == NULL || !render_ok(v, m) || !active_ok(v, m)) {
		return;
	}
	r = v->raster;
	idx = (uint8_t*)malloc((size_t)r->w * (size_t)r->h);
	if (idx == NULL) {
		return;
	}
	if (index_image(v, m, idx, fill)) {
		w = r->w < target->width ? r->w : target->width;
		h = r->h < target->height ? r->h : target->height;
		for (y = 0; y < h; y++) {
			pj_put_hseg((Raster*)target, idx + (size_t)y * (size_t)r->w, 0, (Coor)y, (Ucoor)w);
		}
	}
	free(idx);
}

/*----------------------------------------------------------------------------
 * The paint mask
 *--------------------------------------------------------------------------*/

/* What the per-pixel tests need of the render. */
typedef struct Rays {
	double rx[4], ry[4], rw[4]; /* rows x, y and w of the model-view-projection */
	double sx, sy;              /* NDC per pixel */
	double cos_cut;             /* cosine of the glancing cutoff */
	bool glancing;              /* the test is on (cutoff below 90) */
} Rays;

static void rays_init(Rays* s, const OpView* v)
{
	const OpRaster* r = v->raster;
	int c;

	for (c = 0; c < 4; c++) {
		s->rx[c] = r->mvp[c * 4 + 0];
		s->ry[c] = r->mvp[c * 4 + 1];
		s->rw[c] = r->mvp[c * 4 + 3];
	}
	s->sx = 2.0 / (double)r->w;
	s->sy = 2.0 / (double)r->h;
	s->glancing = v->glancing_cutoff < 90.0;
	s->cos_cut = cos(v->glancing_cutoff * (3.14159265358979323846 / 180.0));
}

/* The planes through the view ray at pixel (x, y): a . P + a[3] = 0 and
 * b . P + b[3] = 0. */
static void ray_planes(const Rays* s, int x, int y, double a[4], double b[4])
{
	double X = ((double)x + 0.5) * s->sx - 1.0;
	double Y = 1.0 - ((double)y + 0.5) * s->sy;
	int c;

	for (c = 0; c < 4; c++) {
		a[c] = s->rx[c] - X * s->rw[c];
		b[c] = s->ry[c] - Y * s->rw[c];
	}
}

static void cross3(const double* a, const double* b, double* o)
{
	o[0] = a[1] * b[2] - a[2] * b[1];
	o[1] = a[2] * b[0] - a[0] * b[2];
	o[2] = a[0] * b[1] - a[1] * b[0];
}

static double dot3(const double* a, const double* b)
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* Triangle t's unit normal from its corners; false for no area. */
static bool tri_normal(const OpModel* m, const OpTri* t, double n[3])
{
	double e1[3], e2[3], len;
	const OpVec3 *p0, *p1, *p2;

	if (t->v[0] >= m->pos_count || t->v[1] >= m->pos_count || t->v[2] >= m->pos_count) {
		return false;
	}
	p0 = &m->pos[t->v[0]];
	p1 = &m->pos[t->v[1]];
	p2 = &m->pos[t->v[2]];
	e1[0] = (double)p1->x - p0->x;
	e1[1] = (double)p1->y - p0->y;
	e1[2] = (double)p1->z - p0->z;
	e2[0] = (double)p2->x - p0->x;
	e2[1] = (double)p2->y - p0->y;
	e2[2] = (double)p2->z - p0->z;
	cross3(e1, e2, n);
	len = sqrt(dot3(n, n));
	if (!(len > 0.0) || !isfinite(len)) {
		return false;
	}
	n[0] /= len;
	n[1] /= len;
	n[2] /= len;
	return true;
}

/* Triangle it - 1 may be painted at all (UVs, the active texture, facing),
 * and its normal. */
static bool tri_paintable(const OpView* v, const OpModel* m, uint32_t it, double n[3])
{
	const OpRasterPlane* p = &v->raster->planes[it - 1];
	const OpTri* t = &m->tris[it - 1];

	if (!p->valid || p->texture < 0 || p->texture != v->active || t->t[0] >= m->uv_count ||
		t->t[1] >= m->uv_count || t->t[2] >= m->uv_count) {
		return false;
	}
	if (!p->front && !v->paint_backfaces) {
		return false;
	}
	return tri_normal(m, t, n);
}

/* The view ray at (x, y) meets the surface of normal n at no more than the
 * cutoff from it. */
static bool not_glancing(const Rays* s, int x, int y, const double n[3])
{
	double a[4], b[4], d[3], len, c;

	if (!s->glancing) {
		return true;
	}
	ray_planes(s, x, y, a, b);
	cross3(a, b, d);
	len = sqrt(dot3(d, d));
	if (!(len > 0.0) || !isfinite(len)) {
		return false;
	}
	c = fabs(dot3(n, d)) / len;
	return c >= s->cos_cut;
}

/* Where the view ray at (x, y) meets the plane of triangle t (normal n). */
static void hit_point(const Rays* s, const OpModel* m, const OpTri* t, int x, int y,
					  const double n[3], double out[3])
{
	double a[4], b[4], rhs[3], det, bxn[3], nxa[3], axb[3];
	const OpVec3* p0 = &m->pos[t->v[0]];
	double q[3];
	int c;

	ray_planes(s, x, y, a, b);
	q[0] = p0->x;
	q[1] = p0->y;
	q[2] = p0->z;
	rhs[0] = -a[3];
	rhs[1] = -b[3];
	rhs[2] = dot3(n, q);
	/* rows a, b, n: P = (rhs0 (b x n) + rhs1 (n x a) + rhs2 (a x b)) / det */
	cross3(b, n, bxn);
	cross3(n, a, nxa);
	cross3(a, b, axb);
	det = dot3(a, bxn);
	for (c = 0; c < 3; c++) {
		out[c] = det != 0.0 ? (rhs[0] * bxn[c] + rhs[1] * nxa[c] + rhs[2] * axb[c]) / det : q[c];
	}
}

/* Room in v->stroke_mask for a w x h mask. */
static bool keep_mask(OpView* v, int w, int h)
{
	size_t n = (size_t)(w > 0 ? w : 0) * (size_t)(h > 0 ? h : 0);

	v->stroke_mask_w = v->stroke_mask_h = 0;
	if (n == 0) {
		return false;
	}
	if (n > v->stroke_mask_cap) {
		uint8_t* p = (uint8_t*)realloc(v->stroke_mask, n);

		if (p == NULL) {
			return false;
		}
		v->stroke_mask = p;
		v->stroke_mask_cap = n;
	}
	v->stroke_mask_w = w;
	v->stroke_mask_h = h;
	return true;
}

/* The limit test of one stroke (design 7.3).  T0 passes every mode. */
typedef struct Limit {
	int mode;       /* OP_LIMIT_*; OFF with no first touch */
	bool connected; /* flood from T0 */
	uint32_t t0;    /* T0's index */
	const OpTri* tri0;
	double n0[3], p0[3]; /* T0's unit normal and the hit point */
	double cos_cone;     /* the cone's angle's cosine */
	double dist;         /* the plane's distance, model units */
	uint8_t* marks;      /* per triangle: LIM_* bits */
	OpPlane* fit;        /* per triangle, plane mode: (p - p0) . n0 times 1/w */
} Limit;

#define LIM_OPEN 1u    /* shows an open pixel */
#define LIM_FIT 2u     /* fit[] is set */
#define LIM_REACHED 4u /* the flood got to it */

/* Plane mode: the plane of the pixel centres' (p - p0) . n0 / w on
 * triangle it - 1 (normal n), from three centres from (x, y); 1/w is
 * affine on the screen and so is p / w, so the quotient by the inv_w
 * plane gives (p - p0) . n0 at any pixel. */
static void limit_fit(Limit* l, const Rays* s, const OpRaster* r, const OpModel* m, uint32_t it,
					  const double n[3], int x, int y)
{
	const OpRasterPlane* p = &r->planes[it - 1];
	const OpTri* t = &m->tris[it - 1];
	double g[3], pt[3], d[3];
	int k, c;

	for (k = 0; k < 3; k++) {
		int fx = x + (k == 1), fy = y + (k == 2);

		hit_point(s, m, t, fx, fy, n, pt);
		for (c = 0; c < 3; c++) {
			d[c] = pt[c] - l->p0[c];
		}
		g[k] = dot3(l->n0, d) * op_plane_at(&p->inv_w, fx, fy);
	}
	l->fit[it - 1].a = g[1] - g[0];
	l->fit[it - 1].b = g[2] - g[0];
	l->fit[it - 1].c =
		g[0] - l->fit[it - 1].a * ((double)x + 0.5) - l->fit[it - 1].b * ((double)y + 0.5);
	l->marks[it - 1] |= LIM_FIT;
}

/* Triangle it - 1 (normal n) passes the limit test as a whole: every mode
 * but the plane. */
static bool limit_tri(const Limit* l, const OpModel* m, uint32_t it, const double n[3])
{
	const OpTri* t = &m->tris[it - 1];

	if (it - 1 == l->t0) {
		return true;
	}
	switch (l->mode) {
		case OP_LIMIT_PART:
			return t->part == l->tri0->part;
		case OP_LIMIT_MATERIAL:
			return t->material == l->tri0->material;
		case OP_LIMIT_ISLAND:
			return t->island == l->tri0->island;
		case OP_LIMIT_CONE:
			return dot3(n, l->n0) >= l->cos_cone;
		default:
			return true;
	}
}

/* The flood from T0 across the shared edges of the triangles that show an
 * open pixel (marks LIM_OPEN): marks LIM_REACHED.  An edge joins every
 * triangle that uses it, three or more on a non-manifold edge
 * (op_model_build_edges). */
static bool limit_flood(Limit* l, const OpModel* m)
{
	uint32_t* queue = (uint32_t*)malloc((size_t)m->tri_count * sizeof(uint32_t));
	size_t head = 0, tail = 0;

	if (queue == NULL) {
		return false;
	}
	l->marks[l->t0] |= LIM_REACHED;
	queue[tail++] = l->t0;
	while (head < tail) {
		uint32_t t = queue[head++];
		int k;

		for (k = 0; k < 3; k++) {
			uint32_t e = m->tri_edges[(size_t)t * 3 + (size_t)k], j;

			if (e == UINT32_MAX) {
				continue;
			}
			for (j = m->edge_tri_first[e]; j < m->edge_tri_first[e + 1]; j++) {
				uint32_t u = m->edge_tri_list[j];

				if (u < m->tri_count && (l->marks[u] & (LIM_OPEN | LIM_REACHED)) == LIM_OPEN) {
					l->marks[u] |= LIM_REACHED;
					queue[tail++] = u;
				}
			}
		}
	}
	free(queue);
	return true;
}

/* The limit for a stroke from triangle it0 - 1 first touched at hit;
 * false when out of memory. */
static bool limit_init(Limit* l, const OpView* v, OpModel* m, uint32_t it0, const OpStrokeHit* hit)
{
	memset(l, 0, sizeof(*l));
	l->mode = v->limit_mode;
	if (l->mode <= OP_LIMIT_OFF || l->mode >= OP_LIMIT_COUNT) {
		l->mode = OP_LIMIT_OFF;
		return true;
	}
	l->connected =
		v->limit_connected == 1 ||
		(v->limit_connected == -1 && (l->mode == OP_LIMIT_CONE || l->mode == OP_LIMIT_PLANE));
	l->t0 = it0 - 1;
	l->tri0 = &m->tris[it0 - 1];
	memcpy(l->n0, hit->normal, sizeof(l->n0));
	memcpy(l->p0, hit->point, sizeof(l->p0));
	l->cos_cone = cos(v->limit_angle * (3.14159265358979323846 / 180.0));
	if (l->mode == OP_LIMIT_PLANE) {
		double d[3];

		d[0] = (double)m->bmax.x - m->bmin.x;
		d[1] = (double)m->bmax.y - m->bmin.y;
		d[2] = (double)m->bmax.z - m->bmin.z;
		l->dist = sqrt(dot3(d, d)) * v->limit_distance / 100.0;
		l->fit = (OpPlane*)malloc((size_t)m->tri_count * sizeof(OpPlane));
		if (l->fit == NULL) {
			return false;
		}
	}
	if (l->connected || l->mode == OP_LIMIT_PLANE) {
		l->marks = (uint8_t*)calloc((size_t)m->tri_count, 1);
		if (l->marks == NULL) {
			free(l->fit);
			l->fit = NULL;
			return false;
		}
	}
	if (l->connected && op_model_build_edges(m) < Success) {
		free(l->fit);
		free(l->marks);
		l->fit = NULL;
		l->marks = NULL;
		return false;
	}
	return true;
}

static void limit_free(Limit* l)
{
	free(l->fit);
	free(l->marks);
}

/* The pen-down pixel's triangle + 1 when it is paintable (normal into n),
 * else 0. */
static uint32_t first_touch(const OpView* v, const OpModel* m, const Rays* s, int x, int y, int mw,
							int mh, double n[3])
{
	const OpRaster* r = v->raster;
	uint32_t it;

	if (x < 0 || y < 0 || x >= mw || y >= mh || x >= r->w || y >= r->h) {
		return 0;
	}
	it = r->item[(size_t)y * (size_t)r->w + (size_t)x];
	if (it == 0 || it > m->tri_count || !tri_paintable(v, m, it, n) || !not_glancing(s, x, y, n)) {
		return 0;
	}
	return it;
}

/* The paint mask of a stroke begun at (x, y) over the pixels x0 .. x1 - 1,
 * y0 .. y1 - 1 of an mw x mh mask (the rectangle inside it): out[(py - y0)
 * * stride + px - x0] is 1 where the stroke may not paint, pixels beyond
 * the render included.  The limit's flood (connected only) goes through
 * the triangles open inside the rectangle.  hit gets the first touch,
 * invalid when the pen-down pixel is protected; the base tests are written
 * then all the same.  Returns 1, 0 when refused, or -1 out of memory
 * (nothing written, hit invalid). */
static int mask_rect(const OpView* v, OpModel* m, int x, int y, int mw, int mh, int x0, int y0,
					 int x1, int y1, OpStrokeHit* hit, uint8_t* out, size_t stride)
{
	const OpRaster* r = v->raster;
	Rays s;
	Limit l;
	uint32_t last = 0, it0;
	bool last_ok = false, last_lim = false;
	double n[3] = {0.0, 0.0, 0.0};
	int px, py;

	memset(hit, 0, sizeof(*hit));
	rays_init(&s, v);
	it0 = first_touch(v, m, &s, x, y, mw, mh, n);
	if (it0 != 0) {
		const OpTri* t = &m->tris[it0 - 1];

		memcpy(hit->normal, n, sizeof(n));
		hit_point(&s, m, t, x, y, hit->normal, hit->point);
		hit->tri = it0 - 1;
		hit->x = x;
		hit->y = y;
		hit->valid = true;
		if (!limit_init(&l, v, m, it0, hit)) {
			memset(hit, 0, sizeof(*hit));
			return -1;
		}
	} else {
		memset(&l, 0, sizeof(l));
	}
	for (py = y0; py < y1; py++) {
		uint8_t* row = out + (size_t)(py - y0) * stride;

		for (px = x0; px < x1; px++) {
			bool ok = false;

			if (px < r->w && py < r->h) {
				uint32_t it = r->item[(size_t)py * (size_t)r->w + (size_t)px];

				if (it != 0 && it <= m->tri_count) {
					if (it != last) {
						last = it;
						last_ok = tri_paintable(v, m, it, n);
						last_lim = l.mode == OP_LIMIT_OFF || (last_ok && limit_tri(&l, m, it, n));
						if (last_ok && l.mode == OP_LIMIT_PLANE && it - 1 != l.t0 &&
							(l.marks[it - 1] & LIM_FIT) == 0) {
							limit_fit(&l, &s, r, m, it, n, px, py);
						}
					}
					ok = last_ok && last_lim && not_glancing(&s, px, py, n);
					if (ok && l.mode == OP_LIMIT_PLANE && it - 1 != l.t0) {
						const OpRasterPlane* p = &r->planes[it - 1];

						ok = fabs(op_plane_at(&l.fit[it - 1], px, py) /
								  op_plane_at(&p->inv_w, px, py)) <= l.dist;
					}
					if (ok && l.connected) {
						l.marks[it - 1] |= LIM_OPEN;
					}
				}
			}
			row[px - x0] = (uint8_t)!ok;
		}
	}
	if (l.connected) {
		int w = x1 < r->w ? x1 : r->w, h = y1 < r->h ? y1 : r->h;

		if (!limit_flood(&l, m)) {
			limit_free(&l);
			memset(hit, 0, sizeof(*hit));
			return -1;
		}
		for (py = y0; py < h; py++) {
			uint8_t* row = out + (size_t)(py - y0) * stride;
			const uint32_t* items = r->item + (size_t)py * (size_t)r->w;

			for (px = x0; px < w; px++) {
				if (row[px - x0] == 0 && (l.marks[items[px] - 1] & LIM_REACHED) == 0) {
					row[px - x0] = 1;
				}
			}
		}
	}
	limit_free(&l);
	return it0 != 0;
}

bool op_paint_stroke_begin(OpView* v, OpModel* m, int x, int y, Bitmap* mask)
{
	uint8_t* bits;
	long bpr;
	int px, py, mw, mh, got;

	if (v == NULL) {
		return false;
	}
	memset(&v->hit, 0, sizeof(v->hit));
	if (m == NULL || mask == NULL || mask->bm.bp[0] == NULL || !render_ok(v, m) ||
		!active_ok(v, m)) {
		return false;
	}
	bits = mask->bm.bp[0];
	bpr = mask->bm.bpr;
	mw = mask->width;
	mh = mask->height;
	if (!keep_mask(v, mw, mh)) {
		return false;
	}
	got = mask_rect(v, m, x, y, mw, mh, 0, 0, mw, mh, &v->hit, v->stroke_mask, (size_t)mw);
	if (got < 0) {
		return false;
	}
	for (py = 0; py < mh; py++) {
		uint8_t* row = bits + (size_t)py * (size_t)bpr;
		const uint8_t* keep = v->stroke_mask + (size_t)py * (size_t)mw;

		for (px = 0; px < mw; px++) {
			if (keep[px]) {
				row[px >> 3] |= (uint8_t)(0x80 >> (px & 7));
			}
		}
	}
	return got > 0;
}

/* Brush cells up to this many are tested on the stack. */
#define BRUSH_STACK 4096

int op_paint_brush_set(const OpView* v, OpModel* m, int x, int y, const uint8_t* brush, int bw,
					   int bh, int cx, int cy, uint8_t* set)
{
	const OpRaster* r;
	uint8_t stack_mask[BRUSH_STACK];
	uint8_t* pm = stack_mask;
	OpStrokeHit hit;
	size_t cells;
	int bx0, by0, x0, y0, x1, y1, bx, by, got, count = 0;

	if (v == NULL || m == NULL || brush == NULL || set == NULL || bw <= 0 || bh <= 0) {
		return 0;
	}
	cells = (size_t)bw * (size_t)bh;
	memset(set, 0, cells);
	if (!render_ok(v, m) || !active_ok(v, m)) {
		return 0;
	}
	r = v->raster;
	/* the brush's box on the view, clipped to the render */
	bx0 = x - cx;
	by0 = y - cy;
	x0 = bx0 > 0 ? bx0 : 0;
	y0 = by0 > 0 ? by0 : 0;
	x1 = bx0 + bw < r->w ? bx0 + bw : r->w;
	y1 = by0 + bh < r->h ? by0 + bh : r->h;
	if (x0 >= x1 || y0 >= y1) {
		return 0;
	}
	if (cells > BRUSH_STACK && (pm = (uint8_t*)malloc(cells)) == NULL) {
		return 0;
	}
	got = mask_rect(v, m, x, y, r->w, r->h, x0, y0, x1, y1, &hit, pm, (size_t)bw);
	for (by = y0; got > 0 && by < y1; by++) {
		for (bx = x0; bx < x1; bx++) {
			size_t i = (size_t)(by - by0) * (size_t)bw + (size_t)(bx - bx0);

			set[i] = (uint8_t)(brush[i] != 0 &&
							   pm[(size_t)(by - y0) * (size_t)bw + (size_t)(bx - x0)] == 0);
			count += set[i];
		}
	}
	if (pm != stack_mask) {
		free(pm);
	}
	return count;
}

/*----------------------------------------------------------------------------
 * The bake
 *--------------------------------------------------------------------------*/

/* Texel coordinates this far out cannot be placed (as op_uv_texel). */
#define BAKE_LIMIT 1099511627776.0 /* 2^40 */

/* One bake's state. */
typedef struct Bake {
	OpModel* m;
	uint8_t* shadow;   /* the active texture's shadow copy */
	Rcel* texture;     /* the frame */
	uint8_t* ubits;    /* the user's mask, NULL for none */
	long ubpr;
	int uw, uh;
	bool use_mask, make_mask;
	int pad;
	int count; /* writes that changed a texel */
} Bake;

/* A footprint: corners in texel space, and T's UV triangle there. */
typedef struct Foot {
	double qx[4], qy[4];
	double tx[3], ty[3];
	uint16_t own; /* T's island + 1 */
} Foot;

static void put_texel(Bake* b, int x, int y, uint8_t ix)
{
	size_t at = (size_t)y * (size_t)b->m->tex_w + (size_t)x;
	bool in_mask = b->ubits != NULL && x < b->uw && y < b->uh;

	if (in_mask) {
		uint8_t* byte = b->ubits + (size_t)y * (size_t)b->ubpr + (size_t)(x >> 3);
		uint8_t bit = (uint8_t)(0x80 >> (x & 7));

		if (b->use_mask && (*byte & bit) != 0) {
			return;
		}
		if (b->make_mask) {
			*byte |= bit;
		}
	}
	if (pj_get_dot(b->texture, (Coor)x, (Coor)y) != ix) {
		pj_put_dot(b->texture, (Pixel)ix, (Coor)x, (Coor)y);
		b->count++;
	}
	b->shadow[at] = ix;
}

/* The corner (X, Y) of a pixel, in texel space through plane p; false
 * when it is at or behind the eye or cannot be placed. */
static bool corner(const OpRasterPlane* p, double X, double Y, double* u, double* v)
{
	double iw = p->inv_w.a * X + (p->inv_w.b * Y + p->inv_w.c);
	double rw;

	if (!(iw > 0.0) || !isfinite(iw)) {
		return false;
	}
	rw = 1.0 / iw;
	*u = (p->u_w.a * X + (p->u_w.b * Y + p->u_w.c)) * rw;
	*v = (p->v_w.a * X + (p->v_w.b * Y + p->v_w.c)) * rw;
	return fabs(*u) < BAKE_LIMIT && fabs(*v) < BAKE_LIMIT;
}

/* (px, py) is on the inner side of, or on, every edge of triangle a b c
 * (either winding); false for a triangle with no area. */
static bool in_tri(double ax, double ay, double bx, double by, double cx, double cy, double px,
				   double py)
{
	double e0 = (bx - ax) * (py - ay) - (by - ay) * (px - ax);
	double e1 = (cx - bx) * (py - by) - (cy - by) * (px - bx);
	double e2 = (ax - cx) * (py - cy) - (ay - cy) * (px - cx);
	double area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);

	if (area > 0.0) {
		return e0 >= 0.0 && e1 >= 0.0 && e2 >= 0.0;
	}
	if (area < 0.0) {
		return e0 <= 0.0 && e1 <= 0.0 && e2 <= 0.0;
	}
	return false;
}

/* Squared distance from (px, py) to the segment a b. */
static double seg_dist2(double ax, double ay, double bx, double by, double px, double py)
{
	double dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy, t = 0.0;
	double ex, ey;

	if (len2 > 0.0) {
		t = ((px - ax) * dx + (py - ay) * dy) / len2;
		t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
	}
	ex = ax + t * dx - px;
	ey = ay + t * dy - py;
	return ex * ex + ey * ey;
}

/* A texel centre (cx, cy) inside the footprint may take the stroke: inside
 * T, T's island's, or no triangle's and within the padding of T. */
static bool texel_open(const Bake* b, const Foot* f, double cx, double cy, int wx, int wy)
{
	uint16_t at;
	double d2, p2;

	if (in_tri(f->tx[0], f->ty[0], f->tx[1], f->ty[1], f->tx[2], f->ty[2], cx, cy)) {
		return true;
	}
	if (b->m->island_map == NULL) {
		return false;
	}
	at = b->m->island_map[(size_t)wy * (size_t)b->m->tex_w + (size_t)wx];
	if (at == f->own) {
		return true;
	}
	if (at != 0 || b->pad <= 0) {
		return false;
	}
	p2 = (double)b->pad * (double)b->pad;
	d2 = seg_dist2(f->tx[0], f->ty[0], f->tx[1], f->ty[1], cx, cy);
	if (d2 > p2) {
		d2 = fmin(d2, seg_dist2(f->tx[1], f->ty[1], f->tx[2], f->ty[2], cx, cy));
	}
	if (d2 > p2) {
		d2 = fmin(d2, seg_dist2(f->tx[2], f->ty[2], f->tx[0], f->ty[0], cx, cy));
	}
	return d2 <= p2;
}

/* The texel (tx, ty), unwrapped, if its centre may take the stroke. */
static void put_open_texel(Bake* b, const Foot* f, long long tx, long long ty, uint8_t ix)
{
	int wx = op_wrap(tx, b->m->tex_w), wy = op_wrap(ty, b->m->tex_h);

	if (texel_open(b, f, (double)tx + 0.5, (double)ty + 0.5, wx, wy)) {
		put_texel(b, wx, wy, ix);
	}
}

/* Every texel the texture-space segment (u0, v0) .. (u1, v1) passes
 * through (a grid walk), when it is more than a texel long: a pixel's
 * midline where the texels are thin on the screen.  There few texel
 * centres fall inside any one pixel, and the centres test alone leaves the
 * rows between them unpainted at a stroke's edges. */
static void bake_midline(Bake* b, const Foot* f, double u0, double v0, double u1, double v1,
						 uint8_t ix)
{
	double du = u1 - u0, dv = v1 - v0, nu, nv, su, sv, pull;
	long long tx, ty, ex, ey, nx, ny;
	int sx = du > 0.0 ? 1 : -1, sy = dv > 0.0 ? 1 : -1;

	if (fabs(du) <= 1.0 && fabs(dv) <= 1.0) {
		return; /* within a texel or two: the centres test covers it */
	}
	/* the ends pulled in by a ten-thousandth of a texel: an end on a grid
	 * line (a footprint edge, give or take the planes' float rounding) is
	 * not in the texel beyond it */
	pull = 1e-4 / fmax(fabs(du), fabs(dv));
	u0 += du * pull;
	v0 += dv * pull;
	u1 -= du * pull;
	v1 -= dv * pull;
	tx = (long long)floor(u0);
	ty = (long long)floor(v0);
	ex = (long long)floor(u1);
	ey = (long long)floor(v1);
	/* the grid lines crossed along each axis: the walk takes exactly these,
	 * so rounding in a near-zero du or dv never steps an axis it does not
	 * cross */
	nx = ex > tx ? ex - tx : tx - ex;
	ny = ey > ty ? ey - ty : ty - ey;
	if ((double)(nx + ny) > (double)OP_BAKE_MAX_TILES * (double)b->m->tex_w * 2.0) {
		return; /* far too minified to mean anything */
	}
	/* the segment's parameter at the next vertical and horizontal grid
	 * line, and between successive ones */
	nu = du != 0.0 ? ((double)(du > 0.0 ? tx + 1 : tx) - u0) / du : 2.0;
	nv = dv != 0.0 ? ((double)(dv > 0.0 ? ty + 1 : ty) - v0) / dv : 2.0;
	su = du != 0.0 ? fabs(1.0 / du) : 2.0;
	sv = dv != 0.0 ? fabs(1.0 / dv) : 2.0;
	put_open_texel(b, f, tx, ty, ix);
	while (nx > 0 || ny > 0) {
		if (ny == 0 || (nx > 0 && nu < nv)) {
			tx += sx;
			nu += su;
			nx--;
		} else {
			ty += sy;
			nv += sv;
			ny--;
		}
		put_open_texel(b, f, tx, ty, ix);
	}
}

/* Bake pixel (x, y), showing triangle it - 1, to index ix. */
static void bake_pixel(Bake* b, const OpRaster* r, uint32_t it, int x, int y, uint8_t ix)
{
	const OpRasterPlane* p = &r->planes[it - 1];
	const OpTri* t = &b->m->tris[it - 1];
	const OpModel* m = b->m;
	size_t i = (size_t)y * (size_t)r->w + (size_t)x;
	int sx = r->texel[i * 2], sy = r->texel[i * 2 + 1];
	Foot f;
	double minx, maxx, miny, maxy, X0 = (double)x, Y0 = (double)y, u0, v0, u1, v1;
	long long ix0, ix1, iy0, iy1, tx, ty;
	int k;

	/* the texel the pixel shows */
	if (sx != OP_RASTER_NO_TEXEL && sx < m->tex_w && sy < m->tex_h) {
		put_texel(b, sx, sy, ix);
	}
	if (!corner(p, X0, Y0, &f.qx[0], &f.qy[0]) || !corner(p, X0 + 1.0, Y0, &f.qx[1], &f.qy[1]) ||
		!corner(p, X0 + 1.0, Y0 + 1.0, &f.qx[2], &f.qy[2]) ||
		!corner(p, X0, Y0 + 1.0, &f.qx[3], &f.qy[3])) {
		return;
	}
	for (k = 0; k < 3; k++) {
		const OpUv* uv = &m->uv[t->t[k]];

		f.tx[k] = op_uv_x(uv->u, m->tex_w);
		f.ty[k] = op_uv_y(uv->v, m->tex_h);
		if (!(fabs(f.tx[k]) < BAKE_LIMIT) || !(fabs(f.ty[k]) < BAKE_LIMIT)) {
			return;
		}
	}
	f.own = (uint16_t)(t->island + 1u);
	/* the midlines, where the pixel spans more than a texel along them */
	if (corner(p, X0, Y0 + 0.5, &u0, &v0) && corner(p, X0 + 1.0, Y0 + 0.5, &u1, &v1)) {
		bake_midline(b, &f, u0, v0, u1, v1, ix);
	}
	if (corner(p, X0 + 0.5, Y0, &u0, &v0) && corner(p, X0 + 0.5, Y0 + 1.0, &u1, &v1)) {
		bake_midline(b, &f, u0, v0, u1, v1, ix);
	}
	minx = maxx = f.qx[0];
	miny = maxy = f.qy[0];
	for (k = 1; k < 4; k++) {
		minx = fmin(minx, f.qx[k]);
		maxx = fmax(maxx, f.qx[k]);
		miny = fmin(miny, f.qy[k]);
		maxy = fmax(maxy, f.qy[k]);
	}
	/* the centres x + 0.5 in minx .. maxx */
	ix0 = (long long)ceil(minx - 0.5);
	ix1 = (long long)floor(maxx - 0.5);
	iy0 = (long long)ceil(miny - 0.5);
	iy1 = (long long)floor(maxy - 0.5);
	if (ix1 < ix0 || iy1 < iy0 ||
		(double)(ix1 - ix0 + 1) * (double)(iy1 - iy0 + 1) >
			(double)OP_BAKE_MAX_TILES * (double)m->tex_w * (double)m->tex_h) {
		return;
	}
	for (ty = iy0; ty <= iy1; ty++) {
		double cy = (double)ty + 0.5;
		int wy = op_wrap(ty, m->tex_h);

		for (tx = ix0; tx <= ix1; tx++) {
			double cx = (double)tx + 0.5;
			int wx;

			if (!in_tri(f.qx[0], f.qy[0], f.qx[1], f.qy[1], f.qx[2], f.qy[2], cx, cy) &&
				!in_tri(f.qx[0], f.qy[0], f.qx[2], f.qy[2], f.qx[3], f.qy[3], cx, cy)) {
				continue;
			}
			wx = op_wrap(tx, m->tex_w);
			if (texel_open(b, &f, cx, cy, wx, wy)) {
				put_texel(b, wx, wy, ix);
			}
		}
	}
}

int op_paint_stroke_bake(OpView* v, OpModel* m, Rcel* before, Rcel* after, const Rectangle* rect,
						 Rcel* texture, Bitmap* user_mask, unsigned flags)
{
	const OpRaster* r;
	Bake b;
	Pixel *rb, *ra;
	int x0, y0, x1, y1, x, y, n;

	if (v == NULL || m == NULL || before == NULL || after == NULL || rect == NULL ||
		texture == NULL || !v->hit.valid || v->stroke_mask == NULL || !render_ok(v, m) ||
		!active_ok(v, m) || m->textures[v->active].pixels == NULL || m->tex_w <= 0 ||
		m->tex_h <= 0 || texture->width != m->tex_w || texture->height != m->tex_h) {
		return 0;
	}
	r = v->raster;
	x0 = rect->x > 0 ? rect->x : 0;
	y0 = rect->y > 0 ? rect->y : 0;
	x1 = rect->x + (int)rect->width;
	y1 = rect->y + (int)rect->height;
	x1 = x1 < r->w ? x1 : r->w;
	x1 = x1 < before->width ? x1 : before->width;
	x1 = x1 < after->width ? x1 : after->width;
	x1 = x1 < v->stroke_mask_w ? x1 : v->stroke_mask_w;
	y1 = y1 < r->h ? y1 : r->h;
	y1 = y1 < before->height ? y1 : before->height;
	y1 = y1 < after->height ? y1 : after->height;
	y1 = y1 < v->stroke_mask_h ? y1 : v->stroke_mask_h;
	if (x1 <= x0 || y1 <= y0) {
		return 0;
	}
	n = x1 - x0;
	rb = (Pixel*)malloc((size_t)n * 2);
	if (rb == NULL) {
		return 0;
	}
	ra = rb + n;
	memset(&b, 0, sizeof(b));
	b.m = m;
	b.shadow = m->textures[v->active].pixels;
	b.texture = texture;
	b.use_mask = (flags & SMODE_BAKE_USE_MASK) != 0;
	b.make_mask = (flags & SMODE_BAKE_MAKE_MASK) != 0;
	if (user_mask != NULL && user_mask->bm.bp[0] != NULL && (b.use_mask || b.make_mask)) {
		b.ubits = user_mask->bm.bp[0];
		b.ubpr = user_mask->bm.bpr;
		b.uw = user_mask->width;
		b.uh = user_mask->height;
	}
	b.pad = v->seam_padding < 0 ? 0
								: (v->seam_padding > OP_SEAM_PADDING_MAX ? OP_SEAM_PADDING_MAX
																		 : v->seam_padding);
	for (y = y0; y < y1; y++) {
		const uint8_t* protect = v->stroke_mask + (size_t)y * (size_t)v->stroke_mask_w;
		const uint32_t* items = r->item + (size_t)y * (size_t)r->w;

		pj_get_hseg((Raster*)before, rb, (Coor)x0, (Coor)y, (Ucoor)n);
		pj_get_hseg((Raster*)after, ra, (Coor)x0, (Coor)y, (Ucoor)n);
		for (x = x0; x < x1; x++) {
			uint32_t it = items[x];
			const OpRasterPlane* p;
			const OpTri* t;

			if (ra[x - x0] == rb[x - x0] || protect[x] != 0 || it == 0 || it > m->tri_count) {
				continue;
			}
			p = &r->planes[it - 1];
			t = &m->tris[it - 1];
			/* the mask has these covered; the bake does not lean on it */
			if (!p->valid || p->texture != v->active || t->t[0] >= m->uv_count ||
				t->t[1] >= m->uv_count || t->t[2] >= m->uv_count) {
				continue;
			}
			bake_pixel(&b, r, it, x, y, (uint8_t)ra[x - x0]);
		}
	}
	free(rb);
	return b.count;
}

/*----------------------------------------------------------------------------
 * Colour pick and the texel-size brush
 *--------------------------------------------------------------------------*/

int op_paint_pick_index(const OpView* v, const OpModel* m, int x, int y)
{
	const OpRaster* r;
	const OpRasterPlane* p;
	const OpTri* t;
	size_t i;
	uint32_t it, rgb = OP_NO_UV_RGB;
	int tx, ty;

	if (v == NULL || m == NULL || !render_ok(v, m) || !active_ok(v, m)) {
		return -1;
	}
	r = v->raster;
	if (x < 0 || y < 0 || x >= r->w || y >= r->h) {
		return -1;
	}
	i = (size_t)y * (size_t)r->w + (size_t)x;
	it = r->item[i];
	if (it == 0 || it > m->tri_count) {
		return -1;
	}
	/* what the index image holds there (model_index) */
	p = &r->planes[it - 1];
	t = &m->tris[it - 1];
	tx = r->texel[i * 2];
	ty = r->texel[i * 2 + 1];
	if (p->texture >= 0 && p->texture < m->texture_count && tx != OP_RASTER_NO_TEXEL &&
		tx < m->tex_w && ty < m->tex_h && m->textures[p->texture].pixels != NULL) {
		const OpTexture* tex = &m->textures[p->texture];
		uint8_t ix = tex->pixels[(size_t)ty * (size_t)m->tex_w + (size_t)tx];

		return p->texture == v->active ? ix : tex->to_active[ix];
	}
	/* a flat face: the active palette's closest to its colour */
	if (t->material < m->material_count && t->t[0] < m->uv_count && t->t[1] < m->uv_count &&
		t->t[2] < m->uv_count) {
		OpTri mt;

		memset(&mt, 0, sizeof(mt));
		mt.material = t->material;
		rgb = op_raster_flat_rgb(m, &mt);
	}
	return closest_in(m->textures[v->active].pal, (int)((rgb >> 16) & 255), (int)((rgb >> 8) & 255),
					  (int)(rgb & 255));
}

double op_paint_pixels_per_texel(const OpView* v, const OpModel* m, int x, int y)
{
	const OpRaster* r;
	const OpRasterPlane* p;
	uint32_t it;
	double qx[4], qy[4], area;
	int k;

	if (v == NULL || m == NULL || !v->texel_brush || !render_ok(v, m) || !active_ok(v, m)) {
		return 0.0;
	}
	r = v->raster;
	if (x < 0 || y < 0 || x >= r->w || y >= r->h) {
		return 0.0;
	}
	it = r->item[(size_t)y * (size_t)r->w + (size_t)x];
	if (it == 0 || it > m->tri_count) {
		return 0.0;
	}
	p = &r->planes[it - 1];
	if (!p->valid || p->texture != v->active) {
		return 0.0;
	}
	/* the pixel's footprint in texel space: its area is texels per pixel */
	if (!corner(p, (double)x, (double)y, &qx[0], &qy[0]) ||
		!corner(p, (double)x + 1.0, (double)y, &qx[1], &qy[1]) ||
		!corner(p, (double)x + 1.0, (double)y + 1.0, &qx[2], &qy[2]) ||
		!corner(p, (double)x, (double)y + 1.0, &qx[3], &qy[3])) {
		return 0.0;
	}
	area = 0.0;
	for (k = 0; k < 4; k++) {
		int n = (k + 1) & 3;

		area += qx[k] * qy[n] - qx[n] * qy[k];
	}
	area = fabs(area) * 0.5;
	if (!(area > 0.0) || !isfinite(area)) {
		return 0.0;
	}
	return 1.0 / sqrt(area);
}
