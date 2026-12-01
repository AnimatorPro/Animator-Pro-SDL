/* golden_frame.c - see golden_frame.h */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "cmap.h"
#include "jimk.h"
#include "rastcall.h"
#include "rcel.h"
#include "wndo.h"

#include "golden_frame.h"
#include "present.h"
#include "tagrast.h"

#ifdef UI_CLASS_SPIKE
#include <stdint.h>

#include "uiclass.h"

/* Spike build: the presented frame is the class-aware conversion plus the
 * cursor sprite, as pj_sdl_flip_window_surface() draws it. */
static int capture_presented(Rcel* vis, GoldenFrame* out)
{
	uint32_t pic[256];
	uint32_t* px;
	const UBYTE* index = ((Raster*)vis)->hw.bm.bp[0];
	int i;

	for (i = 0; i < 256; i++) {
		const Rgb3* c = &vis->cmap->ctab[i];
		pic[i] = ((uint32_t)c->r << 16) | ((uint32_t)c->g << 8) | c->b;
	}
	if ((px = (uint32_t*)malloc((size_t)vis->width * vis->height * sizeof(*px))) == NULL) {
		return -1;
	}
	if (!golden_frame_alloc(out, vis->width, vis->height)) {
		free(px);
		return -1;
	}
	pj_uiclass_present(index, pj_uiclass_plane((Raster*)vis), (int)((Raster*)vis)->hw.bm.bpr, vis->width,
					   vis->height, pic, px, vis->width);
	for (i = 0; i < vis->width * vis->height; i++) {
		out->rgb[3 * i + 0] = (unsigned char)(px[i] >> 16);
		out->rgb[3 * i + 1] = (unsigned char)(px[i] >> 8);
		out->rgb[3 * i + 2] = (unsigned char)px[i];
	}
	free(px);
	return 0;
}
#endif

#ifndef GOLDEN_DIR
#define GOLDEN_DIR "tests/golden"
#endif

/* .gfr: "GFR1", width and height as little-endian uint32, then RGB bytes. */
static const unsigned char gfr_magic[4] = {'G', 'F', 'R', '1'};

static char golden_dir[1024] = GOLDEN_DIR;

bool golden_frame_alloc(GoldenFrame* f, int w, int h)
{
	memset(f, 0, sizeof(*f));
	if (w <= 0 || h <= 0) {
		return false;
	}
	f->rgb = (unsigned char*)calloc((size_t)w * (size_t)h, 3);
	if (f->rgb == NULL) {
		return false;
	}
	f->width = w;
	f->height = h;
	return true;
}

void golden_frame_free(GoldenFrame* f)
{
	free(f->rgb);
	memset(f, 0, sizeof(*f));
}

/* The frame as pj_sdl_flip_window_surface() presents it: the index plane,
 * and the class plane when the screen has one, through pj_present_compose(). */
int golden_capture_screen(GoldenFrame* out)
{
	Rcel* vis;
	uint8_t* index;
	uint32_t* px;
	const UBYTE* cls;
	size_t i, n;
	int y;

	memset(out, 0, sizeof(*out));
	if (vb.screen == NULL || (vis = vb.screen->viscel) == NULL || vis->cmap == NULL) {
		return -1;
	}
#ifdef UI_CLASS_SPIKE
	if (pj_uiclass_plane((Raster*)vis) != NULL) {
		return capture_presented(vis, out);
	}
#endif
	n = (size_t)vis->width * (size_t)vis->height;
	index = (uint8_t*)malloc(n);
	px = (uint32_t*)malloc(n * sizeof(*px));
	if (index == NULL || px == NULL || !golden_frame_alloc(out, vis->width, vis->height)) {
		free(index);
		free(px);
		return -1;
	}
	for (y = 0; y < out->height; y++) {
		pj_get_hseg(vis, index + (size_t)y * out->width, 0, y, out->width);
	}
	cls = pj_tagrast_class_plane((Raster*)vis);
	pj_present_compose(px, out->width, out->width, out->height, index, out->width, cls,
					   cls != NULL ? (int)((Raster*)vis)->hw.bm.bpr : 0);
	for (i = 0; i < n; i++) {
		out->rgb[3 * i + 0] = (unsigned char)(px[i] >> 16);
		out->rgb[3 * i + 1] = (unsigned char)(px[i] >> 8);
		out->rgb[3 * i + 2] = (unsigned char)px[i];
	}
	free(index);
	free(px);
	return 0;
}

void golden_set_dir(const char* dir)
{
	snprintf(golden_dir, sizeof(golden_dir), "%s", dir != NULL ? dir : GOLDEN_DIR);
}

static void put_u32(unsigned char* b, unsigned long v)
{
	b[0] = (unsigned char)(v & 0xFF);
	b[1] = (unsigned char)((v >> 8) & 0xFF);
	b[2] = (unsigned char)((v >> 16) & 0xFF);
	b[3] = (unsigned char)((v >> 24) & 0xFF);
}

static unsigned long get_u32(const unsigned char* b)
{
	return (unsigned long)b[0] | ((unsigned long)b[1] << 8) | ((unsigned long)b[2] << 16) |
		   ((unsigned long)b[3] << 24);
}

int golden_write(const GoldenFrame* f, const char* path)
{
	unsigned char hdr[12];
	size_t n = (size_t)f->width * (size_t)f->height * 3;
	FILE* fp;
	int ok;

	if (f->rgb == NULL || (fp = fopen(path, "wb")) == NULL) {
		return -1;
	}
	memcpy(hdr, gfr_magic, 4);
	put_u32(hdr + 4, (unsigned long)f->width);
	put_u32(hdr + 8, (unsigned long)f->height);
	ok = fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr) && fwrite(f->rgb, 1, n, fp) == n;
	if (fclose(fp) != 0) {
		ok = 0;
	}
	return ok ? 0 : -1;
}

int golden_read(GoldenFrame* out, const char* path)
{
	unsigned char hdr[12];
	unsigned long w, h;
	FILE* fp;
	int ok;

	memset(out, 0, sizeof(*out));
	if ((fp = fopen(path, "rb")) == NULL) {
		return -1;
	}
	if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr) || memcmp(hdr, gfr_magic, 4) != 0) {
		fclose(fp);
		return -1;
	}
	w = get_u32(hdr + 4);
	h = get_u32(hdr + 8);
	if (w == 0 || h == 0 || w > 65535 || h > 65535 || !golden_frame_alloc(out, (int)w, (int)h)) {
		fclose(fp);
		return -1;
	}
	ok = fread(out->rgb, 1, (size_t)w * h * 3, fp) == (size_t)w * h * 3 && fgetc(fp) == EOF;
	fclose(fp);
	if (!ok) {
		golden_frame_free(out);
		return -1;
	}
	return 0;
}

static bool update_requested(void)
{
	const char* v = getenv("GOLDEN_UPDATE");

	return v != NULL && strcmp(v, "1") == 0;
}

int golden_compare_ex(const GoldenFrame* f, const char* name, GoldenDiff* diff)
{
	return golden_compare_where_ex(f, name, NULL, diff);
}

int golden_compare_where_ex(const GoldenFrame* f, const char* name, const unsigned char* where,
							GoldenDiff* diff)
{
	char path[1100];
	GoldenFrame g;
	GoldenDiff local;
	size_t i, n;
	int result = 0;

	if (diff == NULL) {
		diff = &local;
	}
	memset(diff, 0, sizeof(*diff));
	snprintf(path, sizeof(path), "%s/%s.gfr", golden_dir, name);

	if (update_requested()) {
		return golden_write(f, path) == 0 ? 0 : -1;
	}
	if (golden_read(&g, path) != 0 || g.width != f->width || g.height != f->height) {
		golden_frame_free(&g);
		diff->size_mismatch = true;
		return -1;
	}
	n = (size_t)f->width * (size_t)f->height * 3;
	for (i = 0; i < n; i += 3) {
		if (where != NULL && where[i / 3] == 0) {
			continue;
		}
		if (memcmp(g.rgb + i, f->rgb + i, 3) != 0) {
			size_t px = i / 3;

			diff->x = (int)(px % (size_t)f->width);
			diff->y = (int)(px / (size_t)f->width);
			memcpy(diff->expected, g.rgb + i, 3);
			memcpy(diff->actual, f->rgb + i, 3);
			result = 1;
			break;
		}
	}
	golden_frame_free(&g);
	return result;
}

int golden_compare(const GoldenFrame* f, const char* name)
{
	return golden_compare_where(f, name, NULL);
}

int golden_compare_where(const GoldenFrame* f, const char* name, const unsigned char* where)
{
	GoldenDiff d;
	int result = golden_compare_where_ex(f, name, where, &d);

	if (result != 0) {
		if (d.size_mismatch) {
			fprintf(stderr, "golden %s: %s/%s.gfr missing, unreadable or not %dx%d\n", name,
					golden_dir, name, f->width, f->height);
		} else {
			fprintf(stderr,
					"golden %s: first difference at (%d, %d): expected RGB (%d, %d, %d), "
					"actual RGB (%d, %d, %d)\n",
					name, d.x, d.y, d.expected[0], d.expected[1], d.expected[2], d.actual[0],
					d.actual[1], d.actual[2]);
		}
	}
	return result;
}

static char* read_whole_file(const char* path, size_t* len)
{
	FILE* fp;
	char* buf = NULL;
	size_t cap = 0, n = 0, got;

	*len = 0;
	if ((fp = fopen(path, "rb")) == NULL) {
		return NULL;
	}
	for (;;) {
		if (n == cap) {
			char* more;

			cap = cap ? cap * 2 : 4096;
			if ((more = (char*)realloc(buf, cap)) == NULL) {
				free(buf);
				fclose(fp);
				return NULL;
			}
			buf = more;
		}
		got = fread(buf + n, 1, cap - n, fp);
		n += got;
		if (got == 0) {
			break;
		}
	}
	fclose(fp);
	*len = n;
	return buf;
}

int golden_compare_text(const char* actual_path, const char* name)
{
	char path[1100];
	char *want, *got;
	size_t want_len, got_len, i, line = 1, line_start = 0;
	int result = 0;

	snprintf(path, sizeof(path), "%s/%s.txt", golden_dir, name);
	if ((got = read_whole_file(actual_path, &got_len)) == NULL) {
		fprintf(stderr, "golden %s: cannot read %s\n", name, actual_path);
		return -1;
	}
	if (update_requested()) {
		FILE* fp = fopen(path, "wb");

		result = -1;
		if (fp != NULL) {
			result = fwrite(got, 1, got_len, fp) == got_len ? 0 : -1;
			if (fclose(fp) != 0) {
				result = -1;
			}
		}
		free(got);
		return result;
	}
	if ((want = read_whole_file(path, &want_len)) == NULL) {
		fprintf(stderr, "golden %s: %s missing or unreadable\n", name, path);
		free(got);
		return -1;
	}
	for (i = 0; i < want_len && i < got_len; i++) {
		if (want[i] != got[i]) {
			break;
		}
		if (want[i] == '\n') {
			line++;
			line_start = i + 1;
		}
	}
	if (i < want_len || i < got_len) {
		size_t e = line_start, a = line_start;

		while (e < want_len && want[e] != '\n') {
			e++;
		}
		while (a < got_len && got[a] != '\n') {
			a++;
		}
		fprintf(stderr, "golden %s: text differs at line %lu\n  expected: %.*s\n  actual:   %.*s\n",
				name, (unsigned long)line, (int)(e - line_start), want + line_start,
				(int)(a - line_start), got + line_start);
		result = 1;
	}
	free(want);
	free(got);
	return result;
}

int golden_dump_png(const GoldenFrame* f, const char* path)
{
	if (f->rgb == NULL) {
		return -1;
	}
	return stbi_write_png(path, f->width, f->height, 3, f->rgb, f->width * 3) ? 0 : -1;
}
