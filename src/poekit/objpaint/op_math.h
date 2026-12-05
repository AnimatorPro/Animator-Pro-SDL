/* op_math.h - objpaint.poe: small vector helpers and the UV to texel
 * mapping shared by the island map, the renderer and the bake. */
#ifndef OP_MATH_H
#define OP_MATH_H

#include <math.h>

typedef struct {
	float x, y, z;
} OpVec3;

typedef struct {
	float u, v;
} OpUv;

static inline OpVec3 op_v3(float x, float y, float z)
{
	OpVec3 r;

	r.x = x;
	r.y = y;
	r.z = z;
	return r;
}

static inline OpVec3 op_v3_sub(OpVec3 a, OpVec3 b)
{
	return op_v3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline OpVec3 op_v3_cross(OpVec3 a, OpVec3 b)
{
	return op_v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static inline float op_v3_dot(OpVec3 a, OpVec3 b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

/* a / |a|, or the zero vector when a has no length. */
static inline OpVec3 op_v3_normalize(OpVec3 a)
{
	double len = sqrt((double)a.x * a.x + (double)a.y * a.y + (double)a.z * a.z);

	if (!(len > 0.0) || !isfinite(len)) {
		return op_v3(0.0f, 0.0f, 0.0f);
	}
	return op_v3((float)(a.x / len), (float)(a.y / len), (float)(a.z / len));
}

static inline OpVec3 op_v3_min(OpVec3 a, OpVec3 b)
{
	return op_v3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z);
}

static inline OpVec3 op_v3_max(OpVec3 a, OpVec3 b)
{
	return op_v3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z);
}

/* A UV in texel space, before wrapping: x = u * w, y = (1 - v) * h.  v is
 * flipped because texel rows count from the top and v from the bottom. */
static inline double op_uv_x(float u, int w)
{
	return (double)u * (double)w;
}

static inline double op_uv_y(float v, int h)
{
	return (1.0 - (double)v) * (double)h;
}

/* i wrapped into 0 .. n-1 (n > 0); UVs outside 0..1 repeat. */
static inline int op_wrap(long long i, int n)
{
	long long r = i % (long long)n;

	return (int)(r < 0 ? r + n : r);
}

/* The texel a UV lands on in a w x h texture, wrapped.  Coordinates too large
 * to place (|x| beyond 2^40) land on texel 0. */
static inline void op_uv_texel(float u, float v, int w, int h, int* tx, int* ty)
{
	double x = floor(op_uv_x(u, w));
	double y = floor(op_uv_y(v, h));
	const double lim = 1099511627776.0; /* 2^40 */

	*tx = (x > -lim && x < lim) ? op_wrap((long long)x, w) : 0;
	*ty = (y > -lim && y < lim) ? op_wrap((long long)y, h) : 0;
}

#endif /* OP_MATH_H */
