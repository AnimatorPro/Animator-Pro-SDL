/* op_island.c - objpaint.poe: UV islands and the texel island map.
 *
 * Triangles sharing a UV edge belong to one island.  A UV edge is shared when
 * both ends have the same UV coordinates, whether or not the file reused the
 * vt index, so exporters that duplicate vt lines still give whole islands.
 * The map is built once the texture size is known: every UV triangle is
 * rasterized conservatively (each texel its area overlaps), with UVs wrapped
 * and v flipped as in op_math.h. */
#include "op_model.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	float u, v;
	uint32_t ix;
} UvKey;

typedef struct {
	uint32_t a, b; /* canonical UV ids, a < b */
	uint32_t tri;
} Edge;

static int cmp_uv(const void* pa, const void* pb)
{
	const UvKey* a = (const UvKey*)pa;
	const UvKey* b = (const UvKey*)pb;

	if (a->u != b->u) {
		return a->u < b->u ? -1 : 1;
	}
	if (a->v != b->v) {
		return a->v < b->v ? -1 : 1;
	}
	return a->ix < b->ix ? -1 : (a->ix > b->ix ? 1 : 0);
}

static int cmp_edge(const void* pa, const void* pb)
{
	const Edge* a = (const Edge*)pa;
	const Edge* b = (const Edge*)pb;

	if (a->a != b->a) {
		return a->a < b->a ? -1 : 1;
	}
	if (a->b != b->b) {
		return a->b < b->b ? -1 : 1;
	}
	return a->tri < b->tri ? -1 : (a->tri > b->tri ? 1 : 0);
}

static uint32_t find_root(uint32_t* parent, uint32_t i)
{
	uint32_t r = i;

	while (parent[r] != r) {
		r = parent[r];
	}
	while (parent[i] != r) { /* path compression */
		uint32_t next = parent[i];

		parent[i] = r;
		i = next;
	}
	return r;
}

static void unite(uint32_t* parent, uint32_t a, uint32_t b)
{
	a = find_root(parent, a);
	b = find_root(parent, b);
	if (a != b) {
		/* the earlier triangle is the root, so ids follow file order */
		if (a < b) {
			parent[b] = a;
		} else {
			parent[a] = b;
		}
	}
}

/* n * elem bytes, or NULL when that does not fit a size_t or memory. */
static void* alloc_array(size_t n, size_t elem)
{
	if (n == 0) {
		n = 1;
	}
	if (n > SIZE_MAX / elem) {
		return NULL;
	}
	return malloc(n * elem);
}

Errcode op_model_label_islands(OpModel* m)
{
	UvKey* keys = NULL;
	uint32_t* canon = NULL;
	uint32_t* parent = NULL;
	Edge* edges = NULL;
	size_t edge_count = 0;
	uint32_t i;
	uint32_t ids = 0;
	Errcode err = Err_no_memory;

	m->island_count = 0;
	keys = (UvKey*)alloc_array(m->uv_count, sizeof(UvKey));
	canon = (uint32_t*)alloc_array(m->uv_count, sizeof(uint32_t));
	parent = (uint32_t*)alloc_array(m->tri_count, sizeof(uint32_t));
	edges = (Edge*)alloc_array(m->tri_count, 3 * sizeof(Edge)); /* three per triangle */
	if (keys == NULL || canon == NULL || parent == NULL || edges == NULL) {
		goto done;
	}
	/* One id per distinct UV coordinate. */
	for (i = 0; i < m->uv_count; i++) {
		keys[i].u = m->uv[i].u + 0.0f; /* -0 == 0 */
		keys[i].v = m->uv[i].v + 0.0f;
		keys[i].ix = i;
	}
	qsort(keys, m->uv_count, sizeof(UvKey), cmp_uv);
	for (i = 0; i < m->uv_count; i++) {
		bool same = i > 0 && keys[i].u == keys[i - 1].u && keys[i].v == keys[i - 1].v;

		canon[keys[i].ix] = same ? canon[keys[i - 1].ix] : keys[i].ix;
	}
	for (i = 0; i < m->tri_count; i++) {
		const OpTri* tri = &m->tris[i];
		int k;

		parent[i] = i;
		if (tri->t[0] == OP_NO_UV) {
			continue;
		}
		for (k = 0; k < 3; k++) {
			uint32_t a = canon[tri->t[k]];
			uint32_t b = canon[tri->t[(k + 1) % 3]];

			if (a == b) {
				continue;
			}
			edges[edge_count].a = a < b ? a : b;
			edges[edge_count].b = a < b ? b : a;
			edges[edge_count].tri = i;
			edge_count++;
		}
	}
	qsort(edges, edge_count, sizeof(Edge), cmp_edge);
	for (i = 1; i < edge_count; i++) {
		if (edges[i].a == edges[i - 1].a && edges[i].b == edges[i - 1].b) {
			unite(parent, edges[i].tri, edges[i - 1].tri);
		}
	}
	/* Number the islands in file order; canon is reused as root -> id. */
	free(canon);
	canon = (uint32_t*)alloc_array(m->tri_count, sizeof(uint32_t));
	if (canon == NULL) {
		goto done;
	}
	for (i = 0; i < m->tri_count; i++) {
		canon[i] = UINT32_MAX;
	}
	for (i = 0; i < m->tri_count; i++) {
		OpTri* tri = &m->tris[i];
		uint32_t r;

		if (tri->t[0] == OP_NO_UV) {
			tri->island = OP_NO_ISLAND;
			continue;
		}
		r = find_root(parent, i);
		if (canon[r] == UINT32_MAX) {
			/* past the last id, islands share it */
			canon[r] = ids < OP_MAX_ISLANDS - 1 ? ids++ : OP_MAX_ISLANDS - 2;
		}
		tri->island = (uint16_t)canon[r];
	}
	m->island_count = (uint16_t)ids;
	err = Success;
done:
	free(keys);
	free(canon);
	free(parent);
	free(edges);
	return err;
}

/* A triangle's bounding box covers more than this many textures: it is
 * treated as covering every texel, which bounds the work for absurd UVs. */
#define HUGE_TILES 16.0

static void mark(uint16_t* map, int w, int h, long long x, long long y, uint16_t label)
{
	size_t at = (size_t)op_wrap(y, h) * (size_t)w + (size_t)op_wrap(x, w);

	if (map[at] == 0) {
		map[at] = label;
	}
}

static void raster_tri(OpModel* m, const OpTri* tri, uint16_t* map, int w, int h)
{
	double px[3];
	double py[3];
	double area2;
	double s;
	double minx, maxx, miny, maxy;
	double ea[3], eb[3], ec[3];
	long long x0, x1, y0, y1, x, y;
	uint16_t label = (uint16_t)(tri->island + 1);
	int k;

	for (k = 0; k < 3; k++) {
		const OpUv* uv = &m->uv[tri->t[k]];

		px[k] = op_uv_x(uv->u, w);
		py[k] = op_uv_y(uv->v, h);
		if (!(fabs(px[k]) < 1e12) || !(fabs(py[k]) < 1e12)) {
			return;
		}
	}
	area2 = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]);
	if (area2 == 0.0) {
		return;
	}
	s = area2 > 0.0 ? 1.0 : -1.0;
	minx = fmin(px[0], fmin(px[1], px[2]));
	maxx = fmax(px[0], fmax(px[1], px[2]));
	miny = fmin(py[0], fmin(py[1], py[2]));
	maxy = fmax(py[0], fmax(py[1], py[2]));
	x0 = (long long)floor(minx);
	x1 = (long long)ceil(maxx) - 1;
	y0 = (long long)floor(miny);
	y1 = (long long)ceil(maxy) - 1;
	if (x1 < x0 || y1 < y0) {
		return;
	}
	if ((double)(x1 - x0 + 1) * (double)(y1 - y0 + 1) > HUGE_TILES * w * h) {
		x0 = 0;
		x1 = w - 1;
		y0 = 0;
		y1 = h - 1;
		for (y = y0; y <= y1; y++) {
			for (x = x0; x <= x1; x++) {
				mark(map, w, h, x, y, label);
			}
		}
		return;
	}
	/* E_k(x, y) = ea x + eb y + ec, positive inside, for edge k -> k+1. */
	for (k = 0; k < 3; k++) {
		int j = (k + 1) % 3;

		ea[k] = -s * (py[j] - py[k]);
		eb[k] = s * (px[j] - px[k]);
		ec[k] = -(ea[k] * px[k] + eb[k] * py[k]);
	}
	for (y = y0; y <= y1; y++) {
		for (x = x0; x <= x1; x++) {
			bool inside = true;

			/* the texel square [x, x+1] x [y, y+1] reaches inside every edge */
			for (k = 0; k < 3 && inside; k++) {
				double cx = (double)x + (ea[k] > 0.0 ? 1.0 : 0.0);
				double cy = (double)y + (eb[k] > 0.0 ? 1.0 : 0.0);

				inside = ea[k] * cx + eb[k] * cy + ec[k] > 0.0;
			}
			if (inside) {
				mark(map, w, h, x, y, label);
			}
		}
	}
}

Errcode op_model_build_island_map(OpModel* m, int w, int h)
{
	uint16_t* map;
	uint32_t i;

	if (w < 1 || h < 1 || w > OP_MAX_TEX_SIDE || h > OP_MAX_TEX_SIDE) {
		return Err_range;
	}
	map = (uint16_t*)calloc((size_t)w * (size_t)h, sizeof(uint16_t));
	if (map == NULL) {
		return Err_no_memory;
	}
	for (i = 0; i < m->tri_count; i++) {
		const OpTri* tri = &m->tris[i];

		if (tri->t[0] != OP_NO_UV && tri->island != OP_NO_ISLAND) {
			raster_tri(m, tri, map, w, h);
		}
	}
	free(m->island_map);
	m->island_map = map;
	m->tex_w = w;
	m->tex_h = h;
	return Success;
}

int op_model_island_at(const OpModel* m, int x, int y)
{
	if (m->island_map == NULL || x < 0 || y < 0 || x >= m->tex_w || y >= m->tex_h) {
		return 0;
	}
	return m->island_map[(size_t)y * (size_t)m->tex_w + (size_t)x];
}
