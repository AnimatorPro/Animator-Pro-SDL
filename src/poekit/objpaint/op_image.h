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
 * can overflow. */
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

#endif /* OP_IMAGE_H */
