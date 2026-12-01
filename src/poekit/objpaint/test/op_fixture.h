/* op_fixture.h - small texture and model files for objpaint's tests, written
 * with stdio so the module's unit tests and the host-side smoke test make
 * the same files.
 *
 * - op_fixture_tga: w x h, 32-bit truecolour, opaque; texel (x, y), rows
 *   from the top, is op_fixture_tga_rgb(x, y).
 * - op_fixture_bmp: w x h, 8-bit indexed with 16 palette entries; texel
 *   (x, y) is index op_fixture_bmp_index(x, y), entry i is
 *   op_fixture_bmp_pal(i).
 * - op_fixture_model: a unit quad of two triangles with UVs over all of
 *   0..1; the first uses material A, the second B; the MTL maps A's and B's
 *   map_Kd to the files named (no map line for a NULL name). */
#ifndef OP_FIXTURE_H
#define OP_FIXTURE_H

#include <stdio.h>

static inline unsigned long op_fixture_tga_rgb(int x, int y)
{
	return ((unsigned long)(x * 30 + 10) << 16) | ((unsigned long)(y * 40 + 5) << 8) | 100ul;
}

static inline int op_fixture_bmp_index(int x, int y)
{
	return (x + 3 * y) % 16;
}

static inline unsigned long op_fixture_bmp_pal(int i)
{
	return ((unsigned long)(i * 16) << 16) | ((unsigned long)(255 - i * 16) << 8) |
		   (unsigned long)(i * 7);
}

static inline void op_fixture_put16(FILE* f, unsigned v)
{
	fputc((int)(v & 0xff), f);
	fputc((int)((v >> 8) & 0xff), f);
}

static inline void op_fixture_put32(FILE* f, unsigned long v)
{
	op_fixture_put16(f, (unsigned)(v & 0xffff));
	op_fixture_put16(f, (unsigned)((v >> 16) & 0xffff));
}

static inline int op_fixture_tga(const char* path, int w, int h)
{
	FILE* f = fopen(path, "wb");
	int x, y;

	if (f == NULL) {
		return -1;
	}
	fputc(0, f);
	fputc(0, f);
	fputc(2, f); /* uncompressed truecolour */
	fwrite("\0\0\0\0\0", 1, 5, f);
	op_fixture_put16(f, 0);
	op_fixture_put16(f, 0);
	op_fixture_put16(f, (unsigned)w);
	op_fixture_put16(f, (unsigned)h);
	fputc(32, f);
	fputc(0x28, f); /* top-left origin, 8 alpha bits */
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			unsigned long c = op_fixture_tga_rgb(x, y);

			fputc((int)(c & 0xff), f);
			fputc((int)((c >> 8) & 0xff), f);
			fputc((int)((c >> 16) & 0xff), f);
			fputc(255, f);
		}
	}
	return fclose(f) == 0 ? 0 : -1;
}

static inline int op_fixture_bmp(const char* path, int w, int h)
{
	FILE* f = fopen(path, "wb");
	unsigned long stride = (((unsigned long)w * 8 + 31) / 32) * 4;
	unsigned long off = 14 + 40 + 16 * 4;
	int i, x, y;

	if (f == NULL) {
		return -1;
	}
	fwrite("BM", 1, 2, f);
	op_fixture_put32(f, off + stride * (unsigned long)h);
	op_fixture_put32(f, 0);
	op_fixture_put32(f, off);
	op_fixture_put32(f, 40);
	op_fixture_put32(f, (unsigned long)w);
	op_fixture_put32(f, (unsigned long)h); /* bottom-up */
	op_fixture_put16(f, 1);
	op_fixture_put16(f, 8);
	op_fixture_put32(f, 0);
	op_fixture_put32(f, stride * (unsigned long)h);
	op_fixture_put32(f, 2835);
	op_fixture_put32(f, 2835);
	op_fixture_put32(f, 16);
	op_fixture_put32(f, 0);
	for (i = 0; i < 16; i++) {
		unsigned long c = op_fixture_bmp_pal(i);

		fputc((int)(c & 0xff), f);
		fputc((int)((c >> 8) & 0xff), f);
		fputc((int)((c >> 16) & 0xff), f);
		fputc(0, f);
	}
	for (y = h - 1; y >= 0; y--) {
		for (x = 0; x < (int)stride; x++) {
			fputc(x < w ? op_fixture_bmp_index(x, y) : 0, f);
		}
	}
	return fclose(f) == 0 ? 0 : -1;
}

static inline int op_fixture_text(const char* path, const char* text)
{
	FILE* f = fopen(path, "wb");

	if (f == NULL) {
		return -1;
	}
	fputs(text, f);
	return fclose(f) == 0 ? 0 : -1;
}

/* dir/quad.obj and dir/quad.mtl; map_a and map_b may be NULL. */
static inline int op_fixture_model(const char* dir, const char* map_a, const char* map_b)
{
	char path[1024];
	char mtl[1024];

	snprintf(path, sizeof(path), "%s/quad.obj", dir);
	if (op_fixture_text(path,
						"mtllib quad.mtl\n"
						"v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
						"vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
						"o quad\n"
						"usemtl A\nf 1/1 2/2 3/3\n"
						"usemtl B\nf 1/1 3/3 4/4\n") < 0) {
		return -1;
	}
	snprintf(mtl, sizeof(mtl), "newmtl A\nKd 1 0 0\n%s%s%snewmtl B\nKd 0 1 0\n%s%s%s",
			 map_a != NULL ? "map_Kd " : "", map_a != NULL ? map_a : "", map_a != NULL ? "\n" : "",
			 map_b != NULL ? "map_Kd " : "", map_b != NULL ? map_b : "", map_b != NULL ? "\n" : "");
	snprintf(path, sizeof(path), "%s/quad.mtl", dir);
	return op_fixture_text(path, mtl);
}

#endif /* OP_FIXTURE_H */
