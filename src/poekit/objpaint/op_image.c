/* op_image.c - objpaint.poe: texture files decoded into memory.  See op_image.h.
 *
 * Every read from a file's bytes is checked against its length first, and
 * every buffer size is computed from dimensions already checked against the
 * limits in op_image.h, which keep it far inside size_t and int. */
#include "op_image.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "op_file.h"
#include "op_stb.h"

/* How much of a file op_image_info reads first. */
#define INFO_HEAD_BYTES 65536

/* A file being decoded, and where its error message goes. */
typedef struct Src {
	const uint8_t* p;
	size_t n;
	const char* name;
	char* msg;
	size_t msg_size;
} Src;

static Errcode fail(const Src* s, Errcode err, const char* fmt, ...)
{
	va_list ap;
	size_t used;

	if (s->msg == NULL || s->msg_size == 0) {
		return err;
	}
	snprintf(s->msg, s->msg_size, "%s: ", s->name != NULL ? s->name : "(image)");
	used = strlen(s->msg);
	if (used < s->msg_size) {
		va_start(ap, fmt);
		vsnprintf(s->msg + used, s->msg_size - used, fmt, ap);
		va_end(ap);
	}
	return err;
}

static unsigned rd16le(const uint8_t* p)
{
	return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static uint32_t rd32le(const uint8_t* p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
		   ((uint32_t)p[3] << 24);
}

static unsigned rd16be(const uint8_t* p)
{
	return ((unsigned)p[0] << 8) | (unsigned)p[1];
}

static uint32_t rd32be(const uint8_t* p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
		   (uint32_t)p[3];
}

const char* op_image_format_name(OpImageFormat f)
{
	switch (f) {
	case OP_IMG_PNG:
		return "PNG";
	case OP_IMG_GIF:
		return "GIF";
	case OP_IMG_BMP:
		return "BMP";
	case OP_IMG_PCX:
		return "PCX";
	case OP_IMG_JPEG:
		return "JPEG";
	case OP_IMG_TGA:
		return "TGA";
	case OP_IMG_PSD:
		return "PSD";
	default:
		return "unknown";
	}
}

/* Width and height within the limits; w and h as read, possibly huge. */
static Errcode check_size(const Src* s, long long w, long long h)
{
	if (w <= 0 || h <= 0) {
		return fail(s, Err_corrupted, "the image has no pixels (%lld x %lld)", w, h);
	}
	if (w > OP_IMAGE_MAX_SIDE || h > OP_IMAGE_MAX_SIDE ||
		(unsigned long long)w * (unsigned long long)h > OP_IMAGE_MAX_PIXELS) {
		return fail(s, Err_too_big,
					"the image is too large (%lld x %lld; the limit is %d pixels on a side and "
					"%lu pixels in all)",
					w, h, OP_IMAGE_MAX_SIDE, (unsigned long)OP_IMAGE_MAX_PIXELS);
	}
	return Success;
}

/* Allocate w * h indices, zeroed, for a size check_size has passed. */
static Errcode alloc_indexed(const Src* s, OpImage* img, int w, int h)
{
	img->pixels = (uint8_t*)calloc((size_t)w * (size_t)h, 1);
	if (img->pixels == NULL) {
		return fail(s, Err_no_memory, "out of memory for a %d x %d image", w, h);
	}
	img->w = w;
	img->h = h;
	img->indexed = true;
	return Success;
}

/* Set transparent_index and has_alpha from pal_alpha. */
static void note_transparency(OpImage* img)
{
	int i;

	img->transparent_index = -1;
	img->has_alpha = false;
	for (i = 0; i < 256; i++) {
		if (img->pal_alpha[i] < 128) {
			img->transparent_index = i;
			img->has_alpha = true;
			break;
		}
	}
}

/*----------------------------------------------------------------------------
 * Telling formats apart
 *--------------------------------------------------------------------------*/

static const uint8_t png_sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

static bool is_pcx(const uint8_t* p, size_t n)
{
	return n >= 128 && p[0] == 0x0a && (p[1] == 0 || (p[1] >= 2 && p[1] <= 5)) && p[2] <= 1 &&
		   (p[3] == 1 || p[3] == 2 || p[3] == 4 || p[3] == 8);
}

/* The format by magic number; OP_IMG_UNKNOWN for TGA, which has none, and
 * for anything else. */
static OpImageFormat sniff(const uint8_t* p, size_t n)
{
	if (n >= 8 && memcmp(p, png_sig, 8) == 0) {
		return OP_IMG_PNG;
	}
	if (n >= 6 && (memcmp(p, "GIF87a", 6) == 0 || memcmp(p, "GIF89a", 6) == 0)) {
		return OP_IMG_GIF;
	}
	if (n >= 2 && p[0] == 'B' && p[1] == 'M') {
		return OP_IMG_BMP;
	}
	if (n >= 3 && p[0] == 0xff && p[1] == 0xd8 && p[2] == 0xff) {
		return OP_IMG_JPEG;
	}
	if (n >= 4 && memcmp(p, "8BPS", 4) == 0) {
		return OP_IMG_PSD;
	}
	if (is_pcx(p, n)) {
		return OP_IMG_PCX;
	}
	return OP_IMG_UNKNOWN;
}

/*----------------------------------------------------------------------------
 * Truecolour, through stb_image
 *--------------------------------------------------------------------------*/

static Errcode stb_info(const Src* s, OpImageFormat f, OpImageInfo* info)
{
	int w, h, comp;

	if (s->n > INT_MAX) {
		return fail(s, Err_too_big, "the file is too large");
	}
	if (!op_stb_info(s->p, (int)s->n, &w, &h, &comp)) {
		if (f == OP_IMG_UNKNOWN) {
			return fail(s, Err_pic_unknown,
						"not an image in a format read here (PNG, GIF, BMP, PCX, JPEG, TGA, PSD)");
		}
		return fail(s, Err_corrupted, "the %s header cannot be read (%s)",
					op_image_format_name(f), op_stb_failure());
	}
	info->w = w;
	info->h = h;
	info->indexed = false;
	info->format = f == OP_IMG_UNKNOWN ? OP_IMG_TGA : f;
	return check_size(s, w, h);
}

/* A JPEG's segments reach a start of scan.  stb decodes a JPEG that stops
 * before its image data into an image of whatever memory held. */
static bool jpeg_has_scan(const Src* s)
{
	size_t pos = 2;

	while (pos + 4 <= s->n) {
		int marker;

		if (s->p[pos] != 0xff) {
			return false;
		}
		marker = s->p[pos + 1];
		if (marker == 0xff) {
			pos++;
		} else if (marker == 0xda) {
			return true;
		} else if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) {
			pos += 2;
		} else {
			pos += 2 + rd16be(s->p + pos + 2);
		}
	}
	return false;
}

static Errcode stb_decode(const Src* s, OpImageFormat f, OpImage* img)
{
	OpImageInfo info;
	Errcode err = stb_info(s, f, &info);
	uint8_t* px;
	int w, h;
	size_t i, count;

	if (err < Success) {
		return err;
	}
	if (info.format == OP_IMG_JPEG && !jpeg_has_scan(s)) {
		return fail(s, Err_truncated, "the JPEG file ends before its image data");
	}
	px = op_stb_load_rgba(s->p, (int)s->n, &w, &h);
	if (px == NULL) {
		return fail(s, Err_corrupted, "the %s data cannot be decoded (%s)",
					op_image_format_name(info.format), op_stb_failure());
	}
	if (w != info.w || h != info.h) {
		op_stb_free(px);
		return fail(s, Err_corrupted, "the %s header and data disagree on the size",
					op_image_format_name(info.format));
	}
	img->w = w;
	img->h = h;
	img->indexed = false;
	img->pixels = px;
	img->format = info.format;
	img->transparent_index = -1;
	count = (size_t)w * (size_t)h;
	for (i = 0; i < count; i++) {
		if (px[i * 4 + 3] != 255) {
			img->has_alpha = true;
			break;
		}
	}
	return Success;
}

/*----------------------------------------------------------------------------
 * PNG
 *--------------------------------------------------------------------------*/

typedef struct PngHeader {
	uint32_t w, h;
	int depth, color_type, interlace;
} PngHeader;

/* The IHDR, which must be the first chunk. */
static Errcode png_header(const Src* s, PngHeader* hd)
{
	const uint8_t* c;
	int d;

	if (s->n < 8 + 8 + 13) {
		return fail(s, Err_truncated, "the PNG file ends inside its header");
	}
	c = s->p + 8;
	if (rd32be(c) != 13 || memcmp(c + 4, "IHDR", 4) != 0) {
		return fail(s, Err_corrupted, "the PNG file does not start with an IHDR chunk");
	}
	c += 8;
	hd->w = rd32be(c);
	hd->h = rd32be(c + 4);
	hd->depth = d = c[8];
	hd->color_type = c[9];
	hd->interlace = c[12];
	switch (hd->color_type) {
	case 0:
		if (d != 1 && d != 2 && d != 4 && d != 8 && d != 16) {
			goto bad_depth;
		}
		break;
	case 3:
		if (d != 1 && d != 2 && d != 4 && d != 8) {
			goto bad_depth;
		}
		break;
	case 2:
	case 4:
	case 6:
		if (d != 8 && d != 16) {
			goto bad_depth;
		}
		break;
	default:
		return fail(s, Err_corrupted, "the PNG colour type %d is not valid", hd->color_type);
	}
	if (c[10] != 0 || c[11] != 0 || hd->interlace > 1) {
		return fail(s, Err_corrupted, "the PNG header names an unknown method");
	}
	return Success;
bad_depth:
	return fail(s, Err_corrupted, "the PNG bit depth %d is not valid for colour type %d", d,
				hd->color_type);
}

/* Adam7 pass geometry; pass 0 alone describes a non-interlaced image. */
static const int a7_x0[7] = {0, 4, 0, 2, 0, 1, 0};
static const int a7_y0[7] = {0, 0, 4, 0, 2, 0, 1};
static const int a7_dx[7] = {8, 8, 4, 4, 2, 2, 1};
static const int a7_dy[7] = {8, 8, 8, 4, 4, 2, 2};

static int pass_extent(int size, int start, int step)
{
	return size > start ? (size - start + step - 1) / step : 0;
}

static int paeth(int a, int b, int c)
{
	int p = a + b - c;
	int pa = abs(p - a);
	int pb = abs(p - b);
	int pc = abs(p - c);

	if (pa <= pb && pa <= pc) {
		return a;
	}
	return pb <= pc ? b : c;
}

/* Undo the filters of rows rows of stride bytes, each led by its filter
 * type byte, in place.  Indexed pixels are at most one byte, so the filter
 * unit is one byte. */
static bool png_unfilter(uint8_t* raw, int rows, size_t stride)
{
	int y;
	size_t x;
	uint8_t* prev = NULL;

	for (y = 0; y < rows; y++) {
		uint8_t* row = raw + (size_t)y * (stride + 1);
		uint8_t* cur = row + 1;
		int type = row[0];

		for (x = 0; x < stride; x++) {
			int a = x > 0 ? cur[x - 1] : 0;
			int b = prev != NULL ? prev[x] : 0;
			int c = (x > 0 && prev != NULL) ? prev[x - 1] : 0;

			switch (type) {
			case 0:
				break;
			case 1:
				cur[x] = (uint8_t)(cur[x] + a);
				break;
			case 2:
				cur[x] = (uint8_t)(cur[x] + b);
				break;
			case 3:
				cur[x] = (uint8_t)(cur[x] + ((a + b) >> 1));
				break;
			case 4:
				cur[x] = (uint8_t)(cur[x] + paeth(a, b, c));
				break;
			default:
				return false;
			}
		}
		prev = cur;
	}
	return true;
}

static Errcode png_decode_indexed(const Src* s, const PngHeader* hd, OpImage* img)
{
	const int w = (int)hd->w;
	const int h = (int)hd->h;
	const int depth = hd->depth;
	const int passes = hd->interlace ? 7 : 1;
	size_t pos = 8;
	size_t idat_len = 0;
	size_t raw_len = 0;
	uint8_t* idat = NULL;
	uint8_t* raw = NULL;
	bool have_plte = false;
	bool seen_iend = false;
	Errcode err;
	int pass;
	size_t off;
	int got;

	/* First pass over the chunks: the palette, transparency, and how much
	 * compressed data there is. */
	while (!seen_iend) {
		uint32_t len;
		const uint8_t* type;

		if (s->n - pos < 12) {
			return fail(s, Err_truncated, "the PNG file ends before its IEND chunk");
		}
		len = rd32be(s->p + pos);
		type = s->p + pos + 4;
		if (len > s->n - pos - 12) {
			return fail(s, Err_truncated, "the PNG file ends inside a %.4s chunk",
						(const char*)type);
		}
		if (memcmp(type, "PLTE", 4) == 0) {
			uint32_t i;

			if (len == 0 || len % 3 != 0 || len > 768) {
				return fail(s, Err_corrupted, "the PNG palette has a bad length (%lu)",
							(unsigned long)len);
			}
			img->pal_count = (int)(len / 3);
			for (i = 0; i < len / 3; i++) {
				memcpy(img->pal[i], s->p + pos + 8 + i * 3, 3);
			}
			have_plte = true;
		} else if (memcmp(type, "tRNS", 4) == 0) {
			uint32_t i;

			if (!have_plte) {
				return fail(s, Err_corrupted, "the PNG tRNS chunk comes before the palette");
			}
			for (i = 0; i < len && i < 256; i++) {
				img->pal_alpha[i] = s->p[pos + 8 + i];
			}
		} else if (memcmp(type, "IDAT", 4) == 0) {
			idat_len += len; /* no overflow: each len fits in what is left of s->n */
		} else if (memcmp(type, "IEND", 4) == 0) {
			seen_iend = true;
		}
		pos += 12 + (size_t)len;
	}
	if (!have_plte) {
		return fail(s, Err_corrupted, "the indexed PNG has no palette");
	}
	if (idat_len == 0) {
		return fail(s, Err_corrupted, "the PNG has no image data");
	}

	/* Size of the filtered rows of every pass. */
	for (pass = 0; pass < passes; pass++) {
		int pw = hd->interlace ? pass_extent(w, a7_x0[pass], a7_dx[pass]) : w;
		int ph = hd->interlace ? pass_extent(h, a7_y0[pass], a7_dy[pass]) : h;

		if (pw > 0 && ph > 0) {
			raw_len += (size_t)ph * (1 + ((size_t)pw * (size_t)depth + 7) / 8);
		}
	}
	if (idat_len > INT_MAX || raw_len > INT_MAX) {
		return fail(s, Err_too_big, "the PNG image data is too large");
	}

	idat = (uint8_t*)malloc(idat_len);
	raw = (uint8_t*)malloc(raw_len);
	if (idat == NULL || raw == NULL) {
		err = fail(s, Err_no_memory, "out of memory for a %d x %d image", w, h);
		goto done;
	}
	/* Second pass: gather the IDATs; the chunk walk above has bounded them. */
	off = 0;
	pos = 8;
	for (;;) {
		uint32_t len = rd32be(s->p + pos);
		const uint8_t* type = s->p + pos + 4;

		if (memcmp(type, "IDAT", 4) == 0) {
			memcpy(idat + off, s->p + pos + 8, len);
			off += len;
		} else if (memcmp(type, "IEND", 4) == 0) {
			break;
		}
		pos += 12 + (size_t)len;
	}

	got = op_stb_inflate(raw, (int)raw_len, idat, (int)idat_len);
	if (got < 0) {
		err = fail(s, Err_corrupted, "the PNG image data is corrupt or truncated");
		goto done;
	}
	if ((size_t)got < raw_len) {
		err = fail(s, Err_truncated, "the PNG image data ends early");
		goto done;
	}

	err = alloc_indexed(s, img, w, h);
	if (err < Success) {
		goto done;
	}
	off = 0;
	for (pass = 0; pass < passes; pass++) {
		int x0 = hd->interlace ? a7_x0[pass] : 0;
		int y0 = hd->interlace ? a7_y0[pass] : 0;
		int dx = hd->interlace ? a7_dx[pass] : 1;
		int dy = hd->interlace ? a7_dy[pass] : 1;
		int pw = hd->interlace ? pass_extent(w, x0, dx) : w;
		int ph = hd->interlace ? pass_extent(h, y0, dy) : h;
		size_t stride;
		int x, y;

		if (pw <= 0 || ph <= 0) {
			continue;
		}
		stride = ((size_t)pw * (size_t)depth + 7) / 8;
		if (!png_unfilter(raw + off, ph, stride)) {
			err = fail(s, Err_corrupted, "the PNG image data has an unknown row filter");
			goto done;
		}
		for (y = 0; y < ph; y++) {
			const uint8_t* row = raw + off + (size_t)y * (stride + 1) + 1;
			uint8_t* dst = img->pixels + (size_t)(y0 + y * dy) * (size_t)w;

			for (x = 0; x < pw; x++) {
				int v;

				if (depth == 8) {
					v = row[x];
				} else {
					size_t bit = (size_t)x * (size_t)depth;
					int shift = 8 - depth - (int)(bit & 7);

					v = (row[bit >> 3] >> shift) & ((1 << depth) - 1);
				}
				dst[x0 + x * dx] = (uint8_t)v;
			}
		}
		off += (size_t)ph * (stride + 1);
	}
	note_transparency(img);
	err = Success;
done:
	free(idat);
	free(raw);
	return err;
}

static Errcode png_info(const Src* s, OpImageInfo* info)
{
	PngHeader hd;
	Errcode err = png_header(s, &hd);

	if (err < Success) {
		return err;
	}
	info->w = hd.w > INT_MAX ? INT_MAX : (int)hd.w;
	info->h = hd.h > INT_MAX ? INT_MAX : (int)hd.h;
	info->indexed = hd.color_type == 3;
	info->format = OP_IMG_PNG;
	return check_size(s, hd.w, hd.h);
}

static Errcode png_decode(const Src* s, OpImage* img)
{
	PngHeader hd;
	OpImageInfo info;
	Errcode err = png_info(s, &info);

	if (err < Success) {
		return err;
	}
	if (!info.indexed) {
		return stb_decode(s, OP_IMG_PNG, img);
	}
	png_header(s, &hd);
	img->format = OP_IMG_PNG;
	return png_decode_indexed(s, &hd, img);
}

/*----------------------------------------------------------------------------
 * GIF: the first image, on the logical screen
 *--------------------------------------------------------------------------*/

typedef struct GifFrame {
	int sw, sh;         /* logical screen */
	int x, y, w, h;     /* first image, on the screen */
	bool interlaced;
	int transparent;    /* -1 if none */
	int background;     /* background index of the global table */
	const uint8_t* pal; /* the image's colour table: local, else global */
	int pal_count;
	size_t data;        /* offset of the LZW minimum code size byte */
} GifFrame;

/* Skip a run of data sub-blocks starting at *pos. */
static bool gif_skip_blocks(const Src* s, size_t* pos)
{
	for (;;) {
		size_t len;

		if (*pos >= s->n) {
			return false;
		}
		len = s->p[*pos];
		*pos += 1;
		if (len == 0) {
			return true;
		}
		if (len > s->n - *pos) {
			return false;
		}
		*pos += len;
	}
}

/* Read up to the first image descriptor and its colour table. */
static Errcode gif_frame(const Src* s, GifFrame* f)
{
	const uint8_t* p = s->p;
	size_t pos = 13;
	const uint8_t* gct = NULL;
	int gct_count = 0;

	memset(f, 0, sizeof(*f));
	f->transparent = -1;
	if (s->n < 13) {
		return fail(s, Err_truncated, "the GIF file ends inside its header");
	}
	f->sw = (int)rd16le(p + 6);
	f->sh = (int)rd16le(p + 8);
	if (p[10] & 0x80) {
		gct_count = 2 << (p[10] & 7);
		if ((size_t)gct_count * 3 > s->n - pos) {
			return fail(s, Err_truncated, "the GIF file ends inside its colour table");
		}
		gct = p + pos;
		pos += (size_t)gct_count * 3;
		f->background = p[11];
	}
	for (;;) {
		if (pos >= s->n) {
			return fail(s, Err_truncated, "the GIF file ends before its first image");
		}
		if (p[pos] == 0x3b) {
			return fail(s, Err_corrupted, "the GIF file has no image");
		}
		if (p[pos] == 0x21) {
			if (s->n - pos < 2) {
				return fail(s, Err_truncated, "the GIF file ends inside an extension");
			}
			if (p[pos + 1] == 0xf9 && s->n - pos >= 8 && p[pos + 2] == 4) {
				/* Graphic control: flags, delay, transparent index. */
				f->transparent = (p[pos + 3] & 1) ? p[pos + 6] : -1;
			}
			pos += 2;
			if (!gif_skip_blocks(s, &pos)) {
				return fail(s, Err_truncated, "the GIF file ends inside an extension");
			}
			continue;
		}
		if (p[pos] != 0x2c) {
			return fail(s, Err_corrupted, "the GIF file has an unknown block (0x%02x)", p[pos]);
		}
		if (s->n - pos < 10) {
			return fail(s, Err_truncated, "the GIF file ends inside an image descriptor");
		}
		f->x = (int)rd16le(p + pos + 1);
		f->y = (int)rd16le(p + pos + 3);
		f->w = (int)rd16le(p + pos + 5);
		f->h = (int)rd16le(p + pos + 7);
		f->interlaced = (p[pos + 9] & 0x40) != 0;
		if (p[pos + 9] & 0x80) {
			int n = 2 << (p[pos + 9] & 7);

			pos += 10;
			if ((size_t)n * 3 > s->n - pos) {
				return fail(s, Err_truncated, "the GIF file ends inside a colour table");
			}
			f->pal = p + pos;
			f->pal_count = n;
			pos += (size_t)n * 3;
		} else {
			pos += 10;
			f->pal = gct;
			f->pal_count = gct_count;
		}
		f->data = pos;
		break;
	}
	if (f->sw == 0 || f->sh == 0) {
		/* No usable screen: the image is the picture. */
		f->sw = f->w;
		f->sh = f->h;
		f->x = f->y = 0;
	}
	return Success;
}

typedef struct LzwReader {
	const Src* s;
	size_t pos;        /* next byte in the file */
	size_t block_left; /* bytes left in the current sub-block */
	bool ended;        /* the zero-length block was reached */
	uint32_t bits;
	int nbits;
} LzwReader;

/* Next code of size bits: >= 0, or -1 when the data runs out. */
static int lzw_code(LzwReader* r, int size)
{
	while (r->nbits < size) {
		if (r->block_left == 0) {
			if (r->ended || r->pos >= r->s->n) {
				return -1;
			}
			r->block_left = r->s->p[r->pos++];
			if (r->block_left == 0) {
				r->ended = true;
				return -1;
			}
		}
		if (r->pos >= r->s->n) {
			return -1;
		}
		r->bits |= (uint32_t)r->s->p[r->pos++] << r->nbits;
		r->nbits += 8;
		r->block_left--;
	}
	{
		int code = (int)(r->bits & ((1u << size) - 1));

		r->bits >>= size;
		r->nbits -= size;
		return code;
	}
}

typedef struct Lzw {
	uint16_t prefix[4096];
	uint8_t suffix[4096];
	uint8_t first[4096];
	uint8_t stack[4096];
} Lzw;

/* Where decoded pixels go: the frame's rows in file order, placed on the
 * screen and clipped to it. */
typedef struct GifOut {
	OpImage* img;
	const GifFrame* f;
	int x, row, pass;
	size_t left; /* pixels still to come */
} GifOut;

static void gif_put(GifOut* o, uint8_t v)
{
	static const int start[4] = {0, 4, 2, 1};
	static const int step[4] = {8, 8, 4, 2};
	const GifFrame* f = o->f;
	int sx = f->x + o->x;
	int sy = f->y + o->row;

	if (o->left == 0) {
		return;
	}
	if (sx < o->img->w && sy < o->img->h) {
		o->img->pixels[(size_t)sy * (size_t)o->img->w + (size_t)sx] = v;
	}
	o->left--;
	if (++o->x < f->w) {
		return;
	}
	o->x = 0;
	if (!f->interlaced) {
		o->row++;
		return;
	}
	o->row += step[o->pass];
	while (o->row >= f->h && o->pass < 3) {
		o->pass++;
		o->row = start[o->pass];
	}
}

static Errcode gif_lzw(const Src* s, const GifFrame* f, OpImage* img)
{
	LzwReader r;
	GifOut o;
	Lzw* t;
	int min_size, clear, eoi, size, next, prev;
	Errcode err = Success;

	if (f->data >= s->n) {
		return fail(s, Err_truncated, "the GIF file ends before its image data");
	}
	min_size = s->p[f->data];
	if (min_size < 2 || min_size > 8) {
		return fail(s, Err_corrupted, "the GIF image has a bad LZW code size (%d)", min_size);
	}
	t = (Lzw*)malloc(sizeof(Lzw));
	if (t == NULL) {
		return fail(s, Err_no_memory, "out of memory");
	}
	memset(&r, 0, sizeof(r));
	r.s = s;
	r.pos = f->data + 1;
	memset(&o, 0, sizeof(o));
	o.img = img;
	o.f = f;
	o.left = (size_t)f->w * (size_t)f->h;

	clear = 1 << min_size;
	eoi = clear + 1;
	size = min_size + 1;
	next = clear + 2;
	prev = -1;
	for (next = 0; next < clear; next++) {
		t->prefix[next] = 0;
		t->suffix[next] = (uint8_t)next;
		t->first[next] = (uint8_t)next;
	}
	next = clear + 2;

	while (o.left > 0) {
		int code = lzw_code(&r, size);
		int c, sp;
		uint8_t first;

		if (code < 0 || code == eoi) {
			err = fail(s, Err_truncated, "the GIF image data ends early");
			break;
		}
		if (code == clear) {
			size = min_size + 1;
			next = clear + 2;
			prev = -1;
			continue;
		}
		if (prev < 0) {
			if (code >= clear) {
				err = fail(s, Err_corrupted, "the GIF image data is corrupt");
				break;
			}
			gif_put(&o, (uint8_t)code);
			prev = code;
			continue;
		}
		if (code > next || (code == next && next >= 4096)) {
			err = fail(s, Err_corrupted, "the GIF image data is corrupt");
			break;
		}
		/* The string for code, or for prev plus its first byte when code is
		 * the entry about to be made. */
		sp = 0;
		if (code == next) {
			t->stack[sp++] = t->first[prev];
			c = prev;
		} else {
			c = code;
		}
		while (c >= clear) {
			t->stack[sp++] = t->suffix[c];
			c = t->prefix[c];
		}
		t->stack[sp++] = (uint8_t)c;
		first = (uint8_t)c;
		while (sp > 0) {
			gif_put(&o, t->stack[--sp]);
		}
		if (next < 4096) {
			t->prefix[next] = (uint16_t)prev;
			t->suffix[next] = first;
			t->first[next] = t->first[prev];
			next++;
			if (next == (1 << size) && size < 12) {
				size++;
			}
		}
		prev = code;
	}
	free(t);
	return err;
}

static Errcode gif_info(const Src* s, OpImageInfo* info)
{
	GifFrame f;
	Errcode err = gif_frame(s, &f);

	if (err < Success) {
		/* The screen size is enough for a size, when it is there. */
		if (s->n >= 10 && rd16le(s->p + 6) != 0 && rd16le(s->p + 8) != 0) {
			f.sw = (int)rd16le(s->p + 6);
			f.sh = (int)rd16le(s->p + 8);
			if (s->msg != NULL && s->msg_size > 0) {
				s->msg[0] = '\0';
			}
		} else {
			return err;
		}
	}
	info->w = f.sw;
	info->h = f.sh;
	info->indexed = true;
	info->format = OP_IMG_GIF;
	return check_size(s, f.sw, f.sh);
}

static Errcode gif_decode(const Src* s, OpImage* img)
{
	GifFrame f;
	Errcode err = gif_frame(s, &f);
	int i;

	if (err < Success) {
		return err;
	}
	err = check_size(s, f.sw, f.sh);
	if (err < Success) {
		return err;
	}
	if (f.pal == NULL) {
		return fail(s, Err_corrupted, "the GIF file has no colour table");
	}
	if (f.w == 0 || f.h == 0) {
		return fail(s, Err_corrupted, "the GIF image has no pixels");
	}
	err = alloc_indexed(s, img, f.sw, f.sh);
	if (err < Success) {
		return err;
	}
	img->format = OP_IMG_GIF;
	img->pal_count = f.pal_count;
	for (i = 0; i < f.pal_count; i++) {
		memcpy(img->pal[i], f.pal + i * 3, 3);
	}
	if (f.transparent >= 0) {
		img->pal_alpha[f.transparent] = 0;
	}
	note_transparency(img);
	/* Screen outside the first image: transparent where there is a
	 * transparent index, else the background colour. */
	memset(img->pixels, f.transparent >= 0 ? f.transparent : f.background,
		   (size_t)f.sw * (size_t)f.sh);
	return gif_lzw(s, &f, img);
}

/*----------------------------------------------------------------------------
 * BMP: palette images are read here, the rest by stb
 *--------------------------------------------------------------------------*/

typedef struct BmpHeader {
	uint32_t data;   /* offset of the pixels */
	uint32_t hsize;  /* info header size */
	long long w, h;  /* h < 0: rows top to bottom */
	int bpp;
	uint32_t compression;
	uint32_t colours; /* 0: 1 << bpp */
} BmpHeader;

static Errcode bmp_header(const Src* s, BmpHeader* b)
{
	const uint8_t* p = s->p;

	memset(b, 0, sizeof(*b));
	if (s->n < 26) {
		return fail(s, Err_truncated, "the BMP file ends inside its header");
	}
	b->data = rd32le(p + 10);
	b->hsize = rd32le(p + 14);
	if (b->hsize == 12) {
		b->w = rd16le(p + 18);
		b->h = rd16le(p + 20);
		b->bpp = (int)rd16le(p + 24);
		return Success;
	}
	if (b->hsize < 16 || s->n < 14 + (size_t)(b->hsize < 40 ? b->hsize : 40)) {
		if (b->hsize >= 16) {
			return fail(s, Err_truncated, "the BMP file ends inside its header");
		}
		return fail(s, Err_corrupted, "the BMP header has a bad size (%lu)",
					(unsigned long)b->hsize);
	}
	b->w = (int32_t)rd32le(p + 18);
	b->h = (int32_t)rd32le(p + 22);
	b->bpp = (int)rd16le(p + 28);
	b->compression = b->hsize >= 20 ? rd32le(p + 30) : 0;
	b->colours = b->hsize >= 36 ? rd32le(p + 46) : 0;
	return Success;
}

static Errcode bmp_info(const Src* s, OpImageInfo* info)
{
	BmpHeader b;
	Errcode err = bmp_header(s, &b);
	long long h;

	if (err < Success) {
		return err;
	}
	h = b.h < 0 ? -b.h : b.h;
	info->w = b.w > INT_MAX ? INT_MAX : (b.w < 0 ? 0 : (int)b.w);
	info->h = h > INT_MAX ? INT_MAX : (int)h;
	info->indexed = b.bpp >= 1 && b.bpp <= 8;
	info->format = OP_IMG_BMP;
	return check_size(s, b.w, h);
}

static Errcode bmp_decode(const Src* s, OpImage* img)
{
	BmpHeader b;
	OpImageInfo info;
	Errcode err = bmp_info(s, &info);
	size_t pal_at, entry, count, stride, need, i;
	int w, h, y, x;
	bool top_down;

	if (err < Success) {
		return err;
	}
	if (!info.indexed) {
		return stb_decode(s, OP_IMG_BMP, img);
	}
	bmp_header(s, &b);
	if (b.bpp != 1 && b.bpp != 2 && b.bpp != 4 && b.bpp != 8) {
		return fail(s, Err_unimpl, "a %d-bit BMP is not read", b.bpp);
	}
	if (b.compression == 1 || b.compression == 2) {
		return fail(s, Err_unimpl, "RLE-compressed BMP is not read");
	}
	if (b.compression != 0) {
		return fail(s, Err_corrupted, "the BMP compression %lu is not valid for %d-bit pixels",
					(unsigned long)b.compression, b.bpp);
	}
	w = info.w;
	h = info.h;
	top_down = b.h < 0;

	/* The palette follows the info header. */
	entry = b.hsize == 12 ? 3 : 4;
	count = (size_t)1 << b.bpp;
	if (b.colours != 0 && b.colours < count) {
		count = b.colours;
	}
	pal_at = 14 + (size_t)b.hsize;
	/* A palette never runs into the pixels: where the pixels start sooner,
	 * the palette is that much shorter (the colour count may be wrong). */
	if (b.data < pal_at) {
		return fail(s, Err_corrupted, "the BMP pixel offset points into its header");
	}
	if ((b.data - pal_at) / entry < count) {
		count = (b.data - pal_at) / entry;
	}
	if (count == 0) {
		return fail(s, Err_corrupted, "the BMP file has no palette");
	}
	if (pal_at > s->n || count > (s->n - pal_at) / entry) {
		return fail(s, Err_truncated, "the BMP file ends inside its palette");
	}
	for (i = 0; i < count; i++) {
		const uint8_t* e = s->p + pal_at + i * entry;

		img->pal[i][0] = e[2];
		img->pal[i][1] = e[1];
		img->pal[i][2] = e[0];
	}

	/* Rows are padded to four bytes; the last row's padding may be missing. */
	stride = (((size_t)w * (size_t)b.bpp + 31) / 32) * 4;
	need = stride * (size_t)(h - 1) + ((size_t)w * (size_t)b.bpp + 7) / 8;
	if (b.data > s->n || need > s->n - b.data) {
		return fail(s, Err_truncated, "the BMP file ends inside its pixels");
	}
	err = alloc_indexed(s, img, w, h);
	if (err < Success) {
		return err;
	}
	img->format = OP_IMG_BMP;
	img->pal_count = (int)count;
	for (y = 0; y < h; y++) {
		const uint8_t* row = s->p + b.data + stride * (size_t)y;
		uint8_t* dst = img->pixels + (size_t)(top_down ? y : h - 1 - y) * (size_t)w;

		for (x = 0; x < w; x++) {
			size_t bit = (size_t)x * (size_t)b.bpp;
			int shift = 8 - b.bpp - (int)(bit & 7);

			dst[x] = (uint8_t)((row[bit >> 3] >> shift) & ((1 << b.bpp) - 1));
		}
	}
	note_transparency(img);
	return Success;
}

/*----------------------------------------------------------------------------
 * PCX: 8-bit, one plane, with the 256-colour palette at the end
 *--------------------------------------------------------------------------*/

static Errcode pcx_info(const Src* s, OpImageInfo* info)
{
	const uint8_t* p = s->p;
	long long w, h;

	if (s->n < 128) {
		return fail(s, Err_truncated, "the PCX file ends inside its header");
	}
	w = (long long)rd16le(p + 8) - (long long)rd16le(p + 4) + 1;
	h = (long long)rd16le(p + 10) - (long long)rd16le(p + 6) + 1;
	info->w = w < 0 ? 0 : (int)w;
	info->h = h < 0 ? 0 : (int)h;
	info->indexed = p[3] == 8 && p[65] == 1;
	info->format = OP_IMG_PCX;
	return check_size(s, w, h);
}

static Errcode pcx_decode(const Src* s, OpImage* img)
{
	const uint8_t* p = s->p;
	OpImageInfo info;
	Errcode err = pcx_info(s, &info);
	size_t bpl, total, at, end, pos;
	const uint8_t* pal;
	int i;

	if (err < Success) {
		return err;
	}
	if (!info.indexed) {
		return fail(s, Err_unimpl, "only 8-bit PCX is read (this one has %d bits in %d planes)",
					p[3], p[65]);
	}
	bpl = rd16le(p + 66);
	if (bpl < (size_t)info.w) {
		return fail(s, Err_corrupted, "the PCX line length (%lu) is shorter than its width",
					(unsigned long)bpl);
	}
	if (s->n < 128 + 769 || p[s->n - 769] != 0x0c) {
		return fail(s, Err_corrupted, "the PCX file has no 256-colour palette at its end");
	}
	pal = p + s->n - 768;
	err = alloc_indexed(s, img, info.w, info.h);
	if (err < Success) {
		return err;
	}
	img->format = OP_IMG_PCX;
	img->pal_count = 256;
	for (i = 0; i < 256; i++) {
		memcpy(img->pal[i], pal + i * 3, 3);
	}
	note_transparency(img);

	/* Runs may cross line ends, so decode one stream of h lines of bpl bytes
	 * and keep the first w of each. */
	total = bpl * (size_t)info.h;
	at = 128;
	end = s->n - 769;
	pos = 0;
	while (pos < total) {
		uint8_t v;
		size_t run = 1;

		if (at >= end) {
			op_image_free(img);
			return fail(s, Err_truncated, "the PCX image data ends early");
		}
		v = p[at++];
		if (p[2] == 1 && (v & 0xc0) == 0xc0) {
			run = v & 0x3f;
			if (at >= end) {
				op_image_free(img);
				return fail(s, Err_truncated, "the PCX image data ends early");
			}
			v = p[at++];
		}
		for (; run > 0 && pos < total; run--, pos++) {
			size_t x = pos % bpl;

			if (x < (size_t)info.w) {
				img->pixels[(pos / bpl) * (size_t)info.w + x] = v;
			}
		}
	}
	return Success;
}

/*----------------------------------------------------------------------------
 * Entry points
 *--------------------------------------------------------------------------*/

void op_image_init(OpImage* img)
{
	memset(img, 0, sizeof(*img));
	memset(img->pal_alpha, 255, sizeof(img->pal_alpha));
	img->transparent_index = -1;
}

void op_image_free(OpImage* img)
{
	free(img->pixels);
	op_image_init(img);
}

/* An empty file, or a format's header: shared by decode and info. */
static Errcode info_from(const Src* s, OpImageInfo* info)
{
	OpImageFormat f;

	memset(info, 0, sizeof(*info));
	if (s->n == 0) {
		return fail(s, Err_corrupted, "the file is empty");
	}
	f = sniff(s->p, s->n);
	switch (f) {
	case OP_IMG_PNG:
		return png_info(s, info);
	case OP_IMG_GIF:
		return gif_info(s, info);
	case OP_IMG_BMP:
		return bmp_info(s, info);
	case OP_IMG_PCX:
		return pcx_info(s, info);
	default:
		return stb_info(s, f, info);
	}
}

Errcode op_image_decode(OpImage* img, const char* name, const void* data, size_t size,
						char* msg, size_t msg_size)
{
	Src s;
	Errcode err;

	s.p = (const uint8_t*)data;
	s.n = data != NULL ? size : 0;
	s.name = name;
	s.msg = msg;
	s.msg_size = msg_size;
	if (msg != NULL && msg_size > 0) {
		msg[0] = '\0';
	}
	op_image_free(img);
	if (s.n == 0) {
		return fail(&s, Err_corrupted, "the file is empty");
	}
	if (s.n > OP_IMAGE_MAX_FILE_BYTES) {
		return fail(&s, Err_too_big, "the file is larger than %lu MB",
					(unsigned long)(OP_IMAGE_MAX_FILE_BYTES >> 20));
	}
	switch (sniff(s.p, s.n)) {
	case OP_IMG_PNG:
		err = png_decode(&s, img);
		break;
	case OP_IMG_GIF:
		err = gif_decode(&s, img);
		break;
	case OP_IMG_BMP:
		err = bmp_decode(&s, img);
		break;
	case OP_IMG_PCX:
		err = pcx_decode(&s, img);
		break;
	default:
		err = stb_decode(&s, sniff(s.p, s.n), img);
		break;
	}
	if (err < Success) {
		op_image_free(img);
	}
	return err;
}

static Errcode file_error(const Src* s, Errcode err)
{
	switch (err) {
	case Err_no_file:
		return fail(s, err, "the file cannot be opened");
	case Err_too_big:
		return fail(s, err, "the file is larger than %lu MB",
					(unsigned long)(OP_IMAGE_MAX_FILE_BYTES >> 20));
	case Err_no_memory:
		return fail(s, err, "out of memory reading the file");
	default:
		return fail(s, Err_read, "the file cannot be read");
	}
}

Errcode op_image_load(OpImage* img, const char* path, char* msg, size_t msg_size)
{
	Src s;
	char* data;
	size_t size;
	Errcode err;

	memset(&s, 0, sizeof(s));
	s.name = path;
	s.msg = msg;
	s.msg_size = msg_size;
	op_image_free(img);
	err = op_file_read(path, OP_IMAGE_MAX_FILE_BYTES, &data, &size);
	if (err < Success) {
		return file_error(&s, err);
	}
	err = op_image_decode(img, path, data, size, msg, msg_size);
	free(data);
	return err;
}

Errcode op_image_info_mem(const char* name, const void* data, size_t size, OpImageInfo* info,
						  char* msg, size_t msg_size)
{
	Src s;

	s.p = (const uint8_t*)data;
	s.n = data != NULL ? size : 0;
	s.name = name;
	s.msg = msg;
	s.msg_size = msg_size;
	if (msg != NULL && msg_size > 0) {
		msg[0] = '\0';
	}
	return info_from(&s, info);
}

Errcode op_image_info(const char* path, OpImageInfo* info, char* msg, size_t msg_size)
{
	Src s;
	char* data;
	size_t size;
	bool whole;
	Errcode err;

	memset(&s, 0, sizeof(s));
	memset(info, 0, sizeof(*info));
	s.name = path;
	s.msg = msg;
	s.msg_size = msg_size;
	err = op_file_read_head(path, INFO_HEAD_BYTES, &data, &size, &whole);
	if (err < Success) {
		return file_error(&s, err);
	}
	err = op_image_info_mem(path, data, size, info, msg, msg_size);
	free(data);
	if (err < Success && !whole && err != Err_too_big) {
		/* The header lies further in (a JPEG with a large preamble). */
		err = op_file_read(path, OP_IMAGE_MAX_FILE_BYTES, &data, &size);
		if (err < Success) {
			return file_error(&s, err);
		}
		err = op_image_info_mem(path, data, size, info, msg, msg_size);
		free(data);
	}
	return err;
}

/*----------------------------------------------------------------------------
 * From a decoded image to a frame: size, crop, palette
 *--------------------------------------------------------------------------*/

static Errcode say(char* msg, size_t msg_size, Errcode err, const char* fmt, ...)
{
	va_list ap;

	if (msg != NULL && msg_size > 0) {
		va_start(ap, fmt);
		vsnprintf(msg, msg_size, fmt, ap);
		va_end(ap);
	}
	return err;
}

void op_indexed_init(OpIndexed* out)
{
	memset(out, 0, sizeof(*out));
	out->swapped_from = -1;
}

void op_indexed_free(OpIndexed* out)
{
	free(out->pixels);
	op_indexed_init(out);
}

int op_plan_sizes(const int* ws, const int* hs, int count, int* w, int* h)
{
	int i, cropped = 0;
	int mw = 0, mh = 0;

	for (i = 0; i < count; i++) {
		if (ws[i] <= 0 || hs[i] <= 0) {
			continue;
		}
		if (mw == 0 || ws[i] < mw) {
			mw = ws[i];
		}
		if (mh == 0 || hs[i] < mh) {
			mh = hs[i];
		}
	}
	for (i = 0; i < count; i++) {
		if (ws[i] > 0 && hs[i] > 0 && (ws[i] > mw || hs[i] > mh)) {
			cropped++;
		}
	}
	*w = mw;
	*h = mh;
	return cropped;
}

/* The pixel count of img, after checking it holds an image within the
 * limits; the bounds keep every size below far inside size_t. */
static Errcode image_extent(const OpImage* img, size_t* n)
{
	if (img->pixels == NULL || img->w <= 0 || img->h <= 0) {
		return Err_bad_input;
	}
	if (img->w > OP_IMAGE_MAX_SIDE || img->h > OP_IMAGE_MAX_SIDE ||
		(size_t)img->w * (size_t)img->h > OP_IMAGE_MAX_PIXELS) {
		return Err_too_big;
	}
	*n = (size_t)img->w * (size_t)img->h;
	return Success;
}

Errcode op_image_crop(OpImage* img, int w, int h)
{
	size_t n, bpp, src_row, dst_row;
	uint8_t* shrunk;
	int top, y;
	Errcode err;

	err = image_extent(img, &n);
	if (err < Success) {
		return err;
	}
	if (w < 1 || h < 1 || w > img->w || h > img->h) {
		return Err_bad_input;
	}
	if (w == img->w && h == img->h) {
		return Success;
	}
	bpp = img->indexed ? 1 : 4;
	src_row = (size_t)img->w * bpp;
	dst_row = (size_t)w * bpp;
	top = img->h - h;
	/* Each row moves to an address no later than its own, so going down
	 * the rows never overwrites one not yet moved. */
	for (y = 0; y < h; y++) {
		memmove(img->pixels + (size_t)y * dst_row, img->pixels + (size_t)(top + y) * src_row,
				dst_row);
	}
	shrunk = (uint8_t*)realloc(img->pixels, (size_t)h * dst_row);
	if (shrunk != NULL) {
		img->pixels = shrunk;
	}
	img->w = w;
	img->h = h;
	return Success;
}

/* Indexed source: palette and indices as they are, but for the alpha key. */
static void quantize_indexed(const OpImage* img, int flags, OpIndexed* out, size_t n, char* msg,
							 size_t msg_size)
{
	uint8_t map[256];
	size_t i;
	int e;

	memcpy(out->pal, img->pal, sizeof(out->pal));
	memcpy(out->pixels, img->pixels, n);
	out->colors = img->pal_count < 0 ? 0 : img->pal_count > 256 ? 256 : img->pal_count;
	if (!(flags & OP_IMPORT_ALPHA)) {
		return;
	}
	for (e = 0; e < 256; e++) {
		map[e] = (uint8_t)e;
	}
	e = img->transparent_index;
	if (e > 0 && e < 256) {
		uint8_t c[3];

		memcpy(c, out->pal[0], 3);
		memcpy(out->pal[0], out->pal[e], 3);
		memcpy(out->pal[e], c, 3);
		map[0] = (uint8_t)e;
		map[e] = 0;
		out->swapped_from = e;
		if (out->colors < e + 1) {
			out->colors = e + 1;
		}
		say(msg, msg_size, Success,
			"transparent colour %d was moved to index 0, and colour 0 to index %d", e, e);
	}
	for (e = 0; e < 256; e++) {
		if (img->pal_alpha[e] < 128) {
			map[e] = 0;
		}
	}
	for (i = 0; i < n; i++) {
		out->pixels[i] = map[out->pixels[i]];
	}
}

/* Truecolour with at most limit colours: each gets an entry from base, in
 * order of first appearance.  False, with out's pixels part written, when
 * there are more. */
static bool quantize_exact(const OpImage* img, bool alpha, int base, int limit, OpIndexed* out,
						   size_t n)
{
	/* Open addressing; 1024 slots stay under a quarter full. */
	uint32_t keys[1024];
	uint8_t vals[1024];
	int count = 0;
	size_t i;

	memset(keys, 0, sizeof(keys));
	for (i = 0; i < n; i++) {
		const uint8_t* p = img->pixels + i * 4;
		uint32_t key;
		unsigned slot;

		if (alpha && p[3] < 128) {
			out->pixels[i] = 0;
			continue;
		}
		key = ((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]) + 1;
		slot = (unsigned)((key * 2654435761u) >> 22);
		while (keys[slot] != 0 && keys[slot] != key) {
			slot = (slot + 1) & 1023;
		}
		if (keys[slot] == 0) {
			if (count == limit) {
				return false;
			}
			keys[slot] = key;
			vals[slot] = (uint8_t)(base + count);
			memcpy(out->pal[base + count], p, 3);
			count++;
		}
		out->pixels[i] = vals[slot];
	}
	out->colors = base + count;
	return true;
}

/* 5-6-5 histogram cells: r in bits 11-15, g in 5-10, b in 0-4. */
#define CELLS 65536
static const int cell_bits[3] = {5, 6, 5};
static const int cell_shift[3] = {11, 5, 0};

static unsigned cell_of(int r, int g, int b)
{
	return (unsigned)(r >> 3) << 11 | (unsigned)(g >> 2) << 5 | (unsigned)(b >> 3);
}

typedef struct Hist {
	uint32_t* count;
	uint64_t (*sum)[3];
} Hist;

/* A median-cut box: inclusive cell ranges per channel, shrunk to the cells
 * in it that hold pixels. */
typedef struct Box {
	int lo[3], hi[3];
	uint64_t count;
	uint64_t sum[3];
} Box;

/* Shrink b to its populated cells and total it; false if it has none. */
static bool box_shrink(const Hist* hs, Box* b)
{
	int lo[3] = {INT_MAX, INT_MAX, INT_MAX}, hi[3] = {-1, -1, -1};
	int r, g, bl, c;

	b->count = 0;
	b->sum[0] = b->sum[1] = b->sum[2] = 0;
	for (r = b->lo[0]; r <= b->hi[0]; r++) {
		for (g = b->lo[1]; g <= b->hi[1]; g++) {
			for (bl = b->lo[2]; bl <= b->hi[2]; bl++) {
				unsigned cell = (unsigned)r << 11 | (unsigned)g << 5 | (unsigned)bl;
				int v[3];

				if (hs->count[cell] == 0) {
					continue;
				}
				v[0] = r;
				v[1] = g;
				v[2] = bl;
				for (c = 0; c < 3; c++) {
					if (v[c] < lo[c]) {
						lo[c] = v[c];
					}
					if (v[c] > hi[c]) {
						hi[c] = v[c];
					}
					b->sum[c] += hs->sum[cell][c];
				}
				b->count += hs->count[cell];
			}
		}
	}
	if (b->count == 0) {
		return false;
	}
	for (c = 0; c < 3; c++) {
		b->lo[c] = lo[c];
		b->hi[c] = hi[c];
	}
	return true;
}

/* The longest side of b in 8-bit units, and its channel. */
static int box_extent(const Box* b, int* axis)
{
	int c, best = 0;

	*axis = 0;
	for (c = 0; c < 3; c++) {
		int e = (b->hi[c] - b->lo[c]) << (8 - cell_bits[c]);

		if (e > best) {
			best = e;
			*axis = c;
		}
	}
	return best;
}

/* Split b at the pixel median of its longest side into b and *nb. */
static void box_split(const Hist* hs, Box* b, Box* nb)
{
	uint64_t slice[64];
	uint64_t half, cum = 0;
	int axis, s, r, g, bl;

	box_extent(b, &axis);
	memset(slice, 0, sizeof(slice));
	for (r = b->lo[0]; r <= b->hi[0]; r++) {
		for (g = b->lo[1]; g <= b->hi[1]; g++) {
			for (bl = b->lo[2]; bl <= b->hi[2]; bl++) {
				unsigned cell = (unsigned)r << 11 | (unsigned)g << 5 | (unsigned)bl;
				int v = axis == 0 ? r : axis == 1 ? g : bl;

				slice[v] += hs->count[cell];
			}
		}
	}
	half = b->count / 2;
	for (s = b->lo[axis]; s < b->hi[axis] - 1; s++) {
		cum += slice[s];
		if (cum >= half) {
			break;
		}
	}
	*nb = *b;
	b->hi[axis] = s;
	nb->lo[axis] = s + 1;
	box_shrink(hs, b);
	box_shrink(hs, nb);
}

static const uint8_t bayer4[4][4] = {
	{0, 8, 2, 10},
	{12, 4, 14, 6},
	{3, 11, 1, 9},
	{15, 7, 13, 5},
};

/* The nearest of k centres to (r, g, b); the first of equals. */
static int nearest(const double (*ctr)[3], int k, double r, double g, double b)
{
	double best = 1e30;
	int i, bi = 0;

	for (i = 0; i < k; i++) {
		double dr = ctr[i][0] - r, dg = ctr[i][1] - g, db = ctr[i][2] - b;
		double d = dr * dr + dg * dg + db * db;

		if (d < best) {
			best = d;
			bi = i;
		}
	}
	return bi;
}

#define KMEANS_PASSES 4

/* Truecolour with more colours than entries: median cut over the 5-6-5
 * histogram into at most limit boxes, a few k-means passes over the cells,
 * then each pixel through its cell to an entry from base. */
static Errcode quantize_cut(const OpImage* img, int flags, int base, int limit, OpIndexed* out,
							size_t n)
{
	bool alpha = (flags & OP_IMPORT_ALPHA) != 0;
	Hist hs;
	Box boxes[256];
	double ctr[256][3];
	double acc[256][4];
	uint16_t* cells = NULL; /* populated cells */
	uint16_t* lut = NULL;   /* cell to entry, 0xffff until asked */
	unsigned ncells = 0, cell;
	int nbox = 0, i, c, pass;
	size_t p;
	Errcode err = Err_no_memory;

	hs.count = (uint32_t*)calloc(CELLS, sizeof(*hs.count));
	hs.sum = (uint64_t (*)[3])calloc(CELLS, sizeof(*hs.sum));
	cells = (uint16_t*)malloc(CELLS * sizeof(*cells));
	lut = (uint16_t*)malloc(CELLS * sizeof(*lut));
	if (hs.count == NULL || hs.sum == NULL || cells == NULL || lut == NULL) {
		goto done;
	}
	for (p = 0; p < n; p++) {
		const uint8_t* px = img->pixels + p * 4;

		if (alpha && px[3] < 128) {
			continue;
		}
		cell = cell_of(px[0], px[1], px[2]);
		hs.count[cell]++;
		for (c = 0; c < 3; c++) {
			hs.sum[cell][c] += px[c];
		}
	}

	/* Median cut: split the box with the most pixels times length. */
	for (c = 0; c < 3; c++) {
		boxes[0].lo[c] = 0;
		boxes[0].hi[c] = (1 << cell_bits[c]) - 1;
	}
	if (box_shrink(&hs, &boxes[0])) {
		nbox = 1;
	}
	while (nbox > 0 && nbox < limit) {
		uint64_t best = 0;
		int bi = -1, axis;

		for (i = 0; i < nbox; i++) {
			uint64_t score = boxes[i].count * (uint64_t)box_extent(&boxes[i], &axis);

			if (score > best) {
				best = score;
				bi = i;
			}
		}
		if (bi < 0) {
			break; /* every box is a single cell */
		}
		box_split(&hs, &boxes[bi], &boxes[nbox]);
		nbox++;
	}
	for (i = 0; i < nbox; i++) {
		for (c = 0; c < 3; c++) {
			ctr[i][c] = (double)boxes[i].sum[c] / (double)boxes[i].count;
		}
	}

	/* k-means over the populated cells, each at the mean of its pixels. */
	for (cell = 0; cell < CELLS; cell++) {
		if (hs.count[cell] != 0) {
			cells[ncells++] = (uint16_t)cell;
		}
	}
	for (pass = 0; pass < KMEANS_PASSES && nbox > 1; pass++) {
		memset(acc, 0, sizeof(acc));
		for (p = 0; p < ncells; p++) {
			unsigned ce = cells[p];
			double w = hs.count[ce];
			double m[3];

			for (c = 0; c < 3; c++) {
				m[c] = (double)hs.sum[ce][c] / w;
			}
			i = nearest((const double (*)[3])ctr, nbox, m[0], m[1], m[2]);
			for (c = 0; c < 3; c++) {
				acc[i][c] += (double)hs.sum[ce][c];
			}
			acc[i][3] += w;
		}
		for (i = 0; i < nbox; i++) {
			if (acc[i][3] > 0) {
				for (c = 0; c < 3; c++) {
					ctr[i][c] = acc[i][c] / acc[i][3];
				}
			}
		}
	}
	for (i = 0; i < nbox; i++) {
		for (c = 0; c < 3; c++) {
			int v = (int)(ctr[i][c] + 0.5);

			out->pal[base + i][c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
			ctr[i][c] = out->pal[base + i][c];
		}
	}

	/* Map pixels through their cells: a populated cell by its mean, any
	 * other (reached by the dither) by its middle. */
	for (cell = 0; cell < CELLS; cell++) {
		lut[cell] = 0xffff;
	}
	for (p = 0; p < n; p++) {
		const uint8_t* px = img->pixels + p * 4;
		int v[3];

		if (alpha && px[3] < 128) {
			out->pixels[p] = 0;
			continue;
		}
		for (c = 0; c < 3; c++) {
			v[c] = px[c];
		}
		if (flags & OP_IMPORT_DITHER) {
			size_t x = p % (size_t)img->w, y = p / (size_t)img->w;
			int d = bayer4[y & 3][x & 3] - 8;

			for (c = 0; c < 3; c++) {
				v[c] += d;
				v[c] = v[c] < 0 ? 0 : v[c] > 255 ? 255 : v[c];
			}
		}
		cell = cell_of(v[0], v[1], v[2]);
		if (lut[cell] == 0xffff) {
			double m[3];

			for (c = 0; c < 3; c++) {
				int k = (int)(cell >> cell_shift[c]) & ((1 << cell_bits[c]) - 1);
				int step = 1 << (8 - cell_bits[c]);

				m[c] = hs.count[cell] != 0 ? (double)hs.sum[cell][c] / hs.count[cell]
										   : k * step + (step - 1) / 2.0;
			}
			lut[cell] = (uint16_t)nearest((const double (*)[3])ctr, nbox, m[0], m[1], m[2]);
		}
		out->pixels[p] = (uint8_t)(base + lut[cell]);
	}
	out->colors = base + nbox;
	out->quantized = true;
	err = Success;
done:
	free(hs.count);
	free(hs.sum);
	free(cells);
	free(lut);
	return err;
}

Errcode op_image_quantize(const OpImage* img, int flags, OpIndexed* out, char* msg, size_t msg_size)
{
	size_t n;
	int i;
	Errcode err;

	op_indexed_free(out);
	say(msg, msg_size, Success, "%s", "");
	err = image_extent(img, &n);
	if (err == Err_bad_input) {
		return say(msg, msg_size, err, "there is no image");
	}
	if (err < Success) {
		return say(msg, msg_size, err, "the image is too large (%d x %d)", img->w, img->h);
	}
	out->pixels = (uint8_t*)malloc(n);
	if (out->pixels == NULL) {
		return say(msg, msg_size, Err_no_memory, "out of memory for a %d x %d image", img->w,
				   img->h);
	}
	out->w = img->w;
	out->h = img->h;
	if (img->indexed) {
		quantize_indexed(img, flags, out, n, msg, msg_size);
	} else {
		bool alpha = (flags & OP_IMPORT_ALPHA) != 0;
		int base = alpha ? 1 : 0;

		if (!quantize_exact(img, alpha, base, 256 - base, out, n)) {
			memset(out->pal, 0, sizeof(out->pal));
			err = quantize_cut(img, flags, base, 256 - base, out, n);
			if (err < Success) {
				op_indexed_free(out);
				return say(msg, msg_size, err, "out of memory reducing the colours");
			}
		}
	}
	for (i = 0; i < 256; i++) {
		out->rgb[i] = (uint32_t)out->pal[i][0] << 16 | (uint32_t)out->pal[i][1] << 8 |
					  (uint32_t)out->pal[i][2];
	}
	return Success;
}

Errcode op_image_import(OpImage* img, int w, int h, int flags, OpIndexed* out, char* msg,
						size_t msg_size)
{
	Errcode err;

	op_indexed_free(out);
	err = op_image_crop(img, w, h);
	if (err == Err_bad_input) {
		return say(msg, msg_size, err, "cannot crop a %d x %d image to %d x %d", img->w, img->h, w,
				   h);
	}
	if (err < Success) {
		return say(msg, msg_size, err, "the image is too large (%d x %d)", img->w, img->h);
	}
	return op_image_quantize(img, flags, out, msg, msg_size);
}
