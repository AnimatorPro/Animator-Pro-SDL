/* op_fixture.h - small texture and model files for objpaint's tests, written
 * with stdio so the module's unit tests and the host-side smoke test make
 * the same files.
 *
 * - op_fixture_tga: w x h, 32-bit truecolour, opaque; texel (x, y), rows
 *   from the top, is op_fixture_tga_rgb(x, y).
 * - op_fixture_bmp: w x h, 8-bit indexed with 16 palette entries; texel
 *   (x, y) is index op_fixture_bmp_index(x, y), entry i is
 *   op_fixture_bmp_pal(i).
 * - op_fixture_png: w x h, 8-bit indexed PNG with the BMP's 16 entries and
 *   indices (op_fixture_bmp_index, op_fixture_bmp_pal), stored uncompressed.
 * - op_fixture_pcx: w x h, 8-bit PCX with the BMP's indices and its 16
 *   entries at the start of the 256-entry palette (the rest black).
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

static inline unsigned long op_fixture_crc(unsigned long crc, const unsigned char* p, size_t n)
{
	size_t i;
	int k;

	crc ^= 0xfffffffful;
	for (i = 0; i < n; i++) {
		crc ^= p[i];
		for (k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xedb88320ul & (0ul - (crc & 1ul)));
		}
	}
	return crc ^ 0xfffffffful;
}

static inline void op_fixture_be32(unsigned char* p, unsigned long v)
{
	p[0] = (unsigned char)((v >> 24) & 0xff);
	p[1] = (unsigned char)((v >> 16) & 0xff);
	p[2] = (unsigned char)((v >> 8) & 0xff);
	p[3] = (unsigned char)(v & 0xff);
}

/* One PNG chunk: length, type, data, CRC over type and data. */
static inline void op_fixture_chunk(FILE* f, const char* type, const unsigned char* data,
									size_t n)
{
	unsigned char b[4];
	unsigned long crc = op_fixture_crc(0, (const unsigned char*)type, 4);

	crc = op_fixture_crc(crc, data, n);
	op_fixture_be32(b, (unsigned long)n);
	fwrite(b, 1, 4, f);
	fwrite(type, 1, 4, f);
	if (n > 0) {
		fwrite(data, 1, n, f);
	}
	op_fixture_be32(b, crc);
	fwrite(b, 1, 4, f);
}

static inline int op_fixture_png(const char* path, int w, int h)
{
	static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	unsigned char ihdr[13];
	unsigned char plte[16 * 3];
	unsigned char idat[2 + 5 + 4096 + 4];
	size_t raw = (size_t)(w + 1) * (size_t)h;
	size_t o = 0;
	unsigned long a = 1, b = 0;
	FILE* f;
	int i, x, y;

	if (raw > 4096) {
		return -1;
	}
	f = fopen(path, "wb");
	if (f == NULL) {
		return -1;
	}
	fwrite(sig, 1, 8, f);
	op_fixture_be32(ihdr, (unsigned long)w);
	op_fixture_be32(ihdr + 4, (unsigned long)h);
	ihdr[8] = 8;  /* bit depth */
	ihdr[9] = 3;  /* indexed */
	ihdr[10] = 0;
	ihdr[11] = 0;
	ihdr[12] = 0;
	op_fixture_chunk(f, "IHDR", ihdr, 13);
	for (i = 0; i < 16; i++) {
		unsigned long c = op_fixture_bmp_pal(i);

		plte[i * 3] = (unsigned char)((c >> 16) & 0xff);
		plte[i * 3 + 1] = (unsigned char)((c >> 8) & 0xff);
		plte[i * 3 + 2] = (unsigned char)(c & 0xff);
	}
	op_fixture_chunk(f, "PLTE", plte, sizeof(plte));
	/* zlib: one stored block */
	idat[o++] = 0x78;
	idat[o++] = 0x01;
	idat[o++] = 0x01;
	idat[o++] = (unsigned char)(raw & 0xff);
	idat[o++] = (unsigned char)((raw >> 8) & 0xff);
	idat[o++] = (unsigned char)(~raw & 0xff);
	idat[o++] = (unsigned char)((~raw >> 8) & 0xff);
	for (y = 0; y < h; y++) {
		for (x = -1; x < w; x++) {
			unsigned char v = (unsigned char)(x < 0 ? 0 : op_fixture_bmp_index(x, y));

			idat[o++] = v;
			a = (a + v) % 65521ul;
			b = (b + a) % 65521ul;
		}
	}
	op_fixture_be32(idat + o, (b << 16) | a);
	o += 4;
	op_fixture_chunk(f, "IDAT", idat, o);
	op_fixture_chunk(f, "IEND", NULL, 0);
	return fclose(f) == 0 ? 0 : -1;
}

static inline int op_fixture_pcx(const char* path, int w, int h)
{
	FILE* f = fopen(path, "wb");
	int bpl = (w + 1) & ~1; /* bytes per line are even */
	int i, x, y;

	if (f == NULL) {
		return -1;
	}
	fputc(10, f); /* magic */
	fputc(5, f);  /* version */
	fputc(1, f);  /* run-length encoded */
	fputc(8, f);  /* bits per pixel */
	op_fixture_put16(f, 0);
	op_fixture_put16(f, 0);
	op_fixture_put16(f, (unsigned)(w - 1));
	op_fixture_put16(f, (unsigned)(h - 1));
	op_fixture_put16(f, 72);
	op_fixture_put16(f, 72);
	for (i = 0; i < 48 + 1; i++) { /* 16-colour palette, reserved */
		fputc(0, f);
	}
	fputc(1, f); /* planes */
	op_fixture_put16(f, (unsigned)bpl);
	op_fixture_put16(f, 1); /* colour palette */
	for (i = 0; i < 58; i++) {
		fputc(0, f);
	}
	for (y = 0; y < h; y++) {
		for (x = 0; x < bpl; x++) {
			int v = x < w ? op_fixture_bmp_index(x, y) : 0;

			fputc(0xC1, f); /* a run of one, which any value may use */
			fputc(v, f);
		}
	}
	fputc(12, f);
	for (i = 0; i < 256; i++) {
		unsigned long c = i < 16 ? op_fixture_bmp_pal(i) : 0;

		fputc((int)((c >> 16) & 0xff), f);
		fputc((int)((c >> 8) & 0xff), f);
		fputc((int)(c & 0xff), f);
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
