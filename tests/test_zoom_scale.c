/* test_zoom_scale.c - the zoom mirror functions driven through a plain window
 * at scales 1, 2 and 5.
 *
 * The zoom state (vl.zoomwndo, vl.zrect, vs.zoomscale, vs.zoom_open and the
 * static zoom_box) is pointed by hand at a Wndo opened beside the pencel and
 * then covering it, as an attached view would point it.  Every mirror function is then compared
 * pixel for pixel with a reference that scales each pencel pixel to an s x s
 * block, clipped to zoom_box.
 */

/* mmap's MAP_ANON for the guard page below. */
#ifndef _WIN32
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "minunit.h"

#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "input.h"
#include "jimk.h"
#include "procblit.h"
#include "rastcall.h"
#include "rcel.h"
#include "undo_fixture.h"
#include "wndo.h"
#include "zoom.h"

/* The view window and the zoom box inside it.  Box sizes are deliberately
 * not multiples of 2 or 5, so the right and bottom fat pixels are partial. */
#define VIEW_W 72
#define VIEW_H 52
#define BOX_X 3
#define BOX_Y 2
#define BOX_W 61
#define BOX_H 41

static Wndo* view;
static Rcel* src_cel; /* a second source for zoom_blitrect */
static Rcel* tcel;    /* a cursor-like cel for zoom_txlatblit */
static Pixel expect[VIEW_H][VIEW_W];
static Pixel xlat[256];

#define TCOLOR 0x33

static void test_setup(void)
{
}

static void test_teardown(void)
{
	vl.zoomwndo = NULL;
	vs.zoom_open = 0;
	memset(zoom_box_rect_for_test(), 0, sizeof(Rectangle));
	if (view != NULL) {
		close_wndo(view);
		view = NULL;
	}
	pj_rcel_free(src_cel);
	src_cel = NULL;
	pj_rcel_free(tcel);
	tcel = NULL;
	undo_fixture_cleanup();
}

/* Open the view beside the pencel, or covering it as the 2D view will (the
 * pencel's pixels then live in the view's backing store). */
static int open_view(bool over)
{
	WndoInit wi;

	if (view != NULL) {
		close_wndo(view);
		view = NULL;
	}
	memset(&wi, 0, sizeof(wi));
	wi.width = VIEW_W;
	wi.height = VIEW_H;
	if (over) {
		wi.x = vb.pencel->x - (VIEW_W - vb.pencel->width) / 2;
		wi.y = vb.pencel->y - (VIEW_H - vb.pencel->height) / 2;
	} else {
		wi.x = 0;
		wi.y = 0;
		if (vb.pencel->x < VIEW_W && vb.pencel->y < VIEW_H) {
			return 0; /* would overlap */
		}
	}
	wi.screen = vb.screen;
	return open_wndo(&view, &wi) >= Success;
}

static int begin(void)
{
	int x, y;

	if (undo_fixture_init(1) < 0) {
		return 0;
	}
	undo_fixture_draw_pattern(3);

	if (valloc_ramcel(&src_cel, 16, 16) < Success || valloc_ramcel(&tcel, 8, 6) < Success) {
		return 0;
	}
	for (y = 0; y < 16; y++) {
		for (x = 0; x < 16; x++) {
			pj_put_dot(src_cel, (Pixel)(0x80 + x * 7 + y * 3), x, y);
		}
	}
	/* Transparent checker inside, opaque last column (rows ending in the
	 * transparent colour have their own test below). */
	for (y = 0; y < 6; y++) {
		for (x = 0; x < 8; x++) {
			Pixel p = (Pixel)(0x10 + x + y * 8);
			if (x < 7 && ((x + y) & 1)) {
				p = TCOLOR;
			}
			pj_put_dot(tcel, p, x, y);
		}
	}
	for (x = 0; x < 256; x++) {
		xlat[x] = (Pixel)(255 - x);
	}
	return 1;
}

/* Point the zoom state at the view, as zoom_attach_view would. */
static void attach(int scale)
{
	Rectangle* box = zoom_box_rect_for_test();
	SHORT zw = (SHORT)((BOX_W + scale - 1) / scale);
	SHORT zh = (SHORT)((BOX_H + scale - 1) / scale);

	box->x = BOX_X;
	box->y = BOX_Y;
	box->width = BOX_W;
	box->height = BOX_H;
	vl.zoomwndo = view;
	vs.zoomscale = (SHORT)scale;
	vl.zrect.width = zw;
	vl.zrect.height = zh;
	vl.zrect.x = (SHORT)((vb.pencel->width - zw) * 2 / 3);
	vl.zrect.y = (SHORT)((vb.pencel->height - zh) / 2);
	vs.zoom_open = 1;
}

static void clear_view(Pixel s)
{
	int x, y;

	pj_set_rast(view, s);
	for (y = 0; y < VIEW_H; y++) {
		for (x = 0; x < VIEW_W; x++) {
			expect[y][x] = s;
		}
	}
}

/* Value a pencel-space pixel should show; -1 leaves the view unchanged. */
typedef int (*Valfn)(Coor px, Coor py, void* data);

/* Reference scaling: every view pixel in zoom_box shows the pencel pixel it
 * covers, if that pixel is inside region (pencel coordinates). */
static void expect_region(Coor rx, Coor ry, Coor rw, Coor rh, Valfn f, void* data)
{
	int s = vs.zoomscale;
	int wx, wy;

	for (wy = BOX_Y; wy < BOX_Y + BOX_H; wy++) {
		Coor py = (Coor)(vl.zrect.y + (wy - BOX_Y) / s);
		if (py < ry || py >= ry + rh) {
			continue;
		}
		for (wx = BOX_X; wx < BOX_X + BOX_W; wx++) {
			Coor px = (Coor)(vl.zrect.x + (wx - BOX_X) / s);
			int v;
			if (px < rx || px >= rx + rw) {
				continue;
			}
			if ((v = f(px, py, data)) >= 0) {
				expect[wy][wx] = (Pixel)v;
			}
		}
	}
}

static int mismatches(void)
{
	Pixel row[VIEW_W];
	int x, y, bad = 0;

	for (y = 0; y < VIEW_H; y++) {
		pj_get_hseg(view, row, 0, y, VIEW_W);
		for (x = 0; x < VIEW_W; x++) {
			if (row[x] != expect[y][x]) {
				if (bad < 4) {
					fprintf(stderr, "  scale %d: view (%d,%d) is %d, expected %d\n", vs.zoomscale,
							x, y, row[x], expect[y][x]);
				}
				++bad;
			}
		}
	}
	return bad;
}

static int pencel_val(Coor px, Coor py, void* data)
{
	(void)data;
	return pj_get_dot(vb.pencel, px, py);
}

static int const_val(Coor px, Coor py, void* data)
{
	(void)px;
	(void)py;
	return *(Pixel*)data;
}

typedef struct {
	Raster* src;
	Coor sx, sy, x, y;
} Blitref;

static int blit_val(Coor px, Coor py, void* data)
{
	Blitref* b = data;
	return pj_get_dot(b->src, b->sx + px - b->x, b->sy + py - b->y);
}

typedef struct {
	Pixel* buf;
	Coor origin;
	bool vertical;
} Segref;

static int seg_val(Coor px, Coor py, void* data)
{
	Segref* s = data;
	return s->buf[(s->vertical ? py : px) - s->origin];
}

static int txlat_val(Coor px, Coor py, void* data)
{
	Blitref* b = data;
	Pixel p = (Pixel)pj_get_dot(b->src, px - b->x, py - b->y);
	return p == TCOLOR ? -1 : xlat[p];
}

/* Each check clears the view to two different sentinels in turn so a write
 * of the sentinel colour cannot hide. */
#define SENTINELS 2
static const Pixel sentinel[SENTINELS] = {0x00, 0xFF};

static int check_zoom_it(int scale)
{
	int i, bad = 0;

	for (i = 0; i < SENTINELS; i++) {
		attach(scale);
		clear_view(sentinel[i]);
		zoom_it();
		expect_region(0, 0, vb.pencel->width, vb.pencel->height, pencel_val, NULL);
		bad += mismatches();
	}
	return bad;
}

static int check_dots(int scale, bool through_put_dot)
{
	int i, bad = 0;
	Pixel c = through_put_dot ? 0x6C : 0x5A;

	for (i = 0; i < SENTINELS; i++) {
		Coor lx, ly;
		attach(scale);
		clear_view(sentinel[i]);
		lx = vl.zrect.x + vl.zrect.width - 1; /* partial fat pixel */
		ly = vl.zrect.y + vl.zrect.height - 1;
		if (through_put_dot) {
			zoom_put_dot(NULL, c, vl.zrect.x + 3, vl.zrect.y + 2);
			zoom_put_dot(NULL, c, lx, ly);
			zoom_put_dot(NULL, c, vl.zrect.x - 1, vl.zrect.y); /* outside */
		} else {
			upd_zoom_dot(c, vl.zrect.x + 3, vl.zrect.y + 2);
			upd_zoom_dot(c, lx, ly);
			upd_zoom_dot(c, vl.zrect.x - 1, vl.zrect.y); /* outside */
		}
		expect_region(vl.zrect.x + 3, vl.zrect.y + 2, 1, 1, const_val, &c);
		expect_region(lx, ly, 1, 1, const_val, &c);
		bad += mismatches();
	}
	return bad;
}

static int check_rect_zoom_it(int scale)
{
	int i, bad = 0;

	for (i = 0; i < SENTINELS; i++) {
		Coor x, y, w, h;
		attach(scale);
		clear_view(sentinel[i]);
		/* starts left of and above zrect, runs past its right edge */
		x = vl.zrect.x - 2;
		y = vl.zrect.y - 1;
		w = vl.zrect.width + 4;
		h = 4;
		rect_zoom_it(x, y, w, h);
		expect_region(x, y, w, h, pencel_val, NULL);
		bad += mismatches();
	}
	return bad;
}

static int check_zoom_blitrect(int scale)
{
	int i, bad = 0;

	for (i = 0; i < SENTINELS; i++) {
		Blitref b;
		attach(scale);
		clear_view(sentinel[i]);
		b.src = (Raster*)src_cel;
		b.sx = 1;
		b.sy = 2;
		b.x = vl.zrect.x + 1;
		b.y = vl.zrect.y - 1;
		zoom_blitrect(b.src, b.sx, b.sy, b.x, b.y, 7, 6);
		expect_region(b.x, b.y, 7, 6, blit_val, &b);
		bad += mismatches();
	}
	return bad;
}

static int check_hseg(int scale)
{
	int i, bad = 0;
	Pixel buf[128];

	for (i = 0; i < 128; i++) {
		buf[i] = (Pixel)(0x40 + i);
	}
	for (i = 0; i < SENTINELS; i++) {
		Segref s;
		Coor x2;
		attach(scale);
		clear_view(sentinel[i]);
		/* one segment clipped on both sides, one ending inside the box */
		s.buf = buf;
		s.origin = vl.zrect.x - 3;
		s.vertical = false;
		zoom_put_hseg(NULL, buf, s.origin, vl.zrect.y + 1, vl.zrect.width + 6);
		expect_region(s.origin, vl.zrect.y + 1, vl.zrect.width + 6, 1, seg_val, &s);
		x2 = vl.zrect.x + 2;
		zoom_put_hseg(NULL, buf, x2, vl.zrect.y + vl.zrect.height - 1, 3);
		s.origin = x2;
		expect_region(x2, vl.zrect.y + vl.zrect.height - 1, 3, 1, seg_val, &s);
		bad += mismatches();
	}
	return bad;
}

static int check_vseg(int scale)
{
	int i, bad = 0;
	Pixel buf[128];

	for (i = 0; i < 128; i++) {
		buf[i] = (Pixel)(0xA0 - i);
	}
	for (i = 0; i < SENTINELS; i++) {
		Segref s;
		Coor y2;
		attach(scale);
		clear_view(sentinel[i]);
		s.buf = buf;
		s.origin = vl.zrect.y - 3;
		s.vertical = true;
		zoom_put_vseg(NULL, buf, vl.zrect.x + 1, s.origin, vl.zrect.height + 6);
		expect_region(vl.zrect.x + 1, s.origin, 1, vl.zrect.height + 6, seg_val, &s);
		y2 = vl.zrect.y + 2;
		zoom_put_vseg(NULL, buf, vl.zrect.x + vl.zrect.width - 1, y2, 3);
		s.origin = y2;
		expect_region(vl.zrect.x + vl.zrect.width - 1, y2, 1, 3, seg_val, &s);
		bad += mismatches();
	}
	return bad;
}

static int check_txlatblit(int scale)
{
	int i, bad = 0;
	Tcolxldat tcxl;

	memset(&tcxl, 0, sizeof(tcxl));
	tcxl.tcolor = TCOLOR;
	tcxl.xlat = xlat;
	for (i = 0; i < SENTINELS; i++) {
		Blitref b;
		attach(scale);
		clear_view(sentinel[i]);
		b.src = (Raster*)tcel;
		b.sx = b.sy = 0;
		b.x = vl.zrect.x + 1;
		b.y = vl.zrect.y + 1;
		zoom_txlatblit(b.src, 0, 0, tcel->width, tcel->height, b.x, b.y, &tcxl);
		expect_region(b.x, b.y, tcel->width, tcel->height, txlat_val, &b);
		bad += mismatches();
	}
	return bad;
}

/* The pencel pixel under a screen cursor position in the view. */
static int check_cursor_mapping(int scale)
{
	int k, bad = 0;
	Rectangle* box;
	Short_xy xy;

	attach(scale);
	box = zoom_box_rect_for_test();
	for (k = 0; k < vl.zrect.width - 1; k++) {
		icb.cx = (SHORT)(view->behind.x + box->x + k * scale + (scale - 1));
		icb.cy = (SHORT)(view->behind.y + box->y + scale);
		get_zoomcurs_flixy(&xy);
		if (xy.x != vl.zrect.x + k || xy.y != vl.zrect.y + 1) {
			++bad;
		}
	}
	return bad;
}

static int check_all(int scale)
{
	int bad = 0;

	bad += check_zoom_it(scale);
	bad += check_dots(scale, false);
	bad += check_dots(scale, true);
	bad += check_rect_zoom_it(scale);
	bad += check_zoom_blitrect(scale);
	bad += check_hseg(scale);
	bad += check_vseg(scale);
	bad += check_txlatblit(scale);
	bad += check_cursor_mapping(scale);
	return bad;
}

MU_TEST(zoom_mirror_functions_at_scale_2_and_5_match_reference_scaling)
{
	int over;
	unsigned long pencel_sum;

	mu_check(begin());
	pencel_sum = undo_fixture_checksum();
	for (over = 0; over < 2; over++) {
		mu_check(open_view(over));
		mu_assert_int_eq(0, check_all(2));
		mu_assert_int_eq(0, check_all(5));
	}
	mu_check(undo_fixture_checksum() == pencel_sum); /* mirroring never writes the pencel */
}

/* Today every mirror function is correct at scale 1: each fat pixel is one
 * view pixel and the result equals a plain copy, with the view beside the
 * pencel or covering it.  No special case is needed. */
MU_TEST(zoom_mirror_functions_at_scale_1_characterised)
{
	int over;
	unsigned long pencel_sum;

	mu_check(begin());
	pencel_sum = undo_fixture_checksum();
	for (over = 0; over < 2; over++) {
		mu_check(open_view(over));
		mu_assert_int_eq(0, check_zoom_it(1));
		mu_assert_int_eq(0, check_dots(1, false));
		mu_assert_int_eq(0, check_dots(1, true));
		mu_assert_int_eq(0, check_rect_zoom_it(1));
		mu_assert_int_eq(0, check_zoom_blitrect(1));
		mu_assert_int_eq(0, check_hseg(1));
		mu_assert_int_eq(0, check_vseg(1));
		mu_assert_int_eq(0, check_txlatblit(1));
		mu_assert_int_eq(0, check_cursor_mapping(1));
	}
	mu_check(undo_fixture_checksum() == pencel_sum); /* mirroring never writes the pencel */
}

/* Read the whole view back into out. */
static void grab_view(Pixel* out)
{
	int y;

	for (y = 0; y < VIEW_H; y++) {
		pj_get_hseg(view, out + y * VIEW_W, 0, y, VIEW_W);
	}
}

MU_TEST(pj_zoomblit_scale_1_equals_blitrect)
{
	static const struct {
		Coor sx, sy, dx, dy;
		Ucoor w, h;
	} cases[] = {
		{0, 0, 0, 0, VIEW_W, VIEW_H}, /* whole view */
		{3, 5, 7, 2, 1, 1},           /* single pixel */
		{1, 2, 4, 9, 13, 7},          /* odd sizes and offsets */
		{10, 0, 0, 30, 54, 1},        /* one row */
		{0, 7, 70, 0, 1, 41},         /* one column */
		{5, 4, 3, 3, 11, 11},         /* from the small cel */
	};

	static Pixel a[VIEW_H * VIEW_W];
	static Pixel b[VIEW_H * VIEW_W];
	size_t i;
	int s, over, n = 0;
	unsigned long pencel_sum;

	mu_check(begin());
	pencel_sum = undo_fixture_checksum();
	for (over = 0; over < 2; over++) {
		mu_check(open_view(over));
		for (i = 0; i < Array_els(cases); i++) {
			Raster* src = (i == Array_els(cases) - 1) ? (Raster*)src_cel : (Raster*)vb.pencel;
			Ucoor w = cases[i].w;
			Ucoor h = cases[i].h;

			/* the whole-view case reads past a 64x48 pencel; keep it inside */
			if (cases[i].sx + (Coor)w > src->width) {
				w = (Ucoor)(src->width - cases[i].sx);
			}
			if (cases[i].sy + (Coor)h > src->height) {
				h = (Ucoor)(src->height - cases[i].sy);
			}
			for (s = 0; s < SENTINELS; s++) {
				pj_set_rast(view, sentinel[s]);
				mu_assert_int_eq(Success, pj_zoomblit(src, cases[i].sx, cases[i].sy, view,
													  cases[i].dx, cases[i].dy, w, h, 1, 1));
				grab_view(a);
				pj_set_rast(view, sentinel[s]);
				pj_blitrect(src, cases[i].sx, cases[i].sy, view, cases[i].dx, cases[i].dy, w, h);
				grab_view(b);
				if (memcmp(a, b, sizeof(a)) != 0) {
					fprintf(stderr, "  case %d sentinel %d differs\n", (int)i, s);
					++n;
				}
				/* and the copy really happened */
				if (a[cases[i].dy * VIEW_W + cases[i].dx] !=
					(Pixel)pj_get_dot(src, cases[i].sx, cases[i].sy)) {
					fprintf(stderr, "  case %d sentinel %d not copied\n", (int)i, s);
					++n;
				}
			}
		}
	}
	mu_assert_int_eq(0, n);
	mu_check(undo_fixture_checksum() == pencel_sum); /* source untouched */
}

/* Two pages, the second one inaccessible: bytes placed at the end of the
 * first page are followed directly by memory that faults when read. */
static UBYTE* guarded_pages(size_t* page)
{
#ifdef _WIN32
	SYSTEM_INFO si;
	DWORD old;
	UBYTE* p;

	GetSystemInfo(&si);
	*page = si.dwPageSize;
	p = VirtualAlloc(NULL, 2 * *page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	if (p == NULL || !VirtualProtect(p + *page, *page, PAGE_NOACCESS, &old)) {
		return NULL;
	}
	return p;
#else
	void* p;

	*page = (size_t)sysconf(_SC_PAGESIZE);
	p = mmap(NULL, 2 * *page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	if (p == MAP_FAILED || mprotect((UBYTE*)p + *page, *page, PROT_NONE) != 0) {
		return NULL;
	}
	return p;
#endif
}

static void free_guarded_pages(UBYTE* p, size_t page)
{
#ifdef _WIN32
	(void)page;
	VirtualFree(p, 0, MEM_RELEASE);
#else
	munmap(p, 2 * page);
#endif
}

typedef struct {
	const Pixel* row;
	Coor x, y;
} Rowref;

static int guarded_row_val(Coor px, Coor py, void* data)
{
	Rowref* r = data;
	Pixel p = r->row[px - r->x];
	(void)py;
	return p == TCOLOR ? -1 : xlat[p];
}

/* A cursor row whose last pixels are the transparent colour, lying at the
 * very end of readable memory: zoom_txlatblit must read exactly the row's
 * pixels (an over-read faults on the guard page) and draw the opaque ones. */
MU_TEST(zoom_txlatblit_row_ending_in_tcolor_reads_only_its_pixels)
{
	enum { ROW_W = 6 };
	static const Pixel row[ROW_W] = {0x11, TCOLOR, 0x12, 0x13, TCOLOR, TCOLOR};
	static const int scales[] = {1, 2, 5};
	Tcolxldat tcxl;
	Bytemap fake;
	UBYTE* pages;
	UBYTE* seg;
	size_t page, k;
	int over, i, bad = 0;

	mu_check(begin());
	pages = guarded_pages(&page);
	mu_check(pages != NULL);
	if (pages == NULL) {
		return;
	}
	seg = pages + page - ROW_W;
	memcpy(seg, row, ROW_W);

	/* tcel's header, pointed at the guarded row */
	mu_assert_int_eq(RT_BYTEMAP, tcel->type);
	memcpy(&fake, tcel, sizeof(fake));
	fake.width = ROW_W;
	fake.height = 1;
	fake.bm.bpr = ROW_W;
	fake.bm.bp[0] = seg;

	memset(&tcxl, 0, sizeof(tcxl));
	tcxl.tcolor = TCOLOR;
	tcxl.xlat = xlat;
	for (over = 0; over < 2; over++) {
		mu_check(open_view(over));
		for (k = 0; k < Array_els(scales); k++) {
			for (i = 0; i < SENTINELS; i++) {
				Rowref r;
				attach(scales[k]);
				clear_view(sentinel[i]);
				r.row = row;
				r.x = vl.zrect.x + 1;
				r.y = vl.zrect.y + 1;
				zoom_txlatblit((Raster*)&fake, 0, 0, ROW_W, 1, r.x, r.y, &tcxl);
				expect_region(r.x, r.y, ROW_W, 1, guarded_row_val, &r);
				bad += mismatches();
			}
		}
	}
	free_guarded_pages(pages, page);
	mu_assert_int_eq(0, bad);
}

MU_TEST_SUITE(zoom_scale_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(zoom_mirror_functions_at_scale_2_and_5_match_reference_scaling);
	MU_RUN_TEST(zoom_mirror_functions_at_scale_1_characterised);
	MU_RUN_TEST(pj_zoomblit_scale_1_equals_blitrect);
	MU_RUN_TEST(zoom_txlatblit_row_ending_in_tcolor_reads_only_its_pixels);
}

int main(void)
{
	MU_RUN_SUITE(zoom_scale_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
