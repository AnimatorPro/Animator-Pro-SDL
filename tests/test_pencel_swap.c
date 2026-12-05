/* test_pencel_swap.c - the pen tools and inks run against a pencel that is a
 * different-size window.
 *
 * The 3D view paints by pointing vb.pencel at the view window for the length
 * of one tool invocation.  This harness performs that swap by hand: in the
 * fixture's 64x48 pencel it opens a 200x150 window and swaps in the window,
 * a window-sized undof, a window-sized mask (bit set = protected), Multi off,
 * zoom off, a full render clip and the modal undo suspension.  It then runs
 * the tools with each ink and checks the window against an oracle: the same
 * operation on a real 200x150 pencel (set_penwndo_size), byte for byte.
 */

#define INPUT_INTERNALS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "brush.h"
#include "errcodes.h"
#include "flicel.h"
#include "idriver.h"
#include "inkdot.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "marqi.h"
#include "mask.h"
#include "pentools.h"
#include "rastcall.h"
#include "rcel.h"
#include "redo.h"
#include "render.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "undo_sites.h"
#include "util.h"
#include "wndo.h"
#include "zoom.h"

extern void reres_settings(void);
extern Errcode set_penwndo_size(SHORT width, SHORT height);

#define VW 200
#define VH 150
#define VX 12
#define VY 8
#define PEN_COLOR 7

/*------------------------------------------------------------------------*/
/* The view's index image and paint mask */

static Pixel image_dot(int x, int y)
{
	/* 20x15 blocks of distinct indices, so Fill and Flood have regions and
	 * inks that read neighbours see edges.  The left half is speckled with
	 * the pen colour and with single odd pixels, for Close, Sweep and Unzag;
	 * the right half is plain, for Fill and Flood.  A patch of pen-colour
	 * lines broken by one-pixel gaps is there for Close. */
	Pixel block = (Pixel)(32 + ((x / 20) * 3 + (y / 15) * 5) % 64);

	if (x >= 40 && x < 60 && y >= 100 && y < 120) {
		return (x % 4 == 0 && y % 5 != 0) ? PEN_COLOR : block;
	}
	if (x < 100 && (x * 7 + y * 11) % 9 == 0) {
		return PEN_COLOR;
	}
	if (x < 100 && (x * 5 + y * 3) % 13 == 0) {
		return (Pixel)(block + 1);
	}
	return block;
}

static bool protected_dot(int x, int y)
{
	return (((x >> 3) ^ (y >> 3)) & 1) != 0;
}

static void load_image(Rcel* r)
{
	Pixel row[VW];
	int x, y;

	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			row[x] = image_dot(x, y);
		}
		pj_put_hseg(r, row, 0, y, VW);
	}
}

static void load_paint_mask(Bitmap* m)
{
	int x, y;

	pj_clear_rast(m);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (protected_dot(x, y)) {
				pj_put_dot(m, 1, x, y);
			}
		}
	}
}

static void read_rast(void* r, int w, int h, Pixel* out)
{
	int y;

	for (y = 0; y < h; y++) {
		pj_get_hseg(r, out + y * w, 0, y, w);
	}
}

static unsigned long hash_bytes(const UBYTE* p, long n, unsigned long h)
{
	while (--n >= 0) {
		h = h * 33 + *p++;
	}
	return h;
}

static unsigned long hash_rast(void* r, int w, int h)
{
	Pixel row[1024];
	unsigned long sum = 5381;
	int y;

	for (y = 0; y < h; y++) {
		pj_get_hseg(r, row, 0, y, w);
		sum = hash_bytes(row, w, sum);
	}
	return sum;
}

static unsigned long hash_bitmap(Bitmap* b)
{
	if (b == NULL) {
		return 0;
	}
	return hash_bytes(b->bm.bp[0], (long)b->bm.bpr * b->height, 5381);
}

/*------------------------------------------------------------------------*/
/* The swap (design 4.12.3 step 3), plus what the spike found it needs */

typedef struct {
	/* swapped objects */
	Rcel* pencel;
	Rcel* undof;
	Bitmap* mask;
	BYTE use_mask, make_mask, multi, zoom_open;
	Rendata rdta;
	/* found by the spike: the marquees draw into the zoom window whenever
	 * vl.zoomwndo is set, whatever vs.zoom_open says */
	Wndo* zoomwndo;
	/* found by the spike: pencel-size-relative settings (reres_settings) */
	SHORT flidiag_scale;
	Short_xy flicent, rgc;
	SHORT rgr;
	Rectangle grid, expand_pos;
	/* found by the spike: state tools write while they run.  The redo
	 * record (vs.redo and the points file) is left cleared, as 4.12.3 step 5
	 * says: it is in view coordinates. */
	char dirty_frame;
	long dirty_strokes;
	/* the view */
	Wndo* view;
	Rcel* vundof;
	Bitmap* vmask;
} Swap;

extern char dirty_frame;
extern long dirty_strokes;

static Errcode open_view(Swap* s)
{
	WndoInit wi;
	Errcode err;

	memset(s, 0, sizeof(*s));
	memset(&wi, 0, sizeof(wi));
	wi.x = VX;
	wi.y = VY;
	wi.width = VW;
	wi.height = VH;
	wi.screen = vb.screen;
	wi.over = NULL; /* on top of everything, the pencel included */
	wi.flags = WNDO_NOCLEAR;
	if ((err = open_wndo(&s->view, &wi)) < Success) {
		return err;
	}
	if ((err = valloc_ramcel(&s->vundof, VW, VH)) < Success) {
		return err;
	}
	return alloc_mask(&s->vmask, VW, VH);
}

static void close_view(Swap* s)
{
	if (s->vmask != NULL) {
		free_mask(s->vmask);
	}
	if (s->vundof != NULL) {
		pj_rcel_free(s->vundof);
	}
	if (s->view != NULL) {
		close_wndo(s->view);
	}
	memset(s, 0, sizeof(*s));
}

static void swap_in(Swap* s)
{
	s->pencel = vb.pencel;
	s->undof = undof;
	s->mask = mask_rast;
	s->use_mask = vs.use_mask;
	s->make_mask = vs.make_mask;
	s->multi = vs.multi;
	s->zoom_open = vs.zoom_open;
	s->zoomwndo = vl.zoomwndo;
	s->rdta = rdta;
	s->flidiag_scale = vl.flidiag_scale;
	s->flicent = vl.flicent;
	s->rgc = vl.rgc;
	s->rgr = vl.rgr;
	s->expand_pos = vl.expand_pos;
	s->grid = vl.grid;
	s->dirty_frame = dirty_frame;
	s->dirty_strokes = dirty_strokes;

	vb.pencel = (Rcel*)s->view;
	undof = s->vundof;
	mask_rast = s->vmask;
	vs.use_mask = 1;
	vs.make_mask = 0;
	vs.multi = 0;
	vs.zoom_open = 0;
	vl.zoomwndo = NULL;
	set_render_clip(NULL);
	reres_settings(); /* R Grad centre and radius, grid: view-relative */
	undo_modal_enter();
}

static void swap_out(Swap* s)
{
	undo_modal_leave();
	vb.pencel = s->pencel;
	undof = s->undof;
	mask_rast = s->mask;
	vs.use_mask = s->use_mask;
	vs.make_mask = s->make_mask;
	vs.multi = s->multi;
	vs.zoom_open = s->zoom_open;
	vl.zoomwndo = s->zoomwndo;
	rdta = s->rdta;
	vl.flidiag_scale = s->flidiag_scale;
	vl.flicent = s->flicent;
	vl.rgc = s->rgc;
	vl.rgr = s->rgr;
	vl.expand_pos = s->expand_pos;
	vl.grid = s->grid;
	clear_redo();
	dirty_frame = s->dirty_frame;
	dirty_strokes = s->dirty_strokes;
}

/*------------------------------------------------------------------------*/
/* Tools */

enum {
	T_LINE,
	T_BOX,
	T_CIRCLE,
	T_DISK,
	T_DRAW,
	T_STREAK,
	T_DRIZZLE,
	T_SPRAY,
	T_FILL,
	T_FLOOD,
	T_COUNT
};

static const char* tool_names[T_COUNT] = {"line",   "box",     "circle", "disk", "draw",
										  "streak", "drizzle", "spray",  "fill", "flood"};

/* A stroke that runs past every edge of the 64x48 pencel and off the view. */
static const Short_xy stroke[] = {
	{5, 5},     {60, 40},   {70, 50},  {120, 30}, {190, 20}, {205, 70},
	{150, 140}, {100, 160}, {40, 120}, {-6, 90},  {30, 60},  {90, 75},
};
#define STROKE_COUNT ((int)(sizeof(stroke) / sizeof(stroke[0])))

typedef struct {
	int ix;
} Stroke_play;

static Errcode play_stroke(Pos_p* p, void* data, SHORT mode)
{
	Stroke_play* sp = data;
	(void)mode;

	if (sp->ix >= STROKE_COUNT) {
		return Success + 1;
	}
	/* Pull and Smear read the mouse's last move from the icb */
	icb.lastsx = icb.sx;
	icb.lastsy = icb.sy;
	icb.sx = VX + stroke[sp->ix].x;
	icb.sy = VY + stroke[sp->ix].y;
	p->x = stroke[sp->ix].x;
	p->y = stroke[sp->ix].y;
	p->pressure = PRESSURE_MAX;
	sp->ix++;
	return Success;
}

static Errcode run_tool(int tool)
{
	Errcode err = Success;
	Stroke_play sp = {0};
	SHORT osx = icb.sx, osy = icb.sy, olastsx = icb.lastsx, olastsy = icb.lastsy;

	icb.sx = icb.lastsx = VX + stroke[0].x;
	icb.sy = icb.lastsy = VY + stroke[0].y;
	switch (tool) {
		case T_LINE: {
			Short_xy xys[2] = {{3, 140}, {196, 6}};
			err = line_apply(xys);
			break;
		}
		case T_BOX: {
			Rectangle r = {30, 20, 150, 110};
			vs.fillp = 1;
			err = box_apply(&r);
			break;
		}
		case T_CIRCLE:
		case T_DISK: {
			Circle_p c;
			c.center.x = 110;
			c.center.y = 80;
			c.diam = 130;
			vs.fillp = (tool == T_DISK);
			err = circle_apply(&c);
			break;
		}
		case T_DRAW:
		case T_STREAK:
		case T_DRIZZLE:
			disable_lsp_ink();
			err = dtool_loop(play_stroke, &sp,
							 tool == T_DRAW     ? DT_DRAW
							 : tool == T_STREAK ? DT_STREAK
												: DT_DRIZZLE);
			enable_lsp_ink();
			break;
		case T_SPRAY:
			/* above size 2 the spray loop is time-limited, not repeatable */
			set_brush_size(2);
			if ((err = start_save_redo_points()) >= Success) {
				err = spray_loop(play_stroke, &sp, false);
				end_save_redo_points();
			}
			save_redo_spray();
			break;
		case T_FILL: {
			Short_xy p = {150, 40};
			err = save_redo_fill(&p);
			break;
		}
		case T_FLOOD: {
			/* flood from the centre out to the colour of the block at 0,0 */
			Short_xy p[2] = {{185, 5}, {150, 40}};
			err = save_redo_flood(p);
			break;
		}
	}
	icb.sx = osx;
	icb.sy = osy;
	icb.lastsx = olastsx;
	icb.lastsy = olastsy;
	return err;
}

/*------------------------------------------------------------------------*/
/* Inks (design 7.6) */

typedef struct {
	int id;
	const char* name;
} Ink_case;

static const Ink_case all_inks[] = {
	{opq_INKID, "Opaque"}, {vsp_INKID, "V Grad"}, {hsp_INKID, "H Grad"},  {lsp_INKID, "L Grad"},
	{rad_INKID, "R Grad"}, {pull_INKID, "Pull"},  {tsp_INKID, "Glass"},   {tlc_INKID, "Glaze"},
	{dar_INKID, "Dark"},   {bri_INKID, "Bright"}, {des_INKID, "Gray"},    {add_INKID, "Add"},
	{glr_INKID, "Glow"},   {xor_INKID, "XOR"},    {soft_INKID, "Soften"}, {smea_INKID, "Smear"},
	{emb_INKID, "Emboss"}, {anti_INKID, "Unzag"}, {out_INKID, "Hollow"},  {clh_INKID, "Close"},
	{cry_INKID, "Spark"},  {shat_INKID, "Split"}, {jmb_INKID, "Jumble"},  {swe_INKID, "Sweep"},
	{rvl_INKID, "Scrape"}, {celt_INKID, "Tile"},
};
#define INK_COUNT ((int)(sizeof(all_inks) / sizeof(all_inks[0])))

/* Scrape reads the swap screen, which stays the size of the real pencel; its
 * hline reads it unclipped (GET_HSEG), so view coordinates beyond 64x48 read
 * outside the buffer.  It is refused in 3D and not run here. */
static bool ink_in_battery(int id)
{
	return id != rvl_INKID;
}

/* The cel Tile ink reads: the same 24x18 cel at 5,6 for the oracle and the
 * swap, cut from the real pencel before the swap. */
static Errcode make_tile_cel(void)
{
	Rectangle r = {5, 6, 24, 18};
	int x, y;

	for (y = r.y; y < r.y + r.height; y++) {
		for (x = r.x; x < r.x + r.width; x++) {
			pj_put_dot(vb.pencel, (Pixel)(100 + ((x * 5) ^ (y * 3)) % 40), x, y);
		}
	}
	return cel_get_rect(&r);
}

/* Common settings for a case, the same for the oracle and the swap. */
static void set_case(int ink_id)
{
	id_set_curink(ink_id);
	vs.ccolor = PEN_COLOR;
	vs.cycle_draw = 0;
	vs.use_brush = 1;
	vs.box_bevel = 0;
	vs.color2 = 0;
	vs.fillp = 0;
	set_brush_size(5);
	pj_srandom(1);
}

/* Load the image into the current pencel and its undof, run one case, and
 * read the result back. */
static Errcode run_case(int tool, int ink_id, Pixel* out)
{
	Errcode err;

	load_image(vb.pencel);
	pj_blitrect(vb.pencel, 0, 0, undof, 0, 0, VW, VH);
	pj_cmap_copy(vb.pencel->cmap, undof->cmap);
	load_paint_mask(mask_rast);
	set_case(ink_id);
	set_render_clip(NULL);
	err = run_tool(tool);
	read_rast(vb.pencel, VW, VH, out);
	return err;
}

/*------------------------------------------------------------------------*/
/* Scripted input */

typedef struct {
	SHORT x, y; /* view-relative */
	LONG buttons;
} Input_step;

static const Input_step *script, *script_end;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];

static Errcode script_input(Idriver* idr)
{
	if (script < script_end) {
		idr->pos[0] = VX + script->x;
		idr->pos[1] = VY + script->y;
		idr->buttons = script->buttons;
		script++;
	}
	return Success;
}

static Idr_library script_lib = {NULL, NULL, script_input, NULL};
static Idriver script_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];

/* Replace the input driver with one that plays a script, then holds its last
 * position, in view coordinates.  It starts held at x,y with no buttons. */
static void install_driver(SHORT x, SHORT y)
{
	int i;

	memset(&script_drv, 0, sizeof(script_drv));
	script_drv.lib = &script_lib;
	script_drv.channel_count = 2;
	script_drv.does_keys = 1;
	script_drv.pos = drv_pos;
	script_drv.min = drv_min;
	script_drv.max = drv_max;
	script_drv.clipmax = drv_clipmax;
	script_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	drv_pos[0] = VX + x;
	drv_pos[1] = VY + y;
	script = script_end = NULL;
	saved_drv = icb.idriver;
	icb.idriver = &script_drv;
}

static void remove_driver(void)
{
	int i;

	icb.idriver = saved_drv;
	for (i = 0; i < 2; i++) {
		icb.p[i] = saved_p[i];
		icb.q[i] = saved_q[i];
	}
}

/*------------------------------------------------------------------------*/
/* Results for every tool x ink: from a real 200x150 pencel (the oracle) and
 * through the swap. */

#define PIX (VW * VH)

static Pixel* oracle;  /* [T_COUNT][INK_COUNT][PIX] */
static Pixel* swapped; /* same layout */
static Errcode oracle_err[T_COUNT][INK_COUNT];
static Errcode swapped_err[T_COUNT][INK_COUNT];
static bool battery_ran;

static Pixel* result(Pixel* base, int tool, int ink)
{
	return base + ((size_t)tool * INK_COUNT + ink) * PIX;
}

/* Run every case on a native 200x150 pencel.  The fixture is re-made
 * afterwards, which puts the pencel back at its own size. */
static Errcode run_oracle(void)
{
	Bitmap* omask = mask_rast;
	Bitmap* m = NULL;
	Vsettings ovs = vs;
	Errcode err;
	int t, i;

	if ((err = set_penwndo_size(VW, VH)) < Success) {
		return err;
	}
	vs = ovs; /* set_penwndo_size rescales nothing in vs, but be sure */
	if ((err = make_tile_cel()) < Success) {
		return err;
	}
	if ((err = alloc_mask(&m, VW, VH)) < Success) {
		return err;
	}
	mask_rast = m;
	vs.use_mask = 1;
	vs.make_mask = 0;
	vs.multi = 0;
	vs.zoom_open = 0;
	undo_modal_enter();
	for (t = 0; t < T_COUNT; t++) {
		for (i = 0; i < INK_COUNT; i++) {
			if (ink_in_battery(all_inks[i].id)) {
				oracle_err[t][i] = run_case(t, all_inks[i].id, result(oracle, t, i));
			}
		}
	}
	undo_modal_leave();
	mask_rast = omask;
	free_mask(m);
	free_the_cel();
	vs = ovs;
	return Success;
}

static Errcode run_swapped(void)
{
	Swap s;
	Errcode err;
	int t, i;

	if ((err = make_tile_cel()) < Success) {
		return err;
	}
	if ((err = open_view(&s)) < Success) {
		close_view(&s);
		return err;
	}
	swap_in(&s);
	for (t = 0; t < T_COUNT; t++) {
		for (i = 0; i < INK_COUNT; i++) {
			if (ink_in_battery(all_inks[i].id)) {
				swapped_err[t][i] = run_case(t, all_inks[i].id, result(swapped, t, i));
			}
		}
	}
	swap_out(&s);
	close_view(&s);
	free_the_cel();
	return Success;
}

static bool case_matches(int tool, int ink)
{
	return oracle_err[tool][ink] == swapped_err[tool][ink] &&
		   memcmp(result(oracle, tool, ink), result(swapped, tool, ink), PIX) == 0;
}

static int case_diffs(int tool, int ink)
{
	const Pixel* a = result(oracle, tool, ink);
	const Pixel* b = result(swapped, tool, ink);
	int n = 0, k;

	for (k = 0; k < PIX; k++) {
		n += a[k] != b[k];
	}
	return n;
}

static bool run_battery(void)
{
	if (battery_ran) {
		return true;
	}
	oracle = calloc((size_t)T_COUNT * INK_COUNT, PIX);
	swapped = calloc((size_t)T_COUNT * INK_COUNT, PIX);
	if (oracle == NULL || swapped == NULL) {
		return false;
	}
	/* Pull and Smear read the mouse's last move, and the abort polls inside
	 * the tools read the mouse on a timer: hold it still where the strokes
	 * start, so every case is repeatable. */
	install_driver(stroke[0].x, stroke[0].y);
	if (undo_fixture_init(1) < Success || run_swapped() < Success ||
		undo_fixture_init(1) < Success || run_oracle() < Success) {
		remove_driver();
		return false;
	}
	remove_driver();
	undo_fixture_cleanup();
	battery_ran = true;

	if (getenv("PENCEL_SWAP_TABLE") != NULL) {
		int t, i;

		printf("\n%-8s", "ink");
		for (t = 0; t < T_COUNT; t++) {
			printf(" %8s", tool_names[t]);
		}
		printf("\n");
		for (i = 0; i < INK_COUNT; i++) {
			if (!ink_in_battery(all_inks[i].id)) {
				continue;
			}
			printf("%-8s", all_inks[i].name);
			for (t = 0; t < T_COUNT; t++) {
				if (case_matches(t, i)) {
					printf(" %8s", "ok");
				} else {
					printf(" %4d/%3d", case_diffs(t, i), (int)swapped_err[t][i]);
				}
			}
			printf("\n");
		}
	}
	return true;
}

/*------------------------------------------------------------------------*/
/* Tests */

static void setup(void)
{
}

static void teardown(void)
{
	undo_fixture_cleanup();
}

/* Real state the swap must leave exactly as it found it. */
typedef struct {
	Rcel* pencel;
	Rcel* undof;
	Bitmap* mask;
	unsigned long pencel_sum, undof_sum, mask_sum, screen_sum;
	BYTE use_mask, make_mask, multi, zoom_open;
	Cliprect cr;
	uint64_t undo_count, redo_count;
	SHORT redo_type;
	char dirty_frame;
	Short_xy rgc;
	SHORT rgr;
} Real_state;

static void take_real_state(Real_state* r)
{
	r->pencel = vb.pencel;
	r->undof = undof;
	r->mask = mask_rast;
	r->pencel_sum = undo_fixture_checksum();
	r->undof_sum = hash_rast(undof, undof->width, undof->height);
	r->mask_sum = hash_bitmap(mask_rast);
	r->screen_sum = hash_rast(&vb.screen->wndo, vb.screen->wndo.width, vb.screen->wndo.height);
	r->use_mask = vs.use_mask;
	r->make_mask = vs.make_mask;
	r->multi = vs.multi;
	r->zoom_open = vs.zoom_open;
	r->cr = rdta.cr;
	r->undo_count = undo_stack_count();
	r->redo_count = redo_stack_count();
	r->redo_type = vs.redo.type;
	r->dirty_frame = dirty_frame;
	r->rgc = vl.rgc;
	r->rgr = vl.rgr;
}

static bool same_real_state(const Real_state* a, const Real_state* b)
{
	return a->pencel == b->pencel && a->undof == b->undof && a->mask == b->mask &&
		   a->pencel_sum == b->pencel_sum && a->undof_sum == b->undof_sum &&
		   a->mask_sum == b->mask_sum && a->use_mask == b->use_mask &&
		   a->make_mask == b->make_mask && a->multi == b->multi && a->zoom_open == b->zoom_open &&
		   memcmp(&a->cr, &b->cr, sizeof(a->cr)) == 0 && a->undo_count == b->undo_count &&
		   a->redo_count == b->redo_count && a->dirty_frame == b->dirty_frame &&
		   a->rgc.x == b->rgc.x && a->rgc.y == b->rgc.y && a->rgr == b->rgr;
}

/* A real frame with an undo entry, a redo record, a mask with bits and
 * Create Mask on, so the swap has something to lose. */
static bool begin_real(void)
{
	if (undo_fixture_init(1) < Success || undo_init() < Success) {
		return false;
	}
	undo_fixture_draw_pattern(3);
	if (undo_begin(UNDO_FRAME) < Success) {
		return false;
	}
	undo_fixture_draw_pattern(4);
	save_undo();
	if (alloc_the_mask() < Success) {
		return false;
	}
	pj_clear_rast(mask_rast);
	pj_set_rect(mask_rast, 1, 3, 4, 20, 10);
	vs.make_mask = 1;
	vs.use_mask = 0;
	vs.redo.type = REDO_LINE;
	dirty_frame = 0;
	return true;
}

MU_TEST(swap_restores_pencel_undof_mask_and_undo_stack_exactly)
{
	Real_state before, after;
	Swap s;
	Pixel* out = malloc(PIX);
	int t;

	mu_check(out != NULL);
	mu_check(begin_real());
	take_real_state(&before);

	mu_check(open_view(&s) >= Success);
	swap_in(&s);
	mu_check(vb.pencel == (Rcel*)s.view && undof == s.vundof && mask_rast == s.vmask);
	mu_check(vs.use_mask == 1 && vs.make_mask == 0 && vs.multi == 0 && vs.zoom_open == 0);
	mu_check(rdta.cr.MaxX == VW && rdta.cr.MaxY == VH);
	for (t = 0; t < T_COUNT; t++) {
		run_case(t, opq_INKID, out);
	}
	swap_out(&s);
	close_view(&s);

	take_real_state(&after);
	mu_check(same_real_state(&before, &after));
	/* the Repeat record would replay view coordinates on the frame */
	mu_check(before.redo_type == REDO_LINE && after.redo_type == REDO_NONE);
	/* and the history still works on the real frame */
	mu_check(undo_perform() >= Success);
	mu_check(redo_perform() >= Success);
	free_the_mask();
	free(out);
}

MU_TEST(swapped_line_box_circle_draw_in_the_window_for_opaque_ink)
{
	static const int tools[] = {T_LINE, T_BOX, T_CIRCLE, T_DISK};
	int i, k, painted;
	Pixel* out;

	mu_check(run_battery());
	for (i = 0; i < (int)(sizeof(tools) / sizeof(tools[0])); i++) {
		mu_check(swapped_err[tools[i]][0] >= Success);
		mu_check(case_matches(tools[i], 0));
		/* and it painted, including beyond the 64x48 of the real pencel */
		out = result(swapped, tools[i], 0);
		painted = 0;
		for (k = 0; k < PIX; k++) {
			if (out[k] == PEN_COLOR && image_dot(k % VW, k / VW) != PEN_COLOR &&
				(k % VW >= 64 || k / VW >= 48)) {
				painted++;
			}
		}
		mu_check(painted > 0);
	}
}

/* The inks the findings mark as working with the freehand tools. */
static const int dtool_inks[] = {
	opq_INKID,  vsp_INKID,  hsp_INKID, lsp_INKID,  rad_INKID, pull_INKID, tsp_INKID,
	tlc_INKID,  dar_INKID,  bri_INKID, des_INKID,  add_INKID, glr_INKID,  xor_INKID,
	soft_INKID, smea_INKID, emb_INKID, anti_INKID, out_INKID, clh_INKID,  cry_INKID,
	shat_INKID, jmb_INKID,  swe_INKID, celt_INKID,
};

static int changed_dots(const Pixel* out)
{
	int n = 0, k;

	for (k = 0; k < PIX; k++) {
		n += out[k] != image_dot(k % VW, k / VW);
	}
	return n;
}

static int ink_index(int id)
{
	int i;

	for (i = 0; i < INK_COUNT; i++) {
		if (all_inks[i].id == id) {
			return i;
		}
	}
	return -1;
}

MU_TEST(swapped_dtool_loop_draws_in_the_window_for_each_passing_ink)
{
	static const int tools[] = {T_DRAW, T_STREAK, T_DRIZZLE, T_SPRAY};
	int i, t, ix, changed;

	mu_check(run_battery());
	for (i = 0; i < (int)(sizeof(dtool_inks) / sizeof(dtool_inks[0])); i++) {
		ix = ink_index(dtool_inks[i]);
		mu_check(ix >= 0);
		/* the ink did something somewhere on the freehand paths */
		changed = 0;
		for (t = 0; t < (int)(sizeof(tools) / sizeof(tools[0])); t++) {
			changed += changed_dots(result(swapped, tools[t], ix));
		}
		if (changed == 0) {
			printf("\n%s changed nothing\n", all_inks[ix].name);
		}
		mu_check(changed > 0);
		for (t = 0; t < (int)(sizeof(tools) / sizeof(tools[0])); t++) {
			if (!case_matches(tools[t], ix)) {
				printf("\n%s x %s differs from a native pencel in %d pixels\n",
					   tool_names[tools[t]], all_inks[ix].name, case_diffs(tools[t], ix));
			}
			mu_check(swapped_err[tools[t]][ix] >= Success);
			mu_check(case_matches(tools[t], ix));
		}
	}
}

MU_TEST(swapped_mask_bits_keep_pixels_unpainted_on_every_path)
{
	int t, i, x, y;
	int painted_free = 0;
	Pixel* out;

	mu_check(run_battery());
	for (t = 0; t < T_COUNT; t++) {
		for (i = 0; i < INK_COUNT; i++) {
			if (!ink_in_battery(all_inks[i].id)) {
				continue;
			}
			out = result(swapped, t, i);
			for (y = 0; y < VH; y++) {
				for (x = 0; x < VW; x++) {
					Pixel p = out[y * VW + x];
					if (protected_dot(x, y)) {
						if (p != image_dot(x, y)) {
							printf("\n%s x %s painted protected %d,%d\n", tool_names[t],
								   all_inks[i].name, x, y);
						}
						mu_check(p == image_dot(x, y));
					} else if (i == 0 && p == PEN_COLOR && image_dot(x, y) != PEN_COLOR) {
						painted_free++;
					}
				}
			}
		}
	}
	/* Opaque painted the unprotected pixels it reached. */
	mu_check(painted_free > 0);
}

MU_TEST(swapped_tools_push_nothing_on_the_global_undo_stack)
{
	Swap s;
	Pixel* out = malloc(PIX);
	uint64_t undo_before, redo_before;
	int t, i;

	mu_check(out != NULL);
	mu_check(begin_real());
	undo_before = undo_stack_count();
	redo_before = redo_stack_count();
	mu_check(undo_before > 0);

	mu_check(open_view(&s) >= Success);
	swap_in(&s);
	for (t = 0; t < T_COUNT; t++) {
		for (i = 0; i < INK_COUNT; i += 5) {
			if (ink_in_battery(all_inks[i].id)) {
				run_case(t, all_inks[i].id, out);
				mu_check(undo_stack_count() == undo_before);
				mu_check(redo_stack_count() == redo_before);
			}
		}
	}
	swap_out(&s);
	close_view(&s);
	mu_check(undo_stack_count() == undo_before);
	mu_check(redo_stack_count() == redo_before);
	free_the_mask();
	free(out);
}

/*------------------------------------------------------------------------*/
/* A rubber band line with injected input */

MU_TEST(swapped_rubber_band_line_draws_in_the_window)
{
	static const Input_step steps[] = {
		{40, 30, 0}, {80, 60, 0}, {150, 100, 0}, {170, 120, 0}, {170, 120, MBPEN},
	};
	Mouset omset = icb.mset;
	procmouse_func oproc = icb.procmouse;
	Swap s;
	Short_xy xys[2];
	Pixel* before = malloc(PIX);
	Pixel* after = malloc(PIX);
	Pixel* expect = malloc(PIX);
	uint64_t undo_before;
	Errcode err;

	mu_check(before && after && expect);
	mu_check(undo_fixture_init(1) >= Success);
	mu_check(undo_init() >= Success);
	undo_fixture_draw_pattern(5);
	mu_check(undo_begin(UNDO_FRAME) >= Success);
	undo_before = undo_stack_count();
	mu_check(undo_before > 0);

	mu_check(open_view(&s) >= Success);
	swap_in(&s);
	load_image(vb.pencel);
	save_undo();
	load_paint_mask(mask_rast);
	set_case(opq_INKID);
	vs.use_brush = 0;

	/* the pen goes down at 20,10 in the view */
	install_driver(20, 10);
	icb.procmouse = NULL;
	icb.mset.oset.x = VX;
	icb.mset.oset.y = VY;
	check_input(ANY_INPUT);
	mu_check(icb.mx == 20 && icb.my == 10);

	read_rast(vb.pencel, VW, VH, before);
	script = steps;
	script_end = steps + sizeof(steps) / sizeof(steps[0]);
	err = get_rub_line(xys);
	read_rast(vb.pencel, VW, VH, after);
	mu_check(err >= Success);
	mu_check(xys[0].x == 20 && xys[0].y == 10 && xys[1].x == 170 && xys[1].y == 120);
	/* the marquee is gone again */
	mu_check(memcmp(before, after, PIX) == 0);
	line_apply(xys);
	read_rast(vb.pencel, VW, VH, after);

	/* same line, given directly */
	load_image(vb.pencel);
	save_undo();
	line_apply(xys);
	read_rast(vb.pencel, VW, VH, expect);
	mu_check(memcmp(after, expect, PIX) == 0);
	mu_check(memcmp(after, before, PIX) != 0);
	mu_check(undo_stack_count() == undo_before);

	swap_out(&s);
	close_view(&s);
	remove_driver();
	icb.procmouse = oproc;
	icb.mset = omset;
	free(before);
	free(after);
	free(expect);
}

/* With the zoom window open on the real pencel, a rubber band in the view
 * must not draw into it: the marquee code picks its windows from
 * vl.zoomwndo, not from vs.zoom_open. */
MU_TEST(swapped_rubber_band_leaves_an_open_zoom_window_alone)
{
	static const Input_step steps[] = {
		{30, 20, 0},
		{90, 70, 0},
		{120, 110, 0},
		{120, 110, MBPEN},
	};
	Mouset omset = icb.mset;
	procmouse_func oproc = icb.procmouse;
	Wndo* zw;
	unsigned long zsum;
	Swap s;
	Short_xy xys[2];
	Errcode err;

	mu_check(undo_fixture_init(1) >= Success);
	undo_fixture_draw_pattern(6);
	vs.zoom_open = 1; /* open it as at startup: no rectangle to place */
	init_zoom();
	mu_check(vs.zoom_open && vl.zoomwndo != NULL);
	zw = vl.zoomwndo;
	zsum = hash_rast(zw, zw->width, zw->height);

	mu_check(open_view(&s) >= Success);
	swap_in(&s);
	load_image(vb.pencel);
	save_undo();
	load_paint_mask(mask_rast);
	set_case(opq_INKID);
	vs.use_brush = 0;

	install_driver(30, 20);
	icb.procmouse = NULL;
	icb.mset.oset.x = VX;
	icb.mset.oset.y = VY;
	check_input(ANY_INPUT);
	script = steps;
	script_end = steps + sizeof(steps) / sizeof(steps[0]);
	err = get_rub_line(xys);
	mu_check(err >= Success);
	line_apply(xys);
	mu_check(hash_rast(zw, zw->width, zw->height) == zsum);
	remove_driver();
	icb.procmouse = oproc;
	icb.mset = omset;

	swap_out(&s);
	close_view(&s);
	mu_check(vs.zoom_open && vl.zoomwndo == zw);
	ktoggle_zoom();
	mu_check(!vs.zoom_open);
}

MU_TEST_SUITE(pencel_swap_suite)
{
	MU_SUITE_CONFIGURE(&setup, &teardown);
	MU_RUN_TEST(swap_restores_pencel_undof_mask_and_undo_stack_exactly);
	MU_RUN_TEST(swapped_line_box_circle_draw_in_the_window_for_opaque_ink);
	MU_RUN_TEST(swapped_dtool_loop_draws_in_the_window_for_each_passing_ink);
	MU_RUN_TEST(swapped_mask_bits_keep_pixels_unpainted_on_every_path);
	MU_RUN_TEST(swapped_tools_push_nothing_on_the_global_undo_stack);
	MU_RUN_TEST(swapped_rubber_band_line_draws_in_the_window);
	MU_RUN_TEST(swapped_rubber_band_leaves_an_open_zoom_window_alone);
}

int main(void)
{
	MU_RUN_SUITE(pencel_swap_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	free(oracle);
	free(swapped);
	return MU_EXIT_CODE;
}
