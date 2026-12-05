/* op_image.h - objpaint.poe: texture files decoded into memory.
 *
 * Truecolour images (PNG, TGA, BMP, JPEG, PSD) are decoded by stb_image to
 * RGBA8.  Indexed images (palette PNG, 8-bit PCX, palette BMP, GIF) are read
 * by the module itself and kept indexed: the palette in file order and the
 * pixel indices exactly as stored, never through RGB.  The format is told by
 * the file's contents, not its name.
 *
 * Texture files are user files: truncated, corrupt, oversized and unknown
 * files are refused with an error and a message naming the file and the
 * reason; nothing is read outside the file's bytes and no size computation
 * can overflow.
 *
 * A decoded image then becomes a frame: cropped to the size shared by all
 * textures and reduced to indexed pixels with a 256-entry palette. */
#ifndef OP_IMAGE_H
#define OP_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stdtypes.h"
#include "errcodes.h"

/* Largest image decoded: per side, in pixels, and the largest file read. */
#define OP_IMAGE_MAX_SIDE 16384
#define OP_IMAGE_MAX_PIXELS ((size_t)1 << 26)
#define OP_IMAGE_MAX_FILE_BYTES ((size_t)1 << 28)

/* Room for a message from the calls below. */
#define OP_IMAGE_MSG_SIZE 512

typedef enum {
	OP_IMG_UNKNOWN = 0,
	OP_IMG_PNG,
	OP_IMG_GIF,
	OP_IMG_BMP,
	OP_IMG_PCX,
	OP_IMG_JPEG,
	OP_IMG_TGA,
	OP_IMG_PSD,
} OpImageFormat;

typedef struct OpImage {
	int w, h;
	bool indexed;
	/* Rows top to bottom.  Indexed: w * h palette indices.  Otherwise
	 * w * h * 4 bytes of R, G, B, A. */
	uint8_t* pixels;
	/* Indexed only: the file's palette in file order; entries past pal_count
	 * are zero.  Pixel indices are kept even where they lie past pal_count. */
	uint8_t pal[256][3];
	uint8_t pal_alpha[256]; /* 255 unless the file gives an entry less */
	int pal_count;
	/* Indexed: the lowest entry with alpha below 128, or -1.  Always -1 for
	 * truecolour. */
	int transparent_index;
	/* Indexed: some entry has alpha below 128.  Truecolour: some pixel has
	 * alpha below 255. */
	bool has_alpha;
	OpImageFormat format;
} OpImage;

/* What can be learned from a file's header. */
typedef struct OpImageInfo {
	int w, h;
	bool indexed;
	OpImageFormat format;
} OpImageInfo;

void op_image_init(OpImage* img);

/* Free the pixels and leave img as after init. */
void op_image_free(OpImage* img);

/* Decode the image file at path (UTF-8) into img, replacing what it held.
 * On failure img is left empty and msg (msg_size bytes, may be NULL) says
 * "<path>: <reason>".  Errors: Err_no_file, Err_read, Err_too_big (the file
 * or the image is beyond the limits above), Err_no_memory, Err_pic_unknown
 * (not an image format read here), Err_unimpl (a variant not read, such as
 * 24-bit PCX), Err_truncated, Err_corrupted. */
Errcode op_image_load(OpImage* img, const char* path, char* msg, size_t msg_size);

/* The same from a file's bytes in memory; name stands for the file in msg. */
Errcode op_image_decode(OpImage* img, const char* name, const void* data, size_t size,
						char* msg, size_t msg_size);

/* The size and kind of the image at path, from its header.  Only the start
 * of the file is read when that holds the header; nothing is decoded.  The
 * size limits are applied as for a load. */
Errcode op_image_info(const char* path, OpImageInfo* info, char* msg, size_t msg_size);

/* The same from bytes in memory. */
Errcode op_image_info_mem(const char* name, const void* data, size_t size, OpImageInfo* info,
						  char* msg, size_t msg_size);

/* "PNG", "GIF", ...; "unknown" for OP_IMG_UNKNOWN. */
const char* op_image_format_name(OpImageFormat f);

/*----------------------------------------------------------------------------
 * From a decoded image to a frame: size, crop, palette
 *--------------------------------------------------------------------------*/

/* Flags for op_image_quantize and op_image_import. */
#define OP_IMPORT_ALPHA 0x1  /* index 0 is transparent: alpha below 128 goes to 0 */
#define OP_IMPORT_DITHER 0x2 /* ordered (Bayer 4 x 4) dither where colours are merged */

/* A frame's worth of indexed pixels and their palette. */
typedef struct OpIndexed {
	int w, h;
	uint8_t* pixels; /* w * h indices, rows top to bottom */
	uint8_t pal[256][3];
	uint32_t rgb[256]; /* pal as 0x00RRGGBB */
	/* Entries that hold the image's colours, from 0; the rest are black.
	 * With OP_IMPORT_ALPHA entry 0 is the transparent one and counts. */
	int colors;
	bool quantized;   /* colours were merged by median cut */
	int swapped_from; /* indexed source: the transparent entry moved to 0, else -1 */
} OpIndexed;

void op_indexed_init(OpIndexed* out);
void op_indexed_free(OpIndexed* out);

/* The one size every texture is cropped to: the least width and the least
 * height of the count sizes, taken independently.  Sizes with a width or
 * height of 0 or less (not known) are left out; with none left *w and *h are
 * 0.  Returns how many of the sizes are larger than the target either way,
 * that is how many will be cropped. */
int op_plan_sizes(const int* ws, const int* hs, int count, int* w, int* h);

/* Crop img to w x h in place, keeping the bottom-left corner (the one UV
 * (0, 0) maps to): columns 0 .. w-1 and rows img->h - h .. img->h - 1
 * counted from the top.  Nothing is scaled or padded, so w and h must be
 * from 1 to the image's own size: Err_bad_input otherwise or when img holds
 * no image, Err_too_big for an image beyond the limits above. */
Errcode op_image_crop(OpImage* img, int w, int h);

/* The indexed pixels and palette of img, replacing what out held (it is left
 * empty on failure).
 *
 * - Indexed source: palette and indices as they are.  With OP_IMPORT_ALPHA,
 *   a transparent entry other than 0 (img->transparent_index) trades places
 *   with entry 0, pixels included, and msg says so; pixels of any entry with
 *   alpha below 128 become 0.
 * - Truecolour source with at most 256 colours (255 with OP_IMPORT_ALPHA):
 *   those colours exactly, in order of first appearance (from 1 with alpha).
 * - More colours: median cut over a 5-6-5 histogram, refined by k-means, to
 *   256 entries (255 from 1 with alpha); OP_IMPORT_DITHER dithers the mapping
 *   with a Bayer 4 x 4 pattern.
 * - With OP_IMPORT_ALPHA, truecolour pixels with alpha below 128 become 0,
 *   whose colour is black.  Without it alpha is ignored.
 *
 * No entry is set aside for anything but the image.  msg (may be NULL) is
 * set to "" or to a warning on success, and to the reason on failure:
 * Err_bad_input (no image), Err_too_big (beyond the limits above),
 * Err_no_memory. */
Errcode op_image_quantize(const OpImage* img, int flags, OpIndexed* out, char* msg,
						  size_t msg_size);

/* Crop img to w x h (op_image_crop) and then quantize it, so the palette is
 * made from the pixels that are kept. */
Errcode op_image_import(OpImage* img, int w, int h, int flags, OpIndexed* out, char* msg,
						size_t msg_size);

#endif /* OP_IMAGE_H */
