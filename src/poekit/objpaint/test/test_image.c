/* test_image.c - texture decoding: truecolour through stb_image, indexed
 * formats read index-exact, header-only sizes, and failures.
 *
 * Every fixture is written by the tests into OBJPAINT_TEST_DIR (under the
 * build tree): PNG, GIF, BMP, PCX, TGA and PSD by small writers here, JPEG by
 * stb_image_write.  The indexed fixtures use palettes with repeated colours,
 * so an index that went through RGB and back would come out different. */
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir_raw(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir_raw(p) mkdir(p, 0777)
#endif

#include "op_file.h"
#include "op_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244 4245 4456 4457 4505 4701 4703 4996)
#endif
#include "stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

#ifndef OBJPAINT_TEST_DIR
#define OBJPAINT_TEST_DIR "objpaint_test_files"
#endif

int test_image_run(void);

static OpImage img;
static char msg[OP_IMAGE_MSG_SIZE];

/*----------------------------------------------------------------------------
 * A growable byte buffer and file helpers
 *--------------------------------------------------------------------------*/

typedef struct Buf {
	uint8_t* p;
	size_t n, cap;
} Buf;

static void put_bytes(Buf* b, const void* data, size_t n)
{
	if (b->n + n > b->cap) {
		size_t cap = b->cap ? b->cap : 256;

		while (cap < b->n + n) {
			cap *= 2;
		}
		b->p = (uint8_t*)realloc(b->p, cap);
		b->cap = cap;
	}
	memcpy(b->p + b->n, data, n);
	b->n += n;
}

static void put8(Buf* b, unsigned v)
{
	uint8_t c = (uint8_t)v;

	put_bytes(b, &c, 1);
}

static void put16le(Buf* b, unsigned v)
{
	put8(b, v & 0xff);
	put8(b, (v >> 8) & 0xff);
}

static void put32le(Buf* b, uint32_t v)
{
	put16le(b, v & 0xffff);
	put16le(b, v >> 16);
}

static void put16be(Buf* b, unsigned v)
{
	put8(b, (v >> 8) & 0xff);
	put8(b, v & 0xff);
}

static void put32be(Buf* b, uint32_t v)
{
	put16be(b, v >> 16);
	put16be(b, v & 0xffff);
}

static void buf_free(Buf* b)
{
	free(b->p);
	memset(b, 0, sizeof(*b));
}

static const char* at(const char* rel)
{
	static char buf[4][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 4;
	snprintf(b, sizeof(buf[0]), "%s/%s", OBJPAINT_TEST_DIR, rel);
	return b;
}

static void save(const char* rel, const Buf* b)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	op_file_write(at(rel), b->p, b->n);
}

static Errcode load(const char* rel)
{
	return op_image_load(&img, at(rel), msg, sizeof(msg));
}

static void image_setup(void)
{
	op_image_init(&img);
	msg[0] = '\0';
	make_dir_raw(OBJPAINT_TEST_DIR);
}

static void image_teardown(void)
{
	op_image_free(&img);
}

/*----------------------------------------------------------------------------
 * Test pictures
 *--------------------------------------------------------------------------*/

/* A palette of n entries in which entry i and entry i + n/2 are the same
 * colour, so indices cannot be recovered from colours. */
static void dup_palette(uint8_t pal[256][3], int n)
{
	int i;

	memset(pal, 0, 256 * 3);
	for (i = 0; i < n; i++) {
		int k = i % (n / 2 > 0 ? n / 2 : 1);

		pal[i][0] = (uint8_t)(k * 37 + 1);
		pal[i][1] = (uint8_t)(k * 91 + 2);
		pal[i][2] = (uint8_t)(k * 53 + 3);
	}
}

/* Indices 0 .. n-1 in a pattern that uses every entry and differs row to
 * row. */
static uint8_t* index_pattern(int w, int h, int n)
{
	uint8_t* px = (uint8_t*)malloc((size_t)w * h);
	int x, y;

	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			px[y * w + x] = (uint8_t)((x * 7 + y * 13 + (x * y) / 3) % n);
		}
	}
	return px;
}

static uint32_t rng_state = 12345;

static uint32_t rng(void)
{
	rng_state = rng_state * 1103515245u + 12345u;
	return rng_state >> 8;
}

/*----------------------------------------------------------------------------
 * PNG writer
 *--------------------------------------------------------------------------*/

static uint32_t crc_table[256];

static uint32_t crc32_of(const uint8_t* p, size_t n)
{
	uint32_t c = 0xffffffffu;
	size_t i;

	if (crc_table[1] == 0) {
		uint32_t k, j;

		for (k = 0; k < 256; k++) {
			uint32_t v = k;

			for (j = 0; j < 8; j++) {
				v = (v & 1) ? 0xedb88320u ^ (v >> 1) : v >> 1;
			}
			crc_table[k] = v;
		}
	}
	for (i = 0; i < n; i++) {
		c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
	}
	return c ^ 0xffffffffu;
}

static void png_chunk(Buf* b, const char* type, const uint8_t* data, size_t n)
{
	Buf c = {0};

	put32be(b, (uint32_t)n);
	put_bytes(&c, type, 4);
	if (n > 0) {
		put_bytes(&c, data, n);
	}
	put_bytes(b, c.p, c.n);
	put32be(b, crc32_of(c.p, c.n));
	buf_free(&c);
}

static int paeth_pred(int a, int b, int c)
{
	int p = a + b - c;
	int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);

	if (pa <= pb && pa <= pc) {
		return a;
	}
	return pb <= pc ? b : c;
}

/* Append rows of stride bytes (bpp bytes per filter unit), each filtered
 * with type (row + first_filter) % 5. */
static void png_filter_rows(Buf* out, const uint8_t* rows, int h, size_t stride, int bpp,
							int first_filter)
{
	int y;
	size_t x;

	for (y = 0; y < h; y++) {
		const uint8_t* cur = rows + y * stride;
		const uint8_t* prev = y > 0 ? cur - stride : NULL;
		int type = (y + first_filter) % 5;

		put8(out, (unsigned)type);
		for (x = 0; x < stride; x++) {
			int a = x >= (size_t)bpp ? cur[x - bpp] : 0;
			int b = prev ? prev[x] : 0;
			int c = (prev && x >= (size_t)bpp) ? prev[x - bpp] : 0;
			int pred = 0;

			switch (type) {
			case 1:
				pred = a;
				break;
			case 2:
				pred = b;
				break;
			case 3:
				pred = (a + b) >> 1;
				break;
			case 4:
				pred = paeth_pred(a, b, c);
				break;
			}
			put8(out, (uint8_t)(cur[x] - pred));
		}
	}
}

/* Pack w indices of depth bits into a row. */
static void pack_row(uint8_t* dst, const uint8_t* src, int w, int depth)
{
	int x;

	memset(dst, 0, ((size_t)w * depth + 7) / 8);
	for (x = 0; x < w; x++) {
		size_t bit = (size_t)x * depth;

		dst[bit / 8] |= (uint8_t)(src[x] << (8 - depth - (int)(bit % 8)));
	}
}

typedef struct PngSpec {
	int w, h, depth;
	bool interlace;
	int pal_count;
	const uint8_t (*pal)[3];
	int trns_count;
	const uint8_t* trns;
	int idat_chunks; /* split the compressed data into this many IDATs */
} PngSpec;

/* An indexed PNG of the given indices. */
static void make_png_indexed(Buf* b, const PngSpec* s, const uint8_t* px)
{
	static const int x0[7] = {0, 4, 0, 2, 0, 1, 0}, y0[7] = {0, 0, 4, 0, 2, 0, 1};
	static const int dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
	Buf raw = {0};
	uint8_t ihdr[13];
	unsigned char* z;
	int zlen, pass, i;
	int passes = s->interlace ? 7 : 1;

	put_bytes(b, "\x89PNG\r\n\x1a\n", 8);
	ihdr[0] = (uint8_t)(s->w >> 24);
	ihdr[1] = (uint8_t)(s->w >> 16);
	ihdr[2] = (uint8_t)(s->w >> 8);
	ihdr[3] = (uint8_t)s->w;
	ihdr[4] = (uint8_t)(s->h >> 24);
	ihdr[5] = (uint8_t)(s->h >> 16);
	ihdr[6] = (uint8_t)(s->h >> 8);
	ihdr[7] = (uint8_t)s->h;
	ihdr[8] = (uint8_t)s->depth;
	ihdr[9] = 3;
	ihdr[10] = ihdr[11] = 0;
	ihdr[12] = s->interlace ? 1 : 0;
	png_chunk(b, "IHDR", ihdr, 13);
	png_chunk(b, "PLTE", &s->pal[0][0], (size_t)s->pal_count * 3);
	if (s->trns_count > 0) {
		png_chunk(b, "tRNS", s->trns, (size_t)s->trns_count);
	}
	for (pass = 0; pass < passes; pass++) {
		int px0 = s->interlace ? x0[pass] : 0, py0 = s->interlace ? y0[pass] : 0;
		int pdx = s->interlace ? dx[pass] : 1, pdy = s->interlace ? dy[pass] : 1;
		int pw = s->w > px0 ? (s->w - px0 + pdx - 1) / pdx : 0;
		int ph = s->h > py0 ? (s->h - py0 + pdy - 1) / pdy : 0;
		size_t stride = ((size_t)pw * s->depth + 7) / 8;
		uint8_t* rows;
		uint8_t* line;
		int x, y;

		if (pw == 0 || ph == 0) {
			continue;
		}
		rows = (uint8_t*)malloc(stride * ph);
		line = (uint8_t*)malloc(pw);
		for (y = 0; y < ph; y++) {
			for (x = 0; x < pw; x++) {
				line[x] = px[(py0 + y * pdy) * s->w + px0 + x * pdx];
			}
			pack_row(rows + y * stride, line, pw, s->depth);
		}
		png_filter_rows(&raw, rows, ph, stride, 1, pass);
		free(rows);
		free(line);
	}
	z = stbi_zlib_compress(raw.p, (int)raw.n, &zlen, 8);
	{
		int parts = s->idat_chunks > 0 ? s->idat_chunks : 1;
		int done = 0;

		for (i = 0; i < parts; i++) {
			int len = i == parts - 1 ? zlen - done : zlen / parts;

			png_chunk(b, "IDAT", z + done, (size_t)len);
			done += len;
		}
	}
	free(z);
	png_chunk(b, "IEND", NULL, 0);
	buf_free(&raw);
}

/* A truecolour PNG (colour type 6 or 2) of RGBA pixels, by our own writer so
 * filters vary. */
static void make_png_rgba(Buf* b, int w, int h, const uint8_t* rgba, bool alpha)
{
	Buf raw = {0};
	uint8_t ihdr[13] = {0};
	int n = alpha ? 4 : 3;
	uint8_t* rows = (uint8_t*)malloc((size_t)w * h * n);
	unsigned char* z;
	int zlen, i;

	for (i = 0; i < w * h; i++) {
		memcpy(rows + i * n, rgba + i * 4, (size_t)n);
	}
	put_bytes(b, "\x89PNG\r\n\x1a\n", 8);
	ihdr[3] = (uint8_t)w;
	ihdr[2] = (uint8_t)(w >> 8);
	ihdr[7] = (uint8_t)h;
	ihdr[6] = (uint8_t)(h >> 8);
	ihdr[8] = 8;
	ihdr[9] = alpha ? 6 : 2;
	png_chunk(b, "IHDR", ihdr, 13);
	png_filter_rows(&raw, rows, h, (size_t)w * n, n, 0);
	z = stbi_zlib_compress(raw.p, (int)raw.n, &zlen, 8);
	png_chunk(b, "IDAT", z, (size_t)zlen);
	png_chunk(b, "IEND", NULL, 0);
	free(z);
	free(rows);
	buf_free(&raw);
}

/* A bare IHDR followed by nothing: a header and no data. */
static void make_png_header_only(Buf* b, uint32_t w, uint32_t h, int color_type, int depth)
{
	uint8_t ihdr[13] = {0};

	put_bytes(b, "\x89PNG\r\n\x1a\n", 8);
	ihdr[0] = (uint8_t)(w >> 24);
	ihdr[1] = (uint8_t)(w >> 16);
	ihdr[2] = (uint8_t)(w >> 8);
	ihdr[3] = (uint8_t)w;
	ihdr[4] = (uint8_t)(h >> 24);
	ihdr[5] = (uint8_t)(h >> 16);
	ihdr[6] = (uint8_t)(h >> 8);
	ihdr[7] = (uint8_t)h;
	ihdr[8] = (uint8_t)depth;
	ihdr[9] = (uint8_t)color_type;
	png_chunk(b, "IHDR", ihdr, 13);
}

/*----------------------------------------------------------------------------
 * GIF writer, with a real LZW encoder
 *--------------------------------------------------------------------------*/

typedef struct BitOut {
	Buf* data;
	uint32_t bits;
	int nbits;
} BitOut;

static void bits_put(BitOut* o, int code, int size)
{
	o->bits |= (uint32_t)code << o->nbits;
	o->nbits += size;
	while (o->nbits >= 8) {
		put8(o->data, o->bits & 0xff);
		o->bits >>= 8;
		o->nbits -= 8;
	}
}

static int16_t lzw_child[4096][256];

/* LZW-encode n indices with min_size; the code stream, before blocking.
 * A clear code is sent whenever the table fills. */
static void lzw_encode(Buf* out, const uint8_t* px, size_t n, int min_size)
{
	BitOut o = {out, 0, 0};
	int clear = 1 << min_size, eoi = clear + 1;
	int size = min_size + 1, next = clear + 2;
	int prefix;
	size_t i;

	memset(lzw_child, 0xff, sizeof(lzw_child));
	bits_put(&o, clear, size);
	prefix = px[0];
	for (i = 1; i < n; i++) {
		int c = px[i];

		if (lzw_child[prefix][c] >= 0) {
			prefix = lzw_child[prefix][c];
			continue;
		}
		bits_put(&o, prefix, size);
		lzw_child[prefix][c] = (int16_t)next++;
		if (next - 1 == (1 << size) && size < 12) {
			size++;
		}
		if (next == 4096) {
			bits_put(&o, clear, size);
			memset(lzw_child, 0xff, sizeof(lzw_child));
			size = min_size + 1;
			next = clear + 2;
		}
		prefix = c;
	}
	bits_put(&o, prefix, size);
	next++;
	if (next - 1 == (1 << size) && size < 12) {
		size++;
	}
	bits_put(&o, eoi, size);
	if (o.nbits > 0) {
		put8(out, o.bits & 0xff);
	}
}

typedef struct GifSpec {
	int sw, sh;      /* screen */
	int x, y, w, h;  /* image on it */
	int table_bits;  /* colour table of 2 << table_bits entries */
	bool local;      /* table is local rather than global */
	bool interlace;
	int transparent; /* -1 none */
	int background;
	int min_size;
} GifSpec;

static void make_gif(Buf* b, const GifSpec* s, const uint8_t (*pal)[3], const uint8_t* px)
{
	int n = 2 << s->table_bits;
	Buf codes = {0};
	Buf order = {0};
	size_t at;

	put_bytes(b, "GIF89a", 6);
	put16le(b, (unsigned)s->sw);
	put16le(b, (unsigned)s->sh);
	put8(b, s->local ? 0 : (0x80 | (unsigned)s->table_bits));
	put8(b, (unsigned)s->background);
	put8(b, 0);
	if (!s->local) {
		put_bytes(b, pal, (size_t)n * 3);
	}
	/* A comment extension, to be skipped. */
	put_bytes(b, "\x21\xfe\x05hello\x00", 9);
	if (s->transparent >= 0) {
		put_bytes(b, "\x21\xf9\x04\x01\x00\x00", 6);
		put8(b, (unsigned)s->transparent);
		put8(b, 0);
	}
	put8(b, 0x2c);
	put16le(b, (unsigned)s->x);
	put16le(b, (unsigned)s->y);
	put16le(b, (unsigned)s->w);
	put16le(b, (unsigned)s->h);
	put8(b, (s->local ? (0x80 | (unsigned)s->table_bits) : 0) | (s->interlace ? 0x40 : 0));
	if (s->local) {
		put_bytes(b, pal, (size_t)n * 3);
	}
	/* Rows in file order. */
	if (s->interlace) {
		static const int start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
		int p, y;

		for (p = 0; p < 4; p++) {
			for (y = start[p]; y < s->h; y += step[p]) {
				put_bytes(&order, px + (size_t)y * s->w, (size_t)s->w);
			}
		}
	} else {
		put_bytes(&order, px, (size_t)s->w * s->h);
	}
	lzw_encode(&codes, order.p, order.n, s->min_size);
	put8(b, (unsigned)s->min_size);
	for (at = 0; at < codes.n; at += 255) {
		size_t len = codes.n - at < 255 ? codes.n - at : 255;

		put8(b, (unsigned)len);
		put_bytes(b, codes.p + at, len);
	}
	put8(b, 0);
	put8(b, 0x3b);
	buf_free(&codes);
	buf_free(&order);
}

/*----------------------------------------------------------------------------
 * BMP, PCX, TGA, PSD writers
 *--------------------------------------------------------------------------*/

/* A palette BMP of depth bits; bottom-up unless top_down. */
static void make_bmp_indexed(Buf* b, int w, int h, int depth, bool top_down, int colours,
							 const uint8_t (*pal)[3], const uint8_t* px)
{
	size_t stride = (((size_t)w * depth + 31) / 32) * 4;
	uint32_t off = 14 + 40 + (uint32_t)colours * 4;
	uint8_t* row = (uint8_t*)malloc(stride);
	int i, y;

	put_bytes(b, "BM", 2);
	put32le(b, off + (uint32_t)(stride * h));
	put32le(b, 0);
	put32le(b, off);
	put32le(b, 40);
	put32le(b, (uint32_t)w);
	put32le(b, (uint32_t)(top_down ? -h : h));
	put16le(b, 1);
	put16le(b, (unsigned)depth);
	put32le(b, 0);
	put32le(b, (uint32_t)(stride * h));
	put32le(b, 2835);
	put32le(b, 2835);
	put32le(b, (uint32_t)colours);
	put32le(b, 0);
	for (i = 0; i < colours; i++) {
		put8(b, pal[i][2]);
		put8(b, pal[i][1]);
		put8(b, pal[i][0]);
		put8(b, 0);
	}
	for (y = 0; y < h; y++) {
		int sy = top_down ? y : h - 1 - y;

		memset(row, 0, stride);
		pack_row(row, px + (size_t)sy * w, w, depth);
		put_bytes(b, row, stride);
	}
	free(row);
}

static void make_bmp24(Buf* b, int w, int h, const uint8_t* rgba)
{
	size_t stride = (((size_t)w * 24 + 31) / 32) * 4;
	int x, y;

	put_bytes(b, "BM", 2);
	put32le(b, (uint32_t)(54 + stride * h));
	put32le(b, 0);
	put32le(b, 54);
	put32le(b, 40);
	put32le(b, (uint32_t)w);
	put32le(b, (uint32_t)h);
	put16le(b, 1);
	put16le(b, 24);
	put32le(b, 0);
	put32le(b, (uint32_t)(stride * h));
	put32le(b, 2835);
	put32le(b, 2835);
	put32le(b, 0);
	put32le(b, 0);
	for (y = h - 1; y >= 0; y--) {
		size_t pad = stride - (size_t)w * 3;

		for (x = 0; x < w; x++) {
			const uint8_t* p = rgba + (y * w + x) * 4;

			put8(b, p[2]);
			put8(b, p[1]);
			put8(b, p[0]);
		}
		while (pad-- > 0) {
			put8(b, 0);
		}
	}
}

static void make_pcx(Buf* b, int w, int h, const uint8_t (*pal)[3], const uint8_t* px)
{
	int bpl = (w + 1) & ~1;
	uint8_t hdr[128] = {0};
	int y, x;

	hdr[0] = 0x0a;
	hdr[1] = 5;
	hdr[2] = 1;
	hdr[3] = 8;
	hdr[4] = 3; /* xmin 3, ymin 5: the size is max - min + 1 */
	hdr[6] = 5;
	hdr[8] = (uint8_t)((w - 1 + 3) & 0xff);
	hdr[9] = (uint8_t)((w - 1 + 3) >> 8);
	hdr[10] = (uint8_t)((h - 1 + 5) & 0xff);
	hdr[11] = (uint8_t)((h - 1 + 5) >> 8);
	hdr[65] = 1;
	hdr[66] = (uint8_t)(bpl & 0xff);
	hdr[67] = (uint8_t)(bpl >> 8);
	put_bytes(b, hdr, 128);
	for (y = 0; y < h; y++) {
		x = 0;
		while (x < bpl) {
			uint8_t v = x < w ? px[y * w + x] : 0;
			int run = 1;

			while (x + run < bpl && run < 63 && (x + run < w ? px[y * w + x + run] : 0) == v) {
				run++;
			}
			if (run > 1 || (v & 0xc0) == 0xc0) {
				put8(b, 0xc0 | (unsigned)run);
			}
			put8(b, v);
			x += run;
		}
	}
	put8(b, 0x0c);
	put_bytes(b, pal, 768);
}

static void make_tga32(Buf* b, int w, int h, const uint8_t* rgba)
{
	int x, y;

	put8(b, 0);
	put8(b, 0);
	put8(b, 2);
	put_bytes(b, "\0\0\0\0\0", 5);
	put16le(b, 0);
	put16le(b, 0);
	put16le(b, (unsigned)w);
	put16le(b, (unsigned)h);
	put8(b, 32);
	put8(b, 0x28); /* top-left origin, 8 alpha bits */
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			const uint8_t* p = rgba + (y * w + x) * 4;

			put8(b, p[2]);
			put8(b, p[1]);
			put8(b, p[0]);
			put8(b, p[3]);
		}
	}
}

static void make_psd(Buf* b, int w, int h, const uint8_t* rgba)
{
	int c, i;

	put_bytes(b, "8BPS", 4);
	put16be(b, 1);
	put_bytes(b, "\0\0\0\0\0\0", 6);
	put16be(b, 3);
	put32be(b, (uint32_t)h);
	put32be(b, (uint32_t)w);
	put16be(b, 8);
	put16be(b, 3); /* RGB */
	put32be(b, 0);
	put32be(b, 0);
	put32be(b, 0);
	put16be(b, 0); /* raw */
	for (c = 0; c < 3; c++) {
		for (i = 0; i < w * h; i++) {
			put8(b, rgba[i * 4 + c]);
		}
	}
}

static void jpg_sink(void* ctx, void* data, int size)
{
	put_bytes((Buf*)ctx, data, (size_t)size);
}

/* A w x h RGBA picture with a few distinct areas. */
static uint8_t* rgba_pattern(int w, int h, bool alpha)
{
	uint8_t* p = (uint8_t*)malloc((size_t)w * h * 4);
	int x, y;

	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			uint8_t* q = p + (y * w + x) * 4;

			q[0] = (uint8_t)(x * 255 / (w - 1));
			q[1] = (uint8_t)(y * 255 / (h - 1));
			q[2] = (uint8_t)((x + y) * 8);
			q[3] = alpha && x < w / 2 ? 64 : 255;
		}
	}
	return p;
}

static bool same_rgba(const uint8_t* a, const uint8_t* b, int n, bool check_alpha)
{
	int i;

	for (i = 0; i < n; i++) {
		if (memcmp(a + i * 4, b + i * 4, 3) != 0 || (check_alpha && a[i * 4 + 3] != b[i * 4 + 3])) {
			return false;
		}
	}
	return true;
}

/*----------------------------------------------------------------------------
 * Tests
 *--------------------------------------------------------------------------*/

MU_TEST(decode_truecolour_png_tga_bmp_jpeg_to_rgba)
{
	const int w = 13, h = 9;
	uint8_t* src = rgba_pattern(w, h, true);
	Buf b = {0};
	int i;

	/* PNG with alpha. */
	make_png_rgba(&b, w, h, src, true);
	save("tc.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("tc.png"));
	mu_check(!img.indexed && img.w == w && img.h == h && img.format == OP_IMG_PNG);
	mu_check(same_rgba(img.pixels, src, w * h, true));
	mu_check(img.has_alpha && img.transparent_index == -1);

	/* PNG without alpha: opaque. */
	make_png_rgba(&b, w, h, src, false);
	save("tc3.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("tc3.png"));
	mu_check(!img.indexed && same_rgba(img.pixels, src, w * h, false) && !img.has_alpha);
	mu_check(img.pixels[3] == 255);

	/* TGA, 32-bit, from a file named without .tga: found by content. */
	make_tga32(&b, w, h, src);
	save("tc_tga.bin", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("tc_tga.bin"));
	mu_check(!img.indexed && img.format == OP_IMG_TGA && img.w == w && img.h == h);
	mu_check(same_rgba(img.pixels, src, w * h, true) && img.has_alpha);

	/* BMP, 24-bit, rows padded. */
	make_bmp24(&b, w, h, src);
	save("tc.bmp", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("tc.bmp"));
	mu_check(!img.indexed && img.format == OP_IMG_BMP);
	mu_check(same_rgba(img.pixels, src, w * h, false) && !img.has_alpha);

	/* PSD, RGB. */
	make_psd(&b, w, h, src);
	save("tc.psd", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("tc.psd"));
	mu_check(!img.indexed && img.format == OP_IMG_PSD && same_rgba(img.pixels, src, w * h, false));

	/* JPEG of a flat colour: lossy, so within a small tolerance. */
	{
		uint8_t flat[16 * 16 * 3];

		for (i = 0; i < 16 * 16; i++) {
			flat[i * 3] = 200;
			flat[i * 3 + 1] = 100;
			flat[i * 3 + 2] = 50;
		}
		mu_check(stbi_write_jpg_to_func(jpg_sink, &b, 16, 16, 3, flat, 95));
		save("tc.jpg", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, load("tc.jpg"));
		mu_check(!img.indexed && img.format == OP_IMG_JPEG && img.w == 16 && img.h == 16);
		for (i = 0; i < 16 * 16; i++) {
			mu_check(abs(img.pixels[i * 4] - 200) <= 4 && abs(img.pixels[i * 4 + 1] - 100) <= 4 &&
					 abs(img.pixels[i * 4 + 2] - 50) <= 4 && img.pixels[i * 4 + 3] == 255);
		}
		mu_check(!img.has_alpha);
	}

	/* A non-ASCII file name reads through the host file layer. */
	make_png_rgba(&b, w, h, src, true);
	save("t\xc3\xabxt\xc3\xbcre.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("t\xc3\xabxt\xc3\xbcre.png"));
	mu_check(same_rgba(img.pixels, src, w * h, true));
	free(src);
}

MU_TEST(decode_indexed_png_keeps_palette_order_and_indices)
{
	static const int depths[4] = {1, 2, 4, 8};
	uint8_t pal[256][3];
	int d, il;

	for (d = 0; d < 4; d++) {
		for (il = 0; il < 2; il++) {
			int n = 1 << depths[d];
			PngSpec s;
			Buf b = {0};
			uint8_t* px;
			char name[64];

			/* Odd sizes, so packed rows end mid-byte and interlace passes
			 * are uneven; 8-bit uses a short palette. */
			memset(&s, 0, sizeof(s));
			s.w = 37;
			s.h = 21;
			s.depth = depths[d];
			s.interlace = il != 0;
			s.pal_count = depths[d] == 8 ? 200 : n;
			s.pal = (const uint8_t(*)[3])pal;
			s.idat_chunks = 3;
			dup_palette(pal, s.pal_count);
			px = index_pattern(s.w, s.h, s.pal_count);
			make_png_indexed(&b, &s, px);
			snprintf(name, sizeof(name), "ix_d%d_i%d.png", depths[d], il);
			save(name, &b);
			buf_free(&b);

			mu_assert_int_eq(Success, load(name));
			mu_check(img.indexed && img.format == OP_IMG_PNG);
			mu_check(img.w == s.w && img.h == s.h);
			mu_assert_int_eq(s.pal_count, img.pal_count);
			mu_check(memcmp(img.pal, pal, (size_t)s.pal_count * 3) == 0);
			mu_check(memcmp(img.pixels, px, (size_t)s.w * s.h) == 0);
			mu_check(img.transparent_index == -1 && !img.has_alpha);
			free(px);
		}
	}
}

MU_TEST(decode_indexed_png_reports_trns_transparent_index)
{
	uint8_t pal[256][3];
	uint8_t trns[8] = {255, 255, 200, 255, 255, 0, 10, 255};
	PngSpec s;
	Buf b = {0};
	uint8_t* px;

	memset(&s, 0, sizeof(s));
	s.w = 8;
	s.h = 8;
	s.depth = 4;
	s.pal_count = 16;
	s.pal = (const uint8_t(*)[3])pal;
	s.trns = trns;
	s.trns_count = 8; /* entries 8..15 are opaque */
	dup_palette(pal, 16);
	px = index_pattern(8, 8, 16);
	make_png_indexed(&b, &s, px);
	save("trns.png", &b);
	buf_free(&b);

	mu_assert_int_eq(Success, load("trns.png"));
	mu_check(img.indexed);
	/* Entry 5 is the first below 128; entry 6 is also transparent and 2 is
	 * translucent but kept. */
	mu_assert_int_eq(5, img.transparent_index);
	mu_check(img.has_alpha);
	mu_check(img.pal_alpha[2] == 200 && img.pal_alpha[5] == 0 && img.pal_alpha[6] == 10);
	mu_check(img.pal_alpha[8] == 255 && img.pal_alpha[15] == 255);
	mu_check(memcmp(img.pixels, px, 64) == 0);

	/* A tRNS with every entry opaque: no transparent index. */
	memset(trns, 255, sizeof(trns));
	make_png_indexed(&b, &s, px);
	save("trns_opaque.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, load("trns_opaque.png"));
	mu_check(img.transparent_index == -1 && !img.has_alpha);
	free(px);
}

MU_TEST(decode_pcx_8bit_keeps_palette_and_indices)
{
	uint8_t pal[256][3];
	Buf b = {0};
	uint8_t* px;
	int i;

	/* Odd width (padded line), runs, and bytes >= 0xC0 that must be encoded
	 * as runs. */
	dup_palette(pal, 256);
	px = index_pattern(31, 17, 256);
	for (i = 0; i < 20; i++) {
		px[i] = 0xc5;
	}
	px[40] = 0xff;
	make_pcx(&b, 31, 17, (const uint8_t(*)[3])pal, px);
	save("ix.pcx", &b);
	buf_free(&b);

	mu_assert_int_eq(Success, load("ix.pcx"));
	mu_check(img.indexed && img.format == OP_IMG_PCX);
	mu_check(img.w == 31 && img.h == 17);
	mu_assert_int_eq(256, img.pal_count);
	mu_check(memcmp(img.pal, pal, 768) == 0);
	mu_check(memcmp(img.pixels, px, 31 * 17) == 0);
	mu_check(img.transparent_index == -1);
	free(px);
}

MU_TEST(decode_indexed_bmp_and_gif_keep_palette_and_indices)
{
	uint8_t pal[256][3];
	Buf b = {0};
	uint8_t* px;
	int d;

	/* BMP: 8-bit bottom-up with a short palette, 4-bit top-down, 1-bit. */
	for (d = 0; d < 3; d++) {
		static const int depths[3] = {8, 4, 1};
		static const int colours[3] = {100, 16, 2};
		char name[32];

		dup_palette(pal, colours[d]);
		px = index_pattern(29, 11, colours[d]);
		make_bmp_indexed(&b, 29, 11, depths[d], d == 1, colours[d], (const uint8_t(*)[3])pal,
						 px);
		snprintf(name, sizeof(name), "ix%d.bmp", depths[d]);
		save(name, &b);
		buf_free(&b);
		mu_assert_int_eq(Success, load(name));
		mu_check(img.indexed && img.format == OP_IMG_BMP && img.w == 29 && img.h == 11);
		mu_assert_int_eq(colours[d], img.pal_count);
		mu_check(memcmp(img.pal, pal, (size_t)colours[d] * 3) == 0);
		mu_check(memcmp(img.pixels, px, 29 * 11) == 0);
		free(px);
	}

	/* GIF: a large 256-colour image whose LZW table fills and clears. */
	{
		GifSpec s = {0};
		int i;

		s.sw = s.w = 120;
		s.sh = s.h = 90;
		s.table_bits = 7;
		s.transparent = -1;
		s.min_size = 8;
		dup_palette(pal, 256);
		px = (uint8_t*)malloc(120 * 90);
		for (i = 0; i < 120 * 90; i++) {
			px[i] = (uint8_t)(i < 4000 ? rng() : (i / 7) % 256);
		}
		make_gif(&b, &s, (const uint8_t(*)[3])pal, px);
		save("ix256.gif", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, load("ix256.gif"));
		mu_check(img.indexed && img.format == OP_IMG_GIF && img.w == 120 && img.h == 90);
		mu_assert_int_eq(256, img.pal_count);
		mu_check(memcmp(img.pal, pal, 768) == 0);
		mu_check(memcmp(img.pixels, px, 120 * 90) == 0);
		mu_check(img.transparent_index == -1 && !img.has_alpha);
		free(px);
	}

	/* GIF: 4 colours in a local table, interlaced, transparent index 2,
	 * placed at (3, 2) on a larger screen. */
	{
		GifSpec s = {0};
		int x, y;

		s.sw = 20;
		s.sh = 15;
		s.x = 3;
		s.y = 2;
		s.w = 11;
		s.h = 10;
		s.table_bits = 1;
		s.local = true;
		s.interlace = true;
		s.transparent = 2;
		s.min_size = 2;
		dup_palette(pal, 4);
		px = index_pattern(11, 10, 4);
		make_gif(&b, &s, (const uint8_t(*)[3])pal, px);
		save("ix4.gif", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, load("ix4.gif"));
		mu_check(img.indexed && img.w == 20 && img.h == 15);
		mu_assert_int_eq(4, img.pal_count);
		mu_check(memcmp(img.pal, pal, 12) == 0);
		mu_assert_int_eq(2, img.transparent_index);
		mu_check(img.has_alpha && img.pal_alpha[2] == 0);
		for (y = 0; y < 15; y++) {
			for (x = 0; x < 20; x++) {
				int in = x >= 3 && x < 14 && y >= 2 && y < 12;
				int want = in ? px[(y - 2) * 11 + (x - 3)] : 2;

				mu_assert_int_eq(want, img.pixels[y * 20 + x]);
			}
		}
		free(px);
	}
}

MU_TEST(decode_reports_size_without_full_decode)
{
	OpImageInfo info;
	Buf b = {0};
	uint8_t pal[256][3];
	uint8_t* px;
	size_t i;

	/* PNG: only the IHDR is there; the size is known, a decode fails. */
	make_png_header_only(&b, 300, 200, 3, 8);
	save("head.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Success, op_image_info(at("head.png"), &info, msg, sizeof(msg)));
	mu_check(info.w == 300 && info.h == 200 && info.indexed && info.format == OP_IMG_PNG);
	mu_check(load("head.png") < Success);

	make_png_header_only(&b, 64, 32, 6, 8);
	mu_assert_int_eq(Success, op_image_info_mem("mem.png", b.p, b.n, &info, msg, sizeof(msg)));
	mu_check(info.w == 64 && info.h == 32 && !info.indexed);
	buf_free(&b);

	/* GIF, BMP and PCX cut off after their headers. */
	{
		GifSpec s = {0};

		s.sw = s.w = 40;
		s.sh = s.h = 30;
		s.table_bits = 7;
		s.transparent = -1;
		s.min_size = 8;
		dup_palette(pal, 256);
		px = index_pattern(40, 30, 256);
		make_gif(&b, &s, (const uint8_t(*)[3])pal, px);
		b.n = 13 + 768 + 5;
		save("head.gif", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, op_image_info(at("head.gif"), &info, msg, sizeof(msg)));
		mu_check(info.w == 40 && info.h == 30 && info.indexed && info.format == OP_IMG_GIF);
		mu_check(load("head.gif") == Err_truncated);

		make_bmp_indexed(&b, 40, 30, 8, false, 256, (const uint8_t(*)[3])pal, px);
		b.n = 54;
		save("head.bmp", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, op_image_info(at("head.bmp"), &info, msg, sizeof(msg)));
		mu_check(info.w == 40 && info.h == 30 && info.indexed && info.format == OP_IMG_BMP);
		mu_check(load("head.bmp") == Err_truncated);

		make_pcx(&b, 40, 30, (const uint8_t(*)[3])pal, px);
		b.n = 128;
		save("head.pcx", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, op_image_info(at("head.pcx"), &info, msg, sizeof(msg)));
		mu_check(info.w == 40 && info.h == 30 && info.indexed && info.format == OP_IMG_PCX);
		mu_check(load("head.pcx") < Success);
		free(px);
	}

	/* JPEG whose frame header sits behind 130 KB of APP segments, past what
	 * info reads first, and a JPEG cut off right after that header. */
	{
		Buf jpg = {0};
		uint8_t rgb[24 * 16 * 3];
		uint8_t* filler = (uint8_t*)calloc(65533, 1);
		size_t sof = 0;

		for (i = 0; i < sizeof(rgb); i++) {
			rgb[i] = (uint8_t)(i * 3);
		}
		mu_check(stbi_write_jpg_to_func(jpg_sink, &jpg, 24, 16, 3, rgb, 90));
		put_bytes(&b, jpg.p, 2); /* SOI */
		for (i = 0; i < 2; i++) {
			put_bytes(&b, "\xff\xe9\xff\xff", 4); /* APP9, 65535 bytes */
			put_bytes(&b, filler, 65533);
		}
		put_bytes(&b, jpg.p + 2, jpg.n - 2);
		save("big_app.jpg", &b);
		buf_free(&b);
		mu_assert_int_eq(Success, op_image_info(at("big_app.jpg"), &info, msg, sizeof(msg)));
		mu_check(info.w == 24 && info.h == 16 && !info.indexed && info.format == OP_IMG_JPEG);
		mu_assert_int_eq(Success, load("big_app.jpg"));
		mu_check(img.w == 24 && img.h == 16);

		for (i = 2; i + 4 < jpg.n; i++) {
			if (jpg.p[i] == 0xff && jpg.p[i + 1] == 0xc0) {
				sof = i + 2 + ((size_t)jpg.p[i + 2] << 8 | jpg.p[i + 3]);
				break;
			}
		}
		mu_check(sof > 0);
		jpg.n = sof;
		save("head.jpg", &jpg);
		mu_assert_int_eq(Success, op_image_info(at("head.jpg"), &info, msg, sizeof(msg)));
		mu_check(info.w == 24 && info.h == 16);
		mu_check(load("head.jpg") < Success);
		buf_free(&jpg);
		free(filler);
	}

	/* A size beyond the limits is still reported, with Err_too_big. */
	make_png_header_only(&b, 20000, 10, 3, 8);
	save("huge_head.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_too_big, op_image_info(at("huge_head.png"), &info, msg, sizeof(msg)));
	mu_check(info.w == 20000 && info.h == 10);
}

/* The message names the file and contains reason. */
static bool says(const char* file, const char* reason)
{
	return strstr(msg, file) != NULL && strstr(msg, reason) != NULL;
}

MU_TEST(decode_failure_names_the_file_and_reason)
{
	Buf b = {0};
	uint8_t pal[256][3];
	uint8_t* px;
	PngSpec s;
	OpImageInfo info;

	mu_assert_int_eq(Err_no_file, load("no_such_texture.png"));
	mu_check(says("no_such_texture.png", "cannot be opened"));
	mu_check(img.pixels == NULL && img.w == 0);

	save("empty.png", &b);
	mu_assert_int_eq(Err_corrupted, load("empty.png"));
	mu_check(says("empty.png", "empty"));

	put_bytes(&b, "this is not an image at all, just some text\n", 44);
	save("text.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_pic_unknown, load("text.png"));
	mu_check(says("text.png", "not an image"));

	/* Dimensions beyond the limits, per side and in pixel count, and a
	 * PNG whose 32-bit size would overflow a 32-bit product. */
	make_png_header_only(&b, 16385, 4, 3, 8);
	save("wide.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_too_big, load("wide.png"));
	mu_check(says("wide.png", "too large"));
	make_png_header_only(&b, 16384, 16384, 6, 8);
	save("many.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_too_big, load("many.png"));
	make_png_header_only(&b, 0x80000000u, 0x80000000u, 3, 8);
	save("overflow.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_too_big, load("overflow.png"));
	make_png_header_only(&b, 0, 5, 3, 8);
	save("zero.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_corrupted, load("zero.png"));
	mu_check(says("zero.png", "no pixels"));

	/* Truncated indexed PNG: names the cut. */
	memset(&s, 0, sizeof(s));
	s.w = 16;
	s.h = 16;
	s.depth = 8;
	s.pal_count = 256;
	s.pal = (const uint8_t(*)[3])pal;
	dup_palette(pal, 256);
	px = index_pattern(16, 16, 256);
	make_png_indexed(&b, &s, px);
	b.n -= 30;
	save("cut.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_truncated, load("cut.png"));
	mu_check(says("cut.png", "ends"));

	/* Indexed PNG with no palette. */
	make_png_header_only(&b, 4, 4, 3, 8);
	png_chunk(&b, "IEND", NULL, 0);
	save("nopal.png", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_corrupted, load("nopal.png"));
	mu_check(says("nopal.png", "no palette"));

	/* Unsupported variants. */
	make_pcx(&b, 16, 16, (const uint8_t(*)[3])pal, px);
	b.p[65] = 3; /* 24-bit: three planes */
	save("rgb.pcx", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_unimpl, load("rgb.pcx"));
	mu_check(says("rgb.pcx", "only 8-bit PCX"));

	make_bmp_indexed(&b, 16, 16, 8, false, 256, (const uint8_t(*)[3])pal, px);
	b.p[30] = 1; /* RLE8 */
	save("rle.bmp", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_unimpl, load("rle.bmp"));
	mu_check(says("rle.bmp", "RLE"));

	/* BMP whose pixel offset points back into its header. */
	make_bmp_indexed(&b, 16, 16, 8, false, 256, (const uint8_t(*)[3])pal, px);
	b.p[10] = 5;
	b.p[11] = 0;
	save("badoff.bmp", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_corrupted, load("badoff.bmp"));
	mu_check(says("badoff.bmp", "header"));

	/* PCX without its palette. */
	make_pcx(&b, 16, 16, (const uint8_t(*)[3])pal, px);
	b.n -= 769;
	save("nopal.pcx", &b);
	buf_free(&b);
	mu_assert_int_eq(Err_corrupted, load("nopal.pcx"));
	mu_check(says("nopal.pcx", "palette"));

	/* Corrupt JPEG data: stb's reason is passed on. */
	{
		uint8_t rgb[16 * 16 * 3] = {0};
		size_t i;

		mu_check(stbi_write_jpg_to_func(jpg_sink, &b, 16, 16, 3, rgb, 90));
		for (i = 2; i + 1 < b.n; i++) {
			if (b.p[i] == 0xff && b.p[i + 1] == 0xc0) {
				b.p[i + 4] = 3; /* sample precision 3: not valid */
				break;
			}
		}
		save("bad.jpg", &b);
		buf_free(&b);
		mu_check(load("bad.jpg") < Success);
		mu_check(says("bad.jpg", "JPEG"));
	}

	/* Info fails the same way. */
	mu_assert_int_eq(Err_no_file, op_image_info(at("gone.gif"), &info, msg, sizeof(msg)));
	mu_check(says("gone.gif", "cannot be opened"));

	/* With no message buffer nothing is written and the error stands. */
	mu_assert_int_eq(Err_no_file, op_image_load(&img, at("gone.gif"), NULL, 0));
	free(px);
}

/* Decode and info on data; neither may crash, read outside it, or fail
 * without a message. */
static int poke(const uint8_t* p, size_t n)
{
	OpImageInfo info;
	Errcode err;
	int bad = 0;

	err = op_image_decode(&img, "x", p, n, msg, sizeof(msg));
	if (err < Success && strncmp(msg, "x: ", 3) != 0) {
		bad++;
	}
	if (err >= Success && (img.pixels == NULL || img.w <= 0 || img.h <= 0)) {
		bad++;
	}
	op_image_free(&img);
	err = op_image_info_mem("x", p, n, &info, msg, sizeof(msg));
	if (err < Success && strncmp(msg, "x: ", 3) != 0) {
		bad++;
	}
	return bad;
}

MU_TEST(decode_truncated_and_corrupt_files_never_crash)
{
	uint8_t pal[256][3];
	uint8_t* px = index_pattern(19, 13, 16);
	uint8_t* rgba = rgba_pattern(19, 13, true);
	Buf files[8];
	int nf = 0, f, bad = 0;

	memset(files, 0, sizeof(files));
	dup_palette(pal, 256);
	{
		PngSpec s;

		memset(&s, 0, sizeof(s));
		s.w = 19;
		s.h = 13;
		s.depth = 4;
		s.interlace = true;
		s.pal_count = 16;
		s.pal = (const uint8_t(*)[3])pal;
		make_png_indexed(&files[nf++], &s, px);
	}
	{
		GifSpec s = {0};

		s.sw = s.w = 19;
		s.sh = s.h = 13;
		s.table_bits = 3;
		s.transparent = 1;
		s.interlace = true;
		s.min_size = 4;
		make_gif(&files[nf++], &s, (const uint8_t(*)[3])pal, px);
	}
	make_bmp_indexed(&files[nf++], 19, 13, 4, false, 16, (const uint8_t(*)[3])pal, px);
	make_pcx(&files[nf++], 19, 13, (const uint8_t(*)[3])pal, px);
	make_png_rgba(&files[nf++], 19, 13, rgba, true);
	make_tga32(&files[nf++], 19, 13, rgba);
	make_psd(&files[nf++], 19, 13, rgba);
	{
		uint8_t rgb[19 * 13 * 3];
		int i;

		for (i = 0; i < 19 * 13 * 3; i++) {
			rgb[i] = rgba[(i / 3) * 4 + i % 3];
		}
		stbi_write_jpg_to_func(jpg_sink, &files[nf++], 19, 13, 3, rgb, 80);
	}

	for (f = 0; f < nf; f++) {
		const Buf* src = &files[f];
		size_t len;
		int k;

		/* Every truncation, each in an exact-size heap copy so a read past
		 * the end is caught by a sanitizer. */
		for (len = 0; len <= src->n; len++) {
			uint8_t* copy = (uint8_t*)malloc(len > 0 ? len : 1);

			memcpy(copy, src->p, len);
			bad += poke(copy, len);
			free(copy);
		}
		/* Random byte corruption. */
		for (k = 0; k < 400; k++) {
			uint8_t* copy = (uint8_t*)malloc(src->n);
			int flips = 1 + (int)(rng() % 4), j;

			memcpy(copy, src->p, src->n);
			for (j = 0; j < flips; j++) {
				copy[rng() % src->n] = (uint8_t)rng();
			}
			bad += poke(copy, src->n);
			free(copy);
		}
	}
	mu_assert_int_eq(0, bad);
	for (f = 0; f < nf; f++) {
		buf_free(&files[f]);
	}
	free(px);
	free(rgba);
}

MU_TEST_SUITE(image_suite)
{
	MU_SUITE_CONFIGURE(&image_setup, &image_teardown);
	MU_RUN_TEST(decode_truecolour_png_tga_bmp_jpeg_to_rgba);
	MU_RUN_TEST(decode_indexed_png_keeps_palette_order_and_indices);
	MU_RUN_TEST(decode_indexed_png_reports_trns_transparent_index);
	MU_RUN_TEST(decode_pcx_8bit_keeps_palette_and_indices);
	MU_RUN_TEST(decode_indexed_bmp_and_gif_keep_palette_and_indices);
	MU_RUN_TEST(decode_reports_size_without_full_decode);
	MU_RUN_TEST(decode_failure_names_the_file_and_reason);
	MU_RUN_TEST(decode_truncated_and_corrupt_files_never_crash);
}

/* Runs the suite and reports; the number of failures. */
int test_image_run(void)
{
	MU_RUN_SUITE(image_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
