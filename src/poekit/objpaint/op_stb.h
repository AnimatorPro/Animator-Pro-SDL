/* op_stb.h - objpaint.poe: the parts of stb_image the module uses.
 *
 * stb_image is compiled into the module privately (op_stb.c), limited to the
 * truecolour formats it decodes for the module and to its zlib inflater. */
#ifndef OP_STB_H
#define OP_STB_H

/* Width, height and channel count from the header of a PNG, BMP, TGA, JPEG
 * or PSD in memory; 0 if stb does not recognise it. */
int op_stb_info(const void* data, int len, int* w, int* h, int* comp);

/* Decode to w * h * 4 bytes of RGBA; NULL on failure (op_stb_failure says
 * why).  Free with op_stb_free. */
unsigned char* op_stb_load_rgba(const void* data, int len, int* w, int* h);
void op_stb_free(void* p);

/* stb's reason for the last failure, as a short phrase. */
const char* op_stb_failure(void);

/* Inflate a zlib stream (with its header) into out, which holds out_len
 * bytes; the number of bytes written, or -1 if the stream is corrupt,
 * truncated or longer than out_len. */
int op_stb_inflate(void* out, int out_len, const void* in, int in_len);

#endif /* OP_STB_H */
