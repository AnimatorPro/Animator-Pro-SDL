/* op_stb.c - objpaint.poe: stb_image, compiled privately.  See op_stb.h. */
#include "op_stb.h"

#include "op_image.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_ONLY_JPEG
#define STBI_ONLY_PSD
#define STBI_MAX_DIMENSIONS OP_IMAGE_MAX_SIDE
/* stb's one global, kept out of the way of any other copy of stb_image. */
#define stbi__g_failure_reason op_stbi__g_failure_reason

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244 4245 4456 4457 4505 4701 4703)
#endif

#include "stb_image.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

int op_stb_info(const void* data, int len, int* w, int* h, int* comp)
{
	return stbi_info_from_memory((const stbi_uc*)data, len, w, h, comp);
}

unsigned char* op_stb_load_rgba(const void* data, int len, int* w, int* h)
{
	int comp;

	return stbi_load_from_memory((const stbi_uc*)data, len, w, h, &comp, 4);
}

void op_stb_free(void* p)
{
	stbi_image_free(p);
}

const char* op_stb_failure(void)
{
	const char* r = stbi_failure_reason();

	return r != NULL ? r : "unknown error";
}

int op_stb_inflate(void* out, int out_len, const void* in, int in_len)
{
	return stbi_zlib_decode_buffer((char*)out, out_len, (const char*)in, in_len);
}
