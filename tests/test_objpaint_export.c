/* test_objpaint_export.c - objpaint/export.poc in the headless Animator
 * fixture: the real objpaint.poe loads a fixture model, the script turns its
 * textures into frames and exports them through the host's picture drivers
 * (objpaint_export_run.poc).  The tests then read what was written: the
 * PNGs' palette and indices, the BMP's size, the tRNS chunk, the MTL.
 *
 * The undo test runs the same script twice, without and with the export,
 * and compares how many undo steps each left. */
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "cmap.h"
#include "flx.h"
#include "gif_lib.h"
#include "jfile.h"
#include "miniz.h"
#include "op_fixture.h"
#include "picdrive.h"
#include "qpoco.h"
#include "u8file.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "wildlist.h"

static void* quiet_token;

static void test_setup(void)
{
}

static void finish(void)
{
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	undo_cleanup();
	undo_fixture_cleanup();
}

static void test_teardown(void)
{
	finish();
}

static int start(void)
{
	if (undo_fixture_init(3) < Success) {
		return -1;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	return undo_init() >= Success ? 0 : -1;
}

static const char* at(const char* rel)
{
	static char buf[8][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 8;
	snprintf(b, sizeof(buf[0]), "%s/%s", undo_fixture_dir(), rel);
	return b;
}

static int copy_file(const char* from, const char* to, const char* prefix)
{
	char buf[8192];
	size_t n;
	int err = 0;
	FILE* in = pj_fopen_utf8(from, "rb");
	FILE* out;

	if (in == NULL) {
		return -1;
	}
	out = pj_fopen_utf8(to, "wb");
	if (out == NULL) {
		fclose(in);
		return -1;
	}
	if (prefix != NULL) {
		fputs(prefix, out);
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			err = -1;
			break;
		}
	}
	if (ferror(in)) {
		err = -1;
	}
	fclose(in);
	if (fclose(out) != 0) {
		err = -1;
	}
	return err;
}

/* Everything here that opens or makes a file takes a UTF-8 path
 * (pj_fopen_utf8, pj_mkdir_utf8), since some tests use non-ASCII names.  On
 * macOS and Linux fopen takes UTF-8 already, so those tests only show the
 * non-ASCII paths are right on Windows: run them there (n-gate-05). */

/* Does path (UTF-8) exist as a readable file? */
static bool exists_utf8(const char* path)
{
	FILE* f = pj_fopen_utf8(path, "rb");

	if (f != NULL) {
		fclose(f);
	}
	return f != NULL;
}

/* The whole of a file, malloc'd and NUL-terminated; NULL if unreadable. */
static unsigned char* slurp(const char* path, size_t* size)
{
	FILE* f = pj_fopen_utf8(path, "rb");
	unsigned char* data;
	long n;

	*size = 0;
	if (f == NULL) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	data = (unsigned char*)malloc((size_t)n + 1);
	if (data != NULL) {
		*size = fread(data, 1, (size_t)n, f);
		data[*size] = '\0';
	}
	fclose(f);
	return data;
}

/*----------------------------------------------------------------------------
 * Running the script
 *--------------------------------------------------------------------------*/

typedef struct {
	const char* model;
	const char* dest; /* "" or a directory */
	int start_frame;
	int alpha0, alpha1;
	int do_export;
	int user_alpha; /* -1 leaves it */
} RunSpec;

/* The picture drivers the app registers at start-up (main.c); the fixture
 * does not. */
static void add_picture_drivers(void)
{
	extern Local_pdr BMP_local_pdr;
	extern Local_pdr GIF_local_pdr;
	extern Local_pdr PCX_local_pdr;
	extern Local_pdr PNG_local_pdr;

	add_local_pdr(&BMP_local_pdr);
	add_local_pdr(&GIF_local_pdr);
	add_local_pdr(&PCX_local_pdr);
	add_local_pdr(&PNG_local_pdr);
}

/* Stage the module, the include and the script, run it; the script's
 * failure count (-1 if it reported none), its report in report. */
static int run(const RunSpec* spec, char* report, size_t size)
{
	char script[1024];
	char define[4096];
	unsigned char* text;
	size_t n;
	const char* p;
	int errors = -1;

	report[0] = '\0';
	if (copy_file(OBJPAINT_POE, at("objpaint.poe"), NULL) < 0 ||
		(pj_mkdir_utf8(at("objpaint")) != 0 && !pj_folder_exists(at("objpaint"))) ||
		copy_file(OBJPAINT_EXPORT_POC, at("objpaint/export.poc"), NULL) < 0) {
		return -1;
	}
	snprintf(define, sizeof(define),
			 "#define SMOKE_DIR \"%s\"\n#define MODEL \"%s\"\n#define DEST \"%s\"\n"
			 "#define START_FRAME %d\n#define ALPHA0 %d\n#define ALPHA1 %d\n"
			 "#define DO_EXPORT %d\n#define USER_ALPHA %d\n",
			 undo_fixture_dir(), spec->model, spec->dest, spec->start_frame, spec->alpha0,
			 spec->alpha1, spec->do_export, spec->user_alpha);
	snprintf(script, sizeof(script), "%s", at("objpaint_export_run.poc"));
	if (copy_file(OBJPAINT_EXPORT_RUN_POC, script, define) < 0) {
		return -1;
	}
	add_picture_drivers();
	if (qrun_pocofile(script, false) < Success) {
		fprintf(stderr, "objpaint_export_run.poc did not run\n");
	}
	text = slurp(at("export.out"), &n);
	if (text == NULL) {
		return -1;
	}
	snprintf(report, size, "%s", (const char*)text);
	free(text);
	p = strstr(report, "errors ");
	if (p != NULL) {
		errors = atoi(p + 7);
	}
	if (errors != 0) {
		fprintf(stderr, "objpaint_export_run.poc:\n%s\n", report);
	}
	return errors;
}

/*----------------------------------------------------------------------------
 * Reading what was written
 *--------------------------------------------------------------------------*/

typedef struct {
	int w, h, depth, ctype;
	int colors;
	unsigned char pal[256][3];
	bool trns;
	unsigned char* pixels; /* w * h indices, malloc'd */
} Png;

static unsigned long be32(const unsigned char* p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
		   ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

/* An 8-bit indexed PNG with unfiltered rows, as the host writes them. */
static int read_png(const char* path, Png* png)
{
	size_t size, pos = 8, idat_n = 0, raw_n = 0;
	unsigned char* data = slurp(path, &size);
	unsigned char* idat = NULL;
	unsigned char* raw;
	int y;

	memset(png, 0, sizeof(*png));
	if (data == NULL || size < 8 || memcmp(data, "\x89PNG\r\n\x1a\n", 8) != 0) {
		free(data);
		return -1;
	}
	idat = (unsigned char*)malloc(size);
	while (idat != NULL && pos + 12 <= size) {
		unsigned long len = be32(data + pos);
		const unsigned char* type = data + pos + 4;
		const unsigned char* body = data + pos + 8;

		if (pos + 12 + len > size) {
			break;
		}
		if (memcmp(type, "IHDR", 4) == 0) {
			png->w = (int)be32(body);
			png->h = (int)be32(body + 4);
			png->depth = body[8];
			png->ctype = body[9];
		} else if (memcmp(type, "PLTE", 4) == 0) {
			png->colors = (int)(len / 3);
			memcpy(png->pal, body, len <= 768 ? len : 768);
		} else if (memcmp(type, "tRNS", 4) == 0) {
			png->trns = true;
		} else if (memcmp(type, "IDAT", 4) == 0) {
			memcpy(idat + idat_n, body, len);
			idat_n += len;
		}
		pos += 12 + len;
	}
	free(data);
	if (idat == NULL || png->w <= 0 || png->h <= 0) {
		free(idat);
		return -1;
	}
	raw = (unsigned char*)tinfl_decompress_mem_to_heap(idat, idat_n, &raw_n,
													   TINFL_FLAG_PARSE_ZLIB_HEADER);
	free(idat);
	if (raw == NULL || raw_n != (size_t)(png->w + 1) * (size_t)png->h) {
		mz_free(raw);
		return -2;
	}
	png->pixels = (unsigned char*)malloc((size_t)png->w * (size_t)png->h);
	for (y = 0; y < png->h && png->pixels != NULL; y++) {
		if (raw[(size_t)y * (size_t)(png->w + 1)] != 0) {
			mz_free(raw);
			return -3; /* a filter this reader does not undo */
		}
		memcpy(png->pixels + (size_t)y * (size_t)png->w, raw + (size_t)y * (size_t)(png->w + 1) + 1,
			   (size_t)png->w);
	}
	mz_free(raw);
	return png->pixels != NULL ? 0 : -1;
}

/* A BMP's width and height. */
static int bmp_size(const char* path, int* w, int* h)
{
	size_t size;
	unsigned char* d = slurp(path, &size);
	int ok = d != NULL && size >= 26 && d[0] == 'B' && d[1] == 'M';

	if (ok) {
		*w = (int)(d[18] | (d[19] << 8) | (d[20] << 16) | ((unsigned)d[21] << 24));
		*h = (int)(d[22] | (d[23] << 8) | (d[24] << 16) | ((unsigned)d[25] << 24));
		if (*h < 0) {
			*h = -*h;
		}
	}
	free(d);
	return ok ? 0 : -1;
}

/* No temporary export file left in dir. */
static bool no_temporaries(const char* dir)
{
	char** names = NULL;
	int n = undo_fixture_dir_names(dir, &names);
	int i;
	bool clean = n >= 0;

	for (i = 0; i < n; i++) {
		if (strstr(names[i], "objpaint-tmp") != NULL) {
			clean = false;
		}
	}
	if (n >= 0) {
		undo_fixture_free_names(names, n);
	}
	return clean;
}

/*----------------------------------------------------------------------------
 * Tests
 *--------------------------------------------------------------------------*/

MU_TEST(export_writes_indexed_png_with_the_frame_palette)
{
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	Png png;
	int x, y, i, bad_ix = 0, bad_pal = 0, bad_frame_pal = 0;

	mu_check(start() == 0);
	mu_check(op_fixture_png(at("a.png"), 6, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.png", "b.bmp") == 0);
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "export 0\n") != NULL);

	mu_assert_int_eq(0, read_png(at("a.png"), &png));
	mu_assert_int_eq(6, png.w);
	mu_assert_int_eq(7, png.h);
	mu_assert_int_eq(8, png.depth);
	mu_assert_int_eq(3, png.ctype);
	for (y = 0; y < 7; y++) {
		for (x = 0; x < 6; x++) {
			bad_ix += png.pixels[y * 6 + x] != op_fixture_bmp_index(x, y);
		}
	}
	for (i = 0; i < 16; i++) {
		unsigned long c = ((unsigned long)png.pal[i][0] << 16) |
						  ((unsigned long)png.pal[i][1] << 8) | png.pal[i][2];

		bad_pal += c != op_fixture_bmp_pal(i);
	}
	/* the whole palette is the frame's */
	undo_fixture_seek(0);
	mu_assert_int_eq(vb.pencel->cmap->num_colors, png.colors);
	for (i = 0; i < png.colors; i++) {
		bad_frame_pal += png.pal[i][0] != vb.pencel->cmap->ctab[i].r ||
						 png.pal[i][1] != vb.pencel->cmap->ctab[i].g ||
						 png.pal[i][2] != vb.pencel->cmap->ctab[i].b;
	}
	free(png.pixels);
	mu_assert_int_eq(0, bad_ix);
	mu_assert_int_eq(0, bad_pal);
	mu_assert_int_eq(0, bad_frame_pal);
	mu_check(no_temporaries(undo_fixture_dir()));
}

/* A PCX's size, indices (w * h, malloc'd) and 256-entry palette. */
static int read_pcx(const char* path, int* w, int* h, unsigned char** pixels,
					unsigned char pal[256][3])
{
	size_t size, pos = 128;
	unsigned char* data = slurp(path, &size);
	int bpl, x, y;

	*pixels = NULL;
	if (data == NULL || size < 128 + 769 || data[0] != 10 || data[3] != 8 || data[65] != 1) {
		free(data);
		return -1;
	}
	*w = (data[8] | data[9] << 8) - (data[4] | data[5] << 8) + 1;
	*h = (data[10] | data[11] << 8) - (data[6] | data[7] << 8) + 1;
	bpl = data[66] | data[67] << 8;
	*pixels = malloc((size_t)*w * (size_t)*h);
	for (y = 0; y < *h; y++) {
		x = 0;
		while (x < bpl && pos < size) {
			int run = 1, v = data[pos++];

			if ((v & 0xC0) == 0xC0 && pos < size) {
				run = v & 0x3F;
				v = data[pos++];
			}
			while (run-- > 0 && x < bpl) {
				if (x < *w) {
					(*pixels)[y * *w + x] = (unsigned char)v;
				}
				x++;
			}
		}
	}
	if (size - 769 < pos || data[size - 769] != 12) {
		free(data);
		free(*pixels);
		*pixels = NULL;
		return -1;
	}
	memcpy(pal, data + size - 768, 768);
	free(data);
	return 0;
}

/* An indexed PCX texture comes back out of export with the same indices and
 * its palette entries first, through the host's PCX writer. */
MU_TEST(export_round_trips_an_indexed_pcx_index_exact)
{
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	unsigned char* px = NULL;
	unsigned char pal[256][3];
	int w = 0, h = 0, x, y, i, bad_ix = 0, bad_pal = 0;

	mu_check(start() == 0);
	mu_check(op_fixture_pcx(at("a.pcx"), 6, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 7) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.pcx", "b.bmp") == 0);
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "export 0\n") != NULL);

	mu_assert_int_eq(0, read_pcx(at("a.pcx"), &w, &h, &px, pal));
	mu_assert_int_eq(6, w);
	mu_assert_int_eq(7, h);
	for (y = 0; y < 7; y++) {
		for (x = 0; x < 6; x++) {
			bad_ix += px[y * 6 + x] != op_fixture_bmp_index(x, y);
		}
	}
	for (i = 0; i < 16; i++) {
		unsigned long c =
			((unsigned long)pal[i][0] << 16) | ((unsigned long)pal[i][1] << 8) | pal[i][2];

		bad_pal += c != op_fixture_bmp_pal(i);
	}
	free(px);
	mu_assert_int_eq(0, bad_ix);
	mu_assert_int_eq(0, bad_pal);
	mu_check(no_temporaries(undo_fixture_dir()));
}

/* Three textures of three sizes (8x8, 16x8, 8x16): the flic is 8x8, two
 * are cropped and listed so, and every exported file is 8x8, with no
 * backup or temporary file left in the export directory. */
MU_TEST(export_of_three_sizes_crops_two_to_the_smallest_and_leaves_no_backup)
{
	RunSpec spec = {"three.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	char dest[1024];
	char** names = NULL;
	const char* p;
	int i, n, listed = 0, stray = 0;
	static const char* const out[] = {"out/s.png", "out/w.png", "out/t.png"};

	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("s.tga"), 8, 8) == 0);
	mu_check(op_fixture_tga(at("w.tga"), 16, 8) == 0);
	mu_check(op_fixture_tga(at("t.tga"), 8, 16) == 0);
	mu_check(op_fixture_text(at("three.obj"),
							 "mtllib three.mtl\n"
							 "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
							 "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
							 "usemtl S\nf 1/1 2/2 3/3\n"
							 "usemtl W\nf 1/1 3/3 4/4\n"
							 "usemtl T\nf 2/2 3/3 4/4\n") == 0);
	mu_check(op_fixture_text(at("three.mtl"),
							 "newmtl S\nmap_Kd s.tga\n"
							 "newmtl W\nmap_Kd w.tga\n"
							 "newmtl T\nmap_Kd t.tga\n") == 0);
	snprintf(dest, sizeof(dest), "%s", at("out"));
	mu_check(pj_make_dir(dest) >= Success);
	spec.dest = dest;
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "export 0\n") != NULL);

	/* the list names the two cropped files, and only those */
	for (p = report; (p = strstr(p, "(cropped from ")) != NULL; p++) {
		listed++;
	}
	mu_assert_int_eq(2, listed);
	mu_check(strstr(report, "/w.png (cropped from 16x8)\n") != NULL);
	mu_check(strstr(report, "/t.png (cropped from 8x16)\n") != NULL);
	mu_check(strstr(report, "/s.png\n") != NULL);

	/* the frames and the files are 8x8 */
	mu_assert_int_eq(8, vb.pencel->width);
	mu_assert_int_eq(8, vb.pencel->height);
	for (i = 0; i < 3; i++) {
		Png png;

		mu_assert_int_eq(0, read_png(at(out[i]), &png));
		mu_assert_int_eq(8, png.w);
		mu_assert_int_eq(8, png.h);
		free(png.pixels);
	}

	/* nothing else under the export directory: the textures, the MTL, the
	 * OBJ, no .bak and no temporary */
	n = undo_fixture_dir_names(dest, &names);
	mu_assert_int_eq(5, n);
	for (i = 0; i < n; i++) {
		size_t len = strlen(names[i]);

		stray += strstr(names[i], "objpaint-tmp") != NULL ||
				 (len > 4 && strcmp(names[i] + len - 4, ".bak") == 0);
	}
	if (n > 0) {
		undo_fixture_free_names(names, n);
	}
	mu_assert_int_eq(0, stray);
}

#define QUAD_MTL "newmtl A\nKd 1 0 0\n%snewmtl B\nKd 0 1 0\n%s"

MU_TEST(export_of_tga_source_writes_png_and_mtl_names_it)
{
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	unsigned long tga_sum;
	unsigned char* mtl;
	size_t n;
	Png png;

	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	tga_sum = undo_fixture_file_sum(at("a.tga"));
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "export 0\n") != NULL);
	/* the plan named the PNG and the MTL */
	mu_check(strstr(report, "/a.png") != NULL);
	mu_check(strstr(report, "/quad.mtl") != NULL);

	mu_assert_int_eq(0, read_png(at("a.png"), &png));
	free(png.pixels);
	mu_check(undo_fixture_file_sum(at("a.tga")) == tga_sum);
	mtl = slurp(at("quad.mtl"), &n);
	mu_check(mtl != NULL);
	if (mtl != NULL) {
		mu_assert_string_eq("newmtl A\nKd 1 0 0\nmap_Kd a.png\nnewmtl B\nKd 0 1 0\nmap_Kd b.bmp\n",
							(const char*)mtl);
	}
	free(mtl);
	mu_check(no_temporaries(undo_fixture_dir()));
}

MU_TEST(export_writes_cropped_texture_at_cropped_size)
{
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	Png png;
	int w = 0, h = 0;

	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	/* the confirmation's list says so */
	mu_check(strstr(report, "/a.png (cropped from 8x7)\n") != NULL);
	mu_check(strstr(report, "/b.bmp (cropped from 6x9)\n") != NULL);
	mu_assert_int_eq(0, read_png(at("a.png"), &png));
	free(png.pixels);
	mu_assert_int_eq(6, png.w);
	mu_assert_int_eq(7, png.h);
	mu_assert_int_eq(0, bmp_size(at("b.bmp"), &w, &h));
	mu_assert_int_eq(6, w);
	mu_assert_int_eq(7, h);
}

MU_TEST(export_follows_per_texture_alpha_and_restores_user_setting)
{
	RunSpec spec = {"quad.obj", "", 0, 0, 1, 1, 1};
	char report[8192];
	Png a, c;

	/* the user writes alpha (set by the script: ResizeReset resets the
	 * settings); texture 0 does not, texture 1 does */
	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_tga(at("c.tga"), 8, 7) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "c.tga") == 0);
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));

	mu_assert_int_eq(PIC_IO_WRITE_ALPHA, vs.pic_write_alpha);
	mu_assert_int_eq(0, read_png(at("a.png"), &a));
	mu_assert_int_eq(0, read_png(at("c.png"), &c));
	free(a.pixels);
	free(c.pixels);
	mu_check(!a.trns);
	mu_check(c.trns);
	finish();

	/* and the other way round */
	spec.alpha0 = 1;
	spec.alpha1 = 0;
	spec.user_alpha = 0;
	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_tga(at("c.tga"), 8, 7) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "c.tga") == 0);
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_assert_int_eq(PIC_IO_NO_ALPHA, vs.pic_write_alpha);
	mu_assert_int_eq(0, read_png(at("a.png"), &a));
	mu_assert_int_eq(0, read_png(at("c.png"), &c));
	free(a.pixels);
	free(c.pixels);
	mu_check(a.trns);
	mu_check(!c.trns);
}

MU_TEST(export_restores_active_frame_and_adds_no_undo_step)
{
	RunSpec spec = {"quad.obj", "", 1, -1, -1, 0, -1};
	char report[8192];
	uint64_t before, without, with;

	/* the same run without the export, for the steps the rest takes */
	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	before = undo_stack_count();
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	without = undo_stack_count() - before;
	finish();

	spec.do_export = 1;
	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	before = undo_stack_count();
	/* the script checks the frame right after the export, and the frames */
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "export 0\n") != NULL);
	with = undo_stack_count() - before;
	mu_check(with == without);
	mu_assert_int_eq(1, vs.frame_ix);
}

MU_TEST(export_to_a_directory_with_a_non_ascii_name_leaves_the_originals)
{
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	char dest[1024];
	unsigned long mtl_sum, obj_sum, bmp_sum;
	unsigned char* mtl;
	size_t n;
	Png png;
	int w = 0, h = 0;

	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	snprintf(dest, sizeof(dest), "%s", at("out \xc3\xa9"));
	mu_assert_int_eq(0, pj_mkdir_utf8(dest));
	mtl_sum = undo_fixture_file_sum(at("quad.mtl"));
	obj_sum = undo_fixture_file_sum(at("quad.obj"));
	bmp_sum = undo_fixture_file_sum(at("b.bmp"));
	spec.dest = dest;
	mu_assert_int_eq(0, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "export 0\n") != NULL);

	/* textures, MTL and OBJ are there */
	mu_assert_int_eq(0, read_png(at("out \xc3\xa9/a.png"), &png));
	free(png.pixels);
	mu_assert_int_eq(0, bmp_size(at("out \xc3\xa9/b.bmp"), &w, &h));
	mu_assert_int_eq(7, h);
	mtl = slurp(at("out \xc3\xa9/quad.mtl"), &n);
	mu_check(mtl != NULL);
	if (mtl != NULL) {
		mu_assert_string_eq("newmtl A\nKd 1 0 0\nmap_Kd a.png\nnewmtl B\nKd 0 1 0\nmap_Kd b.bmp\n",
							(const char*)mtl);
	}
	free(mtl);
	mu_check(undo_fixture_file_sum(at("out \xc3\xa9/quad.obj")) == obj_sum);
	/* the originals are untouched */
	mu_check(undo_fixture_file_sum(at("quad.mtl")) == mtl_sum);
	mu_check(undo_fixture_file_sum(at("quad.obj")) == obj_sum);
	mu_check(undo_fixture_file_sum(at("b.bmp")) == bmp_sum);
	/* no temporary is left (named, not listed: listing a directory is not
	 * UTF-8 on Windows) */
	mu_check(!exists_utf8(at("out \xc3\xa9/a.objpaint-tmp.png")));
	mu_check(!exists_utf8(at("out \xc3\xa9/b.objpaint-tmp.bmp")));
	mu_check(!exists_utf8(at("out \xc3\xa9/quad.mtl.objpaint-tmp")));
	mu_check(!exists_utf8(at("out \xc3\xa9/quad.obj.objpaint-tmp")));
}

MU_TEST(export_into_an_unwritable_directory_fails_and_writes_nothing)
{
#ifdef _WIN32
	/* no portable read-only directory on Windows; the POSIX runs cover it */
#else
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	char dest[1024];
	char probe_path[1100];
	unsigned long mtl_sum;
	char** names = NULL;
	int n;
	FILE* probe;

	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	mtl_sum = undo_fixture_file_sum(at("quad.mtl"));
	snprintf(dest, sizeof(dest), "%s", at("locked"));
	mu_check(pj_make_dir(dest) >= Success);
	chmod(dest, 0555);
	snprintf(probe_path, sizeof(probe_path), "%s/probe", dest);
	probe = fopen(probe_path, "wb");
	if (probe != NULL) { /* running as root: permissions do not bind */
		fclose(probe);
		remove(probe_path);
		chmod(dest, 0777);
		return;
	}
	spec.dest = dest;
	/* the script reports the failed export as a failed check */
	mu_assert_int_eq(1, run(&spec, report, sizeof(report)));
	mu_check(strstr(report, "FAIL export_textures\n") != NULL);
	mu_check(strstr(report, "export 0\n") == NULL);
	chmod(dest, 0777);
	n = undo_fixture_dir_names(dest, &names);
	mu_assert_int_eq(0, n);
	if (n > 0) {
		undo_fixture_free_names(names, n);
	}
	mu_check(undo_fixture_file_sum(at("quad.mtl")) == mtl_sum);
#endif
}

/* A failed picture write is the script's to report: the driver returns the
 * error and shows nothing itself, so the user does not see it twice.  The
 * headless fixture prints what would be a box on stderr; capture it. */
MU_TEST(failed_picture_write_is_reported_only_by_the_script)
{
#ifdef _WIN32
	/* no portable read-only directory on Windows; the POSIX runs cover it */
#else
	RunSpec spec = {"quad.obj", "", 0, -1, -1, 1, -1};
	char report[8192];
	char dest[1024];
	char probe_path[1100];
	char err_path[1100];
	unsigned char* err_text;
	size_t err_len;
	int saved_stderr, fd;
	FILE* probe;

	mu_check(start() == 0);
	mu_check(op_fixture_tga(at("a.tga"), 8, 7) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 6, 9) == 0);
	mu_check(op_fixture_model(undo_fixture_dir(), "a.tga", "b.bmp") == 0);
	snprintf(dest, sizeof(dest), "%s", at("locked"));
	mu_check(pj_make_dir(dest) >= Success);
	chmod(dest, 0555);
	snprintf(probe_path, sizeof(probe_path), "%s/probe", dest);
	probe = fopen(probe_path, "wb");
	if (probe != NULL) { /* running as root: permissions do not bind */
		fclose(probe);
		remove(probe_path);
		chmod(dest, 0777);
		return;
	}
	spec.dest = dest;

	snprintf(err_path, sizeof(err_path), "%s", at("stderr.txt"));
	fflush(stderr);
	saved_stderr = dup(2);
	fd = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	mu_check(saved_stderr >= 0 && fd >= 0);
	dup2(fd, 2);
	close(fd);
	run(&spec, report, sizeof(report));
	fflush(stderr);
	dup2(saved_stderr, 2);
	close(saved_stderr);
	chmod(dest, 0777);

	/* the script saw the failure and reported it... */
	mu_check(strstr(report, "FAIL export_textures\n") != NULL);
	/* ...and the driver showed no box of its own */
	err_text = slurp(err_path, &err_len);
	mu_check(err_text != NULL);
	if (err_text != NULL) {
		if (strstr((const char*)err_text, "Unable to write image") != NULL) {
			fprintf(stderr, "driver box shown:\n%s\n", (const char*)err_text);
			mu_fail("the picture driver reported the failed write itself");
		}
		free(err_text);
	}
#endif
}

/* The PNG, GIF and PCX writers open UTF-8 paths (pj_fopen_utf8): a script's
 * PicSave to a name with non-ASCII characters writes the picture, and the
 * GIF, written through giflib's callback, decodes to the screen's indices. */
/* A failed close is a failed write: the PNG writer's fclose flushes what is
 * still buffered.  Only Linux has a device that fails there (/dev/full,
 * through a .png link so the PNG driver takes it), so the test is built and
 * run there only. */
#ifdef __linux__
MU_TEST(png_writer_reports_a_failed_close)
{
	char script[1024];
	char body[2048];
	char link_path[1100];
	unsigned char* out;
	size_t n;

	mu_check(start() == 0);
	undo_fixture_draw_pattern(3);
	add_picture_drivers();
	snprintf(link_path, sizeof(link_path), "%s", at("full.png"));
	mu_assert_int_eq(0, symlink("/dev/full", link_path));
	snprintf(body, sizeof(body),
			 "int main()\n"
			 "{\n"
			 "\tFILE *f;\n"
			 "\tint err = PicDriverDetect(\"%s\");\n"
			 "\tif (err >= 0)\n"
			 "\t\terr = PicSave(\"%s\", GetPicScreen());\n"
			 "\tf = fopen(\"%s\", \"w\");\n"
			 "\tfprintf(f, \"%%d\\n\", err);\n"
			 "\tfclose(f);\n"
			 "\treturn 0;\n"
			 "}\n",
			 link_path, link_path, at("full.out"));
	snprintf(script, sizeof(script), "%s", at("save_full.poc"));
	mu_check(op_fixture_text(script, body) == 0);
	mu_check(qrun_pocofile(script, false) >= Success);
	out = slurp(at("full.out"), &n);
	mu_check(out != NULL);
	if (out != NULL) {
		mu_check(atoi((const char*)out) < 0);
		free(out);
	}
	remove(link_path);
}
#endif

/* giflib's reader callback: the FILE* is the GIF's user data. */
static int gif_read_file(GifFileType* gif, GifByteType* data, int size)
{
	return (int)fread(data, 1, (size_t)size, (FILE*)gif->UserData);
}

MU_TEST(picture_writers_write_to_utf8_names)
{
	static const char* const exts[] = {"gif", "pcx", "png"};
	char script[1024];
	char path[1100];
	char body[4096];
	unsigned char* data;
	size_t n;
	int i, x, y, err = 0, bad = 0;
	GifFileType* gif = NULL;
	FILE* gif_file;
	Png png;

	mu_check(start() == 0);
	undo_fixture_draw_pattern(3);
	add_picture_drivers();
	snprintf(body, sizeof(body),
			 "int save(char *ext)\n"
			 "{\n"
			 "\tchar path[1100];\n"
			 "\tint err;\n"
			 "\tsprintf(path, \"%%s/pic \xc3\xa9.%%s\", \"%s\", ext);\n"
			 "\terr = PicDriverDetect(path);\n"
			 "\tif (err >= 0)\n"
			 "\t\terr = PicSave(path, GetPicScreen());\n"
			 "\treturn err;\n"
			 "}\n"
			 "int main()\n"
			 "{\n"
			 "\tif (save(\"gif\") < 0 || save(\"pcx\") < 0 || save(\"png\") < 0)\n"
			 "\t\treturn 1;\n"
			 "\treturn 0;\n"
			 "}\n",
			 undo_fixture_dir());
	snprintf(script, sizeof(script), "%s", at("save_utf8.poc"));
	mu_check(op_fixture_text(script, body) == 0);
	mu_check(qrun_pocofile(script, false) >= Success);

	for (i = 0; i < 3; i++) {
		snprintf(path, sizeof(path), "%s/pic \xc3\xa9.%s", undo_fixture_dir(), exts[i]);
		data = slurp(path, &n);
		mu_check(data != NULL && n > 128);
		if (data != NULL && i == 1) {
			mu_assert_int_eq(10, data[0]); /* PCX magic */
		}
		free(data);
	}

	snprintf(path, sizeof(path), "%s/pic \xc3\xa9.gif", undo_fixture_dir());
	gif_file = pj_fopen_utf8(path, "rb");
	mu_check(gif_file != NULL);
	if (gif_file != NULL) {
		gif = DGifOpen(gif_file, gif_read_file, &err);
	}
	mu_check(gif != NULL);
	if (gif != NULL) {
		mu_assert_int_eq(GIF_OK, DGifSlurp(gif));
		mu_assert_int_eq(vb.pencel->width, gif->SWidth);
		mu_assert_int_eq(vb.pencel->height, gif->SHeight);
		for (y = 0; y < gif->SHeight; y++) {
			for (x = 0; x < gif->SWidth; x++) {
				if (gif->SavedImages[0].RasterBits[y * gif->SWidth + x] !=
					pj_get_dot(vb.pencel, x, y)) {
					bad++;
				}
			}
		}
		mu_assert_int_eq(0, bad);
		DGifCloseFile(gif, &err);
	}
	if (gif_file != NULL) {
		fclose(gif_file);
	}

	snprintf(path, sizeof(path), "%s/pic \xc3\xa9.png", undo_fixture_dir());
	mu_assert_int_eq(0, read_png(path, &png));
	mu_assert_int_eq(vb.pencel->width, png.w);
	bad = 0;
	for (y = 0; y < png.h; y++) {
		for (x = 0; x < png.w; x++) {
			if (png.pixels[y * png.w + x] != pj_get_dot(vb.pencel, x, y)) {
				bad++;
			}
		}
	}
	mu_assert_int_eq(0, bad);
	free(png.pixels);
}

/* The Poco menu lists resource_dir's *.POC (mainpull.c).  Every file it
 * lists must be a runnable script: the export code, which objpaint.poc
 * includes, lives in a subfolder so it is not offered as a script. */
MU_TEST(poco_menu_lists_only_runnable_scripts)
{
	Names* list = NULL;
	Names* n;
	char path[1024];
	char line[512];
	int listed = 0;
	int without_main = 0;

	mu_assert_int_eq(Success, build_wild_list(&list, RESOURCE_SRC_DIR, "*.POC", false));
	for (n = list; n != NULL; n = n->next) {
		FILE* f;
		int has_main = 0;

		snprintf(path, sizeof(path), "%s/%s", RESOURCE_SRC_DIR, n->name);
		f = fopen(path, "r");
		mu_check(f != NULL);
		if (f == NULL) {
			continue;
		}
		listed++;
		while (fgets(line, sizeof(line), f) != NULL) {
			if (strncmp(line, "main(", 5) == 0 || strncmp(line, "int main(", 9) == 0 ||
				strncmp(line, "void main(", 10) == 0) {
				has_main = 1;
			}
		}
		fclose(f);
		if (!has_main) {
			fprintf(stderr, "Poco menu lists %s, which has no main\n", n->name);
			without_main++;
		}
	}
	free_wild_list(&list);
	mu_check(listed > 0);
	mu_assert_int_eq(0, without_main);
}

MU_TEST_SUITE(objpaint_export_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(export_writes_indexed_png_with_the_frame_palette);
	MU_RUN_TEST(export_round_trips_an_indexed_pcx_index_exact);
	MU_RUN_TEST(export_of_tga_source_writes_png_and_mtl_names_it);
	MU_RUN_TEST(export_writes_cropped_texture_at_cropped_size);
	MU_RUN_TEST(export_of_three_sizes_crops_two_to_the_smallest_and_leaves_no_backup);
	MU_RUN_TEST(export_follows_per_texture_alpha_and_restores_user_setting);
	MU_RUN_TEST(export_restores_active_frame_and_adds_no_undo_step);
	MU_RUN_TEST(export_to_a_directory_with_a_non_ascii_name_leaves_the_originals);
	MU_RUN_TEST(export_into_an_unwritable_directory_fails_and_writes_nothing);
	MU_RUN_TEST(failed_picture_write_is_reported_only_by_the_script);
	MU_RUN_TEST(picture_writers_write_to_utf8_names);
	MU_RUN_TEST(poco_menu_lists_only_runnable_scripts);
#ifdef __linux__
	MU_RUN_TEST(png_writer_reports_a_failed_close);
#endif
}

int main(void)
{
	MU_RUN_SUITE(objpaint_export_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
