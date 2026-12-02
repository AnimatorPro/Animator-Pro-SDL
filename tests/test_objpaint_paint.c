/* test_objpaint_paint.c - 3D painting end to end (design 4.12.3, 7): the
 * real pen tools, through the session's real menu loop with scripted
 * input, on the real objpaint.poe.  A stroke in the 3D view changes the
 * texels of the current frame where the camera says it should, is one
 * undo step, and the views follow.
 *
 * The fixture model is a unit cube centred on the origin.  Each face has a
 * 16 x 16 texel cell of the 64 x 48 texture (the fixture's frame, through
 * ObjTextureAddBlank): +X the top left cell, the others beside and below
 * it, and the last cells covered by no face.  The camera is fixed: azimuth
 * 0 and elevation 0, so sin and cos are exact and the camera looks down -X
 * at the +X face, square on, with screen right +Y and screen up +Z.  Its
 * distance puts PPT screen pixels on each texel, so the texel a screen
 * point lands on is known without asking the module.  The other faces are
 * edge on or behind and do not show.
 *
 * A second model, tests/objpaint/parts.obj with its two textures, gives a
 * surface of another texture; objpaint.poc itself, on parts.obj, gives the
 * Scrape message from objpaint.mu and the export of a texture painted in
 * the 3D view.
 *
 * With OBJPAINT_PNG_DIR set in the environment the tests write
 * objpaint_paint_box.png (the Box and Line strokes on the cube),
 * objpaint_paint_split.png (two Draw strokes in the split layout),
 * objpaint_paint_seam.png (a stroke across the cube's edge, a UV seam) and
 * objpaint_paint_poc.png (objpaint.poc's 3D view after a stroke), and
 * objpaint_ring_sphere_off.png and objpaint_ring_sphere_cone.png: the brush
 * ring on a UV sphere near its silhouette, limit Off and Normal Cone (20
 * degrees). */

#define INPUT_INTERNALS
#include "minunit.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "brush.h"
#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "golden_frame.h"
#include "idriver.h"
#include "inks.h"
#include "input.h"
#include "jfile.h"
#include "jimk.h"
#include "mask.h"
#include "menus.h"
#include "miniz.h"
#include "options.h"
#include "palmenu.h"
#include "pentools.h"
#include "picdrive.h"
#include "pocolib.h"
#include "poly.h"
#include "qpoco.h"
#include "rastcurs.h"
#include "render.h"
#include "smode.h"
#include "u8file.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#include "wndo.h"
#include "zoom.h"

#ifndef OBJPAINT_POE
#error OBJPAINT_POE must name the built objpaint.poe
#endif

#define TEX_W UNDO_FIXTURE_WIDTH  /* 64 */
#define TEX_H UNDO_FIXTURE_HEIGHT /* 48 */
#define CELL 16                   /* texels a face's side */
#define PPT 6                     /* screen pixels a texel, near */
#define PPT_FAR 3                 /* and far */

/* Pen colours no texel holds before a stroke: the pattern is 16 .. 79. */
#define PEN_C 200
#define PEN_C2 201
#define PATTERN_LO 16
#define PATTERN_HI 79

/* A key nothing takes: it ends a tool waiting for its next stroke. */
#define END_KEY 'x'

/* The proxy view's fill index (smodeview.c). */
#define PROXY_FILL 0

/*----------------------------------------------------------------------------
 * Scripted input
 *--------------------------------------------------------------------------*/

typedef struct {
	SHORT x, y;
	LONG buttons;
	USHORT key;
	SDL_Keymod mods;
	void (*probe)(void);
} Step;

#define MAX_STEPS 256

static Step steps[MAX_STEPS];
static int step_count;
static int step_ix;
static int tail_polls;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver step_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static bool driver_installed;

/* The steps (each probe runs as its step is read), then Escape while the
 * session is idle, so the loop ends. */
static Errcode step_input(Idriver* idr)
{
	idr->buttons = 0;
	idr->key_code = 0;
	SDL_SetModState(SDL_KMOD_NONE);
	if (step_ix < step_count) {
		const Step* s = &steps[step_ix++];

		if (s->probe != NULL) {
			s->probe();
		}
		SDL_SetModState(s->mods);
		drv_pos[0] = s->x;
		drv_pos[1] = s->y;
		idr->buttons = s->buttons;
		idr->key_code = s->key;
		return Success;
	}
	++tail_polls;
	if ((tail_polls & 1) != 0 && (!smode_active() || (!smode_closing() && !smode_in_callback()))) {
		idr->key_code = ESCKEY;
	} else if (tail_polls > 200 && (tail_polls & 3) == 2) {
		idr->buttons = MBRIGHT;
	}
	return Success;
}

static Idr_library step_lib = {NULL, NULL, step_input, NULL};

static void add_step_mods(int x, int y, LONG buttons, USHORT key, SDL_Keymod mods,
						  void (*probe)(void))
{
	Step* s;

	if (step_count >= MAX_STEPS) {
		return;
	}
	s = &steps[step_count++];
	s->x = (SHORT)x;
	s->y = (SHORT)y;
	s->buttons = buttons;
	s->key = key;
	s->mods = mods;
	s->probe = probe;
}

static void add_step(int x, int y, LONG buttons, void (*probe)(void))
{
	add_step_mods(x, y, buttons, 0, SDL_KMOD_NONE, probe);
}

/* A click at x, y: there, down, up, up. */
static void add_click(int x, int y)
{
	add_step(x, y, 0, NULL);
	add_step(x, y, MBPEN, NULL);
	add_step(x, y, 0, NULL);
	add_step(x, y, 0, NULL);
}

static void add_key(int x, int y, USHORT key, SDL_Keymod mods)
{
	add_step_mods(x, y, 0, key, mods, NULL);
	add_step(x, y, 0, NULL);
	add_step(x, y, 0, NULL);
}

/* A pen-down drag through screen points pts[0 .. n - 1], then up.  probe
 * runs as the last point is read, inside the stroke. */
static void add_drag(const int* pts, int n, void (*probe)(void))
{
	int i;

	add_step(pts[0], pts[1], 0, NULL);
	for (i = 0; i < n; i++) {
		add_step(pts[2 * i], pts[2 * i + 1], MBPEN, i == n - 1 ? probe : NULL);
	}
	add_step(pts[2 * (n - 1)], pts[2 * (n - 1) + 1], 0, NULL);
	add_step(pts[2 * (n - 1)], pts[2 * (n - 1) + 1], 0, NULL);
}

static void install_driver(int x, int y)
{
	int i;

	memset(&step_drv, 0, sizeof(step_drv));
	step_drv.lib = &step_lib;
	step_drv.channel_count = 2;
	step_drv.does_keys = 1;
	step_drv.pos = drv_pos;
	step_drv.min = drv_min;
	step_drv.max = drv_max;
	step_drv.clipmax = drv_clipmax;
	step_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	drv_pos[0] = x;
	drv_pos[1] = y;
	saved_drv = icb.idriver;
	icb.idriver = &step_drv;
	driver_installed = true;
	step_ix = 0;
	tail_polls = 0;
}

static void remove_driver(void)
{
	int i;

	SDL_SetModState(SDL_KMOD_NONE);
	if (!driver_installed) {
		return;
	}
	icb.idriver = saved_drv;
	for (i = 0; i < 2; i++) {
		icb.p[i] = saved_p[i];
		icb.q[i] = saved_q[i];
	}
	icb.state = icb.hitstate = 0;
	icb.inkey = 0;
	icb.reuse = 0;
	driver_installed = false;
}

/* The steps through the session's menu loop. */
static void run_loop(void)
{
	install_driver(steps[0].x, steps[0].y);
	smode_menu_loop();
	remove_driver();
}

/*----------------------------------------------------------------------------
 * Files
 *--------------------------------------------------------------------------*/

static const char* at(const char* rel)
{
	static char buf[8][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 8;
	snprintf(b, sizeof(buf[0]), "%s/%s", undo_fixture_dir(), rel);
	return b;
}

static int write_file(const char* path, const char* text)
{
	FILE* f = fopen(path, "w");

	if (f == NULL) {
		return -1;
	}
	fputs(text, f);
	return fclose(f) == 0 ? 0 : -1;
}

static int copy_file(const char* from, const char* to)
{
	char buf[8192];
	size_t n;
	int err = 0;
	FILE* in = fopen(from, "rb");
	FILE* out;

	if (in == NULL) {
		return -1;
	}
	out = fopen(to, "wb");
	if (out == NULL) {
		fclose(in);
		return -1;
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

static unsigned char* slurp(const char* path, size_t* size)
{
	FILE* f = fopen(path, "rb");
	unsigned char* data;
	long n;

	*size = 0;
	if (f == NULL) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	data = (unsigned char*)malloc(n > 0 ? (size_t)n : 1);
	if (data != NULL && n > 0 && fread(data, 1, (size_t)n, f) != (size_t)n) {
		free(data);
		data = NULL;
	}
	fclose(f);
	if (data != NULL) {
		*size = (size_t)n;
	}
	return data;
}

/* The cube's height (z) as a fraction of its width: below 1 a box whose
 * side faces' texels are thin on the screen, as a long pillar's are. */
static double cube_z_scale = 1.0;

/* The cube: per face its outward normal, screen-right and screen-up axes
 * (seen from outside, counter-clockwise), and its cell of the texture. */
static int write_cube(const char* path)
{
	static const struct {
		int n[3], r[3], u[3];
		int col, row;
	} faces[6] = {
		{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 0, 0},   /* +X */
		{{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, 1, 0}, /* -X */
		{{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}, 2, 0},  /* +Y */
		{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 3, 0},  /* -Y */
		{{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}, 0, 1},  /* +Z */
		{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}, 1, 1},  /* -Z */
	};

	FILE* f = fopen(path, "w");
	int i, k;

	if (f == NULL) {
		return -1;
	}
	for (i = 0; i < 6; i++) {
		/* corners: (0,0) (1,0) (1,1) (0,1) in right, up */
		static const int ca[4] = {0, 1, 1, 0}, cb[4] = {0, 0, 1, 1};

		for (k = 0; k < 4; k++) {
			double p[3];
			int c;

			for (c = 0; c < 3; c++) {
				p[c] = 0.5 * faces[i].n[c] + (ca[k] - 0.5) * faces[i].r[c] +
					   (cb[k] - 0.5) * faces[i].u[c];
			}
			p[2] *= cube_z_scale;
			fprintf(f, "v %g %g %g\n", p[0], p[1], p[2]);
			/* texel x = u * w, texel y = (1 - v) * h */
			fprintf(f, "vt %.17g %.17g\n", (double)(faces[i].col * CELL + ca[k] * CELL) / TEX_W,
					1.0 - (double)(faces[i].row * CELL + (1 - cb[k]) * CELL) / TEX_H);
		}
	}
	for (i = 0; i < 6; i++) {
		int b = i * 4 + 1;

		fprintf(f, "f %d/%d %d/%d %d/%d\nf %d/%d %d/%d %d/%d\n", b, b, b + 1, b + 1, b + 2, b + 2,
				b, b, b + 2, b + 2, b + 3, b + 3);
	}
	return fclose(f) == 0 ? 0 : -1;
}

/*----------------------------------------------------------------------------
 * The session on the cube
 *--------------------------------------------------------------------------*/

/* mode_menu: 1 and 2 the texel-size brush on and off; 5 the default
 * angles, the whole model framed; 6 limit Normal Cone at 20 degrees, 7
 * limit Off.  mode_click keeps what it was given, and
 * why the pen-down did not paint. */
#define CUBE_SCRIPT                                                          \
	"#pragma poco library \"objpaint.poe\"\n"                                \
	"int loaded = -99, attached = -1, synced = -99;\n"                       \
	"int clicks, cview, cx, cy, cbuttons, cmods, refused = -1;\n"            \
	"void mode_enter(void)\n{\n"                                             \
	"\tModeSetLayout(%d);\n"                                                 \
	"\tModeSetTextureZoom(1, 0, 0);\n"                                       \
	"\tattached = ObjViewAttach();\n"                                        \
	"\tObjSetState(\"%s\");\n"                                               \
	"\tModeSetPaint(1, 1);\n"                                                \
	"}\n"                                                                    \
	"void mode_menu(int id)\n{\n"                                            \
	"\tif (id == 1) ObjSetOption(19, 1.0);\n"                                \
	"\tif (id == 2) ObjSetOption(19, 0.0);\n"                                \
	"\tif (id == 6) {\n"                                                     \
	"\t\tObjSetOption(16, 20.0);\n"                                          \
	"\t\tObjSetOption(15, 4.0);\n"                                           \
	"\t\tModeRedraw(1);\n"                                                   \
	"\t}\n"                                                                  \
	"\tif (id == 7) {\n"                                                     \
	"\t\tObjSetOption(15, 0.0);\n"                                           \
	"\t\tModeRedraw(1);\n"                                                   \
	"\t}\n"                                                                  \
	"\tif (id == 5) {\n"                                                     \
	"\t\tObjSetState(\"az=45 el=22.5\");\n"                                  \
	"\t\tObjFrame(1, 0, -1);\n"                                              \
	"\t\tModeRedraw(1);\n"                                                   \
	"\t}\n"                                                                  \
	"}\n"                                                                    \
	"Boolean mode_click(int view, int x, int y, int buttons, int mods)\n{\n" \
	"\tclicks = clicks + 1;\n"                                               \
	"\tcview = view;\n\tcx = x;\n\tcy = y;\n"                                \
	"\tcbuttons = buttons;\n\tcmods = mods;\n"                               \
	"\trefused = ModePaintRefused();\n"                                      \
	"\treturn 1;\n"                                                          \
	"}\n"                                                                    \
	"void main(void)\n{\n"                                                   \
	"\tloaded = ObjLoad(\"%s\");\n"                                          \
	"\tif (loaded >= 0 && %d)\n"                                             \
	"\t\tloaded = ObjTextureAddBlank(%d, %d);\n"                             \
	"\tif (loaded >= 0 && !%d) {\n"                                          \
	"\t\tSetFrame(1);\n"                                                     \
	"\t\tsynced = ObjTextureSync(1, GetPicScreen());\n"                      \
	"\t\tSetFrame(0);\n"                                                     \
	"\t\tif (synced >= 0)\n"                                                 \
	"\t\t\tsynced = ObjTextureSync(0, GetPicScreen());\n"                    \
	"\t}\n"                                                                  \
	"\tEnterMode(\"cube\", 1);\n"                                            \
	"}\n"

#define CUBE_MU "Pull cube\n{\n\"Cube\",100\n\t{\n\t\"Item\",101\n\t}\n}\n"

typedef void (*Body)(void);

/* The cube's OBJ is a UV sphere instead (write_sphere). */
static bool use_sphere;
static int write_sphere(const char* path);

static Body body_fn;
static PocoActivation* act;
static Errcode body_begin;
static Pentool* saved_ptool;
static bool ptool_saved;
static void* quiet_token;
static bool quiet;

static void set_quiet(bool on)
{
	if (on && !quiet) {
		quiet_token = undo_fixture_errors_to_stderr(true, NULL);
		quiet = true;
	} else if (!on && quiet) {
		undo_fixture_errors_to_stderr(false, quiet_token);
		quiet_token = NULL;
		quiet = false;
	}
}

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	act = activation;
	set_quiet(false);
	body_fn();
	set_quiet(true);
	act = NULL;
	return Success;
}

static int global_int(const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(act, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

/* The camera that puts ppt screen pixels on a texel of the +X face, for a
 * view h pixels high: the face is at depth distance - 0.5, a texel is
 * 1 / CELL across, and the view's half height spans tan(22.5 degrees) of
 * the depth. */
static double cube_distance(int h, int ppt)
{
	return 0.5 + (h / 2.0) / ((double)(ppt * CELL) * tan(22.5 * 3.14159265358979323846 / 180.0));
}

/* The camera's azimuth, degrees; 0 looks square on at the +X face.  And
 * more of the state, the paint options, if not NULL. */
static int cube_az;
static const char* cube_options;

static void cube_state(char* buf, size_t size, int h, int ppt)
{
	snprintf(buf, size, "wire=0 target=0,0,0 dist=%.17g az=%d el=0%s%s", cube_distance(h, ppt),
			 cube_az, cube_options != NULL ? " " : "", cube_options != NULL ? cube_options : "");
}

/* Run the script on the cube, the camera putting ppt pixels on a texel
 * (parts: on parts.obj with its two textures in frames 0 and 1), with the
 * session opening in layout; body runs the session. */
static Errcode run_model_at(Body body, int layout, bool parts, int ppt)
{
	static char script[8192];
	char state[256], obj[1024];
	int h = vb.screen->wndo.height;
	Errcode err;

	body_fn = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	cube_state(state, sizeof(state), h, ppt);
	snprintf(obj, sizeof(obj), "%s", at(parts ? "parts.obj" : "cube.obj"));
	snprintf(script, sizeof(script), CUBE_SCRIPT, layout, state, obj, parts ? 0 : 1, TEX_W, TEX_H,
			 parts ? 0 : 1);
	if (write_file(at("cube.poc"), script) < 0 || write_file(at("cube.mu"), CUBE_MU) < 0 ||
		copy_file(OBJPAINT_POE, at("objpaint.poe")) < 0) {
		return Err_create;
	}
	if (parts) {
		static const char* const fixtures[] = {"parts.obj", "quad.mtl", "a.png", "b.bmp"};
		char from[1024];
		size_t i;

		for (i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++) {
			snprintf(from, sizeof(from), "%s/%s", OBJPAINT_FIXTURE_DIR, fixtures[i]);
			if (copy_file(from, at(fixtures[i])) < 0) {
				return Err_create;
			}
		}
	} else if ((use_sphere ? write_sphere(obj) : write_cube(obj)) < 0) {
		return Err_create;
	}
	set_quiet(true);
	err = qrun_pocofile((char*)at("cube.poc"), false);
	set_quiet(false);
	return err;
}

static Errcode run_model(Body body, int layout, bool parts)
{
	return run_model_at(body, layout, parts, PPT);
}

/*----------------------------------------------------------------------------
 * Tools, the texture and the views
 *--------------------------------------------------------------------------*/

static void use_tool(SHORT id, int ink)
{
	Pentool* pt = id_find_option(ptool_list, id);

	if (!ptool_saved) {
		saved_ptool = vl.ptool;
		ptool_saved = true;
	}
	if (pt != NULL) {
		vl.ptool = pt;
	}
	id_set_curink(ink);
	vs.ccolor = PEN_C;
	vs.fillp = 1;
	vs.use_brush = 0;
	vs.use_grid = 0;
	vs.use_mask = 0;
	vs.make_mask = 0;
	vs.multi = 0;
	vs.cycle_draw = 0;
	vs.render_under = 0;
	vs.zero_clear = 0;
	set_render_clip(NULL);
}

/* The texture (frame 0, the pencel) before the session: texel (x, y) is
 * PATTERN_LO + (5x + 3y) mod 64. */
static Pixel pattern(int x, int y)
{
	return (Pixel)(PATTERN_LO + ((x * 5 + y * 3) & 63));
}

/* ... over a palette of 256 different colours. */
static void draw_texture_pattern(void)
{
	int x, y, i;

	for (i = 0; i < 256; i++) {
		vb.pencel->cmap->ctab[i].r = (UBYTE)i;
		vb.pencel->cmap->ctab[i].g = (UBYTE)((i * 7 + 40) & 0xFF);
		vb.pencel->cmap->ctab[i].b = (UBYTE)((i * 13 + 90) & 0xFF);
	}
	pj_cmap_load(vb.pencel, vb.pencel->cmap);
	for (y = 0; y < vb.pencel->height; y++) {
		for (x = 0; x < vb.pencel->width; x++) {
			pj_put_dot(vb.pencel, pattern(x, y), x, y);
		}
	}
	dirties();
}

typedef struct {
	Pixel px[TEX_W * TEX_H];
} Texture;

static Rcel* real_pencel; /* the pencel while the session is idle */

static void read_texture(Texture* t)
{
	int x, y;

	memset(t, 0, sizeof(*t));
	for (y = 0; y < TEX_H && y < real_pencel->height; y++) {
		for (x = 0; x < TEX_W && x < real_pencel->width; x++) {
			t->px[y * TEX_W + x] = (Pixel)pj_get_dot(real_pencel, x, y);
		}
	}
}

static Pixel tex_at(const Texture* t, int x, int y)
{
	return t->px[y * TEX_W + x];
}

static uint32_t rgb_of(Pixel i)
{
	const Rgb3* c = &real_pencel->cmap->ctab[i];

	return ((uint32_t)c->r << 16) | ((uint32_t)c->g << 8) | (uint32_t)c->b;
}

/* A UV sphere of radius 0.5 about the origin, SPH_SEGS around the Z axis
 * and SPH_RINGS from pole to pole, the texture wrapped once round it:
 * vertex (i, j) is at longitude 2 pi i / SPH_SEGS and colatitude
 * pi j / SPH_RINGS, with UV (i / SPH_SEGS, 1 - j / SPH_RINGS). */
#define SPH_SEGS 24
#define SPH_RINGS 16

static int write_sphere(const char* path)
{
	FILE* f = fopen(path, "w");
	const double pi = 3.14159265358979323846;
	int i, j;

	if (f == NULL) {
		return -1;
	}
	for (j = 0; j <= SPH_RINGS; j++) {
		for (i = 0; i <= SPH_SEGS; i++) {
			double th = 2.0 * pi * i / SPH_SEGS, ph = pi * j / SPH_RINGS;

			fprintf(f, "v %.17g %.17g %.17g\n", 0.5 * sin(ph) * cos(th), 0.5 * sin(ph) * sin(th),
					0.5 * cos(ph));
			fprintf(f, "vt %.17g %.17g\n", (double)i / SPH_SEGS, 1.0 - (double)j / SPH_RINGS);
		}
	}
	for (j = 0; j < SPH_RINGS; j++) {
		for (i = 0; i < SPH_SEGS; i++) {
			int a = j * (SPH_SEGS + 1) + i + 1, b = a + 1, c = a + SPH_SEGS + 1, d = c + 1;

			/* outward: a (top left), c (below), d, b */
			fprintf(f, "f %d/%d %d/%d %d/%d\nf %d/%d %d/%d %d/%d\n", a, a, c, c, d, d, a, a, d, d,
					b, b);
		}
	}
	return fclose(f) == 0 ? 0 : -1;
}

/* Where the module renders the proxy view, in screen coordinates. */
static struct {
	int x, y, w, h;
	int div;
	double ppu; /* screen pixels per unit on the +X face */
} geo;

static void take_geometry(int ppt)
{
	Rectangle r;

	smode_view_rect(SMODE_VIEW_PROXY, &r);
	geo.div = smode_layout() == SMODE_LAYOUT_SPLIT ? SMODE_DIVIDER_COLS : 0;
	geo.x = r.x + geo.div;
	geo.y = r.y;
	geo.w = r.width - geo.div;
	geo.h = r.height;
	geo.ppu = (double)(ppt * CELL);
}

/* The screen point inside texel (tx, ty) of the +X face: a pixel left of
 * and above the texel's centre, so well inside it. */
static void texel_point(int tx, int ty, int* x, int* y)
{
	double yw = (tx + 0.5) / CELL - 0.5, zw = (0.5 - (ty + 0.5) / CELL) * cube_z_scale;
	double sx = geo.x + geo.w / 2.0 + yw * geo.ppu, sy = geo.y + geo.h / 2.0 - zw * geo.ppu;

	*x = (int)floor(sx) - 1;
	*y = (int)floor(sy) - 1;
}

/* The proxy view's picture at screen point x, y. */
static uint32_t proxy_screen_px(int x, int y)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w = smode_view_wndo(SMODE_VIEW_PROXY);

	if (w == NULL || smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return 0xFFFFFFFFu;
	}
	return direct[(size_t)(y - w->behind.y) * w->width + (size_t)(x - w->behind.x)];
}

/* The texture view's picture at texel tx, ty (zoom 1). */
static uint32_t texview_px(int tx, int ty)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w = smode_view_wndo(SMODE_VIEW_TEXTURE);
	Rectangle* box = zoom_box_rect_for_test();

	if (w == NULL || smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) < Success) {
		return 0xFFFFFFFFu;
	}
	return direct[(size_t)(box->y + ty) * w->width + (size_t)(box->x + tx)];
}

static void dump_png(const char* name)
{
	const char* dir = getenv("OBJPAINT_PNG_DIR");
	char path[1024];
	GoldenFrame f;

	if (dir == NULL) {
		return;
	}
	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) == 0) {
		snprintf(path, sizeof(path), "%s/%s.png", dir, name);
		golden_dump_png(&f, path);
		golden_frame_free(&f);
	}
}

/* Texels of t that differ from the pattern, as a count, and how many of
 * them are outside texel rectangle x0 .. x1, y0 .. y1 or not want there
 * (want < 0: anything but the pattern). */
static void count_changes(const Texture* t, int x0, int y0, int x1, int y1, int want, int* changed,
						  int* wrong)
{
	int x, y;

	*changed = *wrong = 0;
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			bool in = x >= x0 && x <= x1 && y >= y0 && y <= y1;
			Pixel v = tex_at(t, x, y);

			if (v != pattern(x, y)) {
				++*changed;
			}
			if (in ? (want >= 0 ? v != (Pixel)want : v == pattern(x, y)) : v != pattern(x, y)) {
				++*wrong;
			}
		}
	}
}

/*----------------------------------------------------------------------------
 * Fixture
 *--------------------------------------------------------------------------*/

static void test_setup(void)
{
	step_count = 0;
	ptool_saved = false;
}

static void test_teardown(void)
{
	remove_driver();
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	id_set_curink(opq_INKID);
	cube_z_scale = 1.0;
	vs.use_brush = 0;
	vs.use_mask = 0;
	vs.cycle_draw = 0;
	po_set_requester_hook(NULL, NULL);
	smode_set_runner(NULL, NULL);
	smode_set_abort_check(NULL, NULL);
	set_quiet(false);
	undo_cleanup();
	undo_fixture_cleanup();
}

static int never_abort(void* data)
{
	(void)data;
	return 0;
}

static int begin_sized(int frames, int w, int h)
{
	if (undo_fixture_init_size(frames, w, h) < Success || undo_init() < Success) {
		return 0;
	}
	undo_clear_all();
	undo_fixture_draw_pattern(7);
	draw_texture_pattern();
	smode_set_abort_check(never_abort, NULL);
	return 1;
}

static int begin_frames(int frames)
{
	return begin_sized(frames, TEX_W, TEX_H);
}

static int begin(void)
{
	return begin_frames(2);
}

/* What a body saw. */
static struct {
	bool open;
	int n[16];
	bool ok[16];
	uint64_t undo[8];
	uint32_t px[16];
	Texture tex[4];
	int probes;
} seen;

/* Open the session; the first drain gives the module the frame. */
static bool open_session(int ppt)
{
	step_count = 0;
	body_begin = smode_begin(act);
	if (body_begin < Success || smode_view_ops() == NULL ||
		smode_view_wndo(SMODE_VIEW_PROXY) == NULL) {
		return false;
	}
	smode_drain();
	real_pencel = vb.pencel;
	take_geometry(ppt);
	seen.open = true;
	return true;
}

/*----------------------------------------------------------------------------
 * A Draw stroke on the cube's face
 *--------------------------------------------------------------------------*/

#define ROW 5

static void body_draw(void)
{
	int pts[2 * 10], i;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	seen.undo[0] = undo_stack_count();
	/* along texel row ROW, texel 3 to texel 12 */
	for (i = 0; i < 10; i++) {
		texel_point(3 + i, ROW, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 10, NULL);
	run_loop();
	seen.undo[1] = undo_stack_count();
	read_texture(&seen.tex[0]);
	seen.n[0] = global_int("clicks");
	smode_end();
}

MU_TEST(draw_stroke_on_a_cube_face_changes_the_expected_texels)
{
	int changed, wrong;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_model(body_draw, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(0, seen.n[0]); /* it painted: no mode_click */
	count_changes(&seen.tex[0], 3, ROW, 12, ROW, PEN_C, &changed, &wrong);
	mu_assert_int_eq(10, changed);
	mu_assert_int_eq(0, wrong);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
}

/*----------------------------------------------------------------------------
 * Thin texels: a face whose texels are many times wider than tall on the
 * screen (a long box seen side on)
 *--------------------------------------------------------------------------*/

/* Unpainted texels of the +X face (want: the pen colour) with 3 or 4
 * painted neighbours inside the face: holes in a stroke.  *painted: how
 * many are painted. */
static int face_holes(const Texture* t, int want, int* painted)
{
	int x, y, holes = 0;

	*painted = 0;
	for (y = 0; y < CELL; y++) {
		for (x = 0; x < CELL; x++) {
			int n = 0;

			if (tex_at(t, x, y) == (Pixel)want) {
				++*painted;
				continue;
			}
			n += x > 0 && tex_at(t, x - 1, y) == (Pixel)want;
			n += x < CELL - 1 && tex_at(t, x + 1, y) == (Pixel)want;
			n += y > 0 && tex_at(t, x, y - 1) == (Pixel)want;
			n += y < CELL - 1 && tex_at(t, x, y + 1) == (Pixel)want;
			holes += n >= 3;
		}
	}
	return holes;
}

/* A thick stroke along the middle of the face, from texel 2 to 13. */
static void stroke_along_the_face(int brush)
{
	int pts[2 * 12], i;

	vs.use_brush = 1;
	set_brush_size(brush);
	for (i = 0; i < 12; i++) {
		texel_point(2 + i, CELL / 2, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 12, NULL);
}

static void body_thin_texels(void)
{
	if (!open_session(PPT_FAR)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	stroke_along_the_face(3);
	run_loop();
	read_texture(&seen.tex[0]);
	smode_end();
}

/* Where a pixel covers more than a texel along one of its midlines (the
 * texels thin on the screen), the bake paints every texel the midline
 * crosses, so a stroke has no holes and no fringe of single rows. */
MU_TEST(a_stroke_over_thin_texels_paints_every_texel_it_covers)
{
	int painted;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	cube_z_scale = 1.0 / 8.0; /* 3 pixels across a texel, 3/8 of one down */
	run_model_at(body_thin_texels, SMODE_LAYOUT_PROXY, false, PPT_FAR);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(0, face_holes(&seen.tex[0], PEN_C, &painted));
	mu_check(painted >= 10 * 6); /* the stroke covers rows, not a line */
}

/* Stripes on the +X face: even rows the pen colour, odd rows another. */
static void stripe_the_face(void)
{
	int x, y;

	for (y = 0; y < CELL; y++) {
		for (x = 0; x < CELL; x++) {
			pj_put_dot(vb.pencel, (y & 1) == 0 ? PEN_C : PEN_C - 7, x, y);
		}
	}
}

/* Painting the pen colour over pixels that already show it still paints
 * the texels under them that do not: the bake takes the pixels the tool
 * wrote, not only those whose colour changed.  On thin texels most pixels
 * here show an even (pen-coloured) row and hide an odd one. */
MU_TEST(repainting_the_colour_a_pixel_shows_still_paints_the_texels_it_hides)
{
	int x, y, odd_left = 0;

	mu_check(begin());
	stripe_the_face();
	memset(&seen, 0, sizeof(seen));
	cube_z_scale = 1.0 / 8.0;
	run_model_at(body_thin_texels, SMODE_LAYOUT_PROXY, false, PPT_FAR);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	/* every odd row well inside the stroke took the pen colour (the face
	 * as a whole has stripes, so its holes are not counted) */
	for (y = 1; y < CELL - 1; y += 2) {
		for (x = 3; x < 13; x++) {
			if (tex_at(&seen.tex[0], x, y) != PEN_C && y > 4 && y < CELL - 5) {
				odd_left++;
			}
		}
	}
	mu_assert_int_eq(0, odd_left);
}

/*----------------------------------------------------------------------------
 * Undo and redo of a 3D stroke, in the split layout
 *--------------------------------------------------------------------------*/

static int undo_px, undo_py; /* a painted pixel of the proxy view */

static void snap_views(int k)
{
	read_texture(&seen.tex[k]);
	seen.undo[k] = undo_stack_count();
	seen.px[2 * k] = proxy_screen_px(undo_px, undo_py);
	seen.px[2 * k + 1] = texview_px(7, ROW);
}

static void probe_painted(void)
{
	snap_views(1);
}

static void probe_undone(void)
{
	snap_views(2);
}

static void probe_redone(void)
{
	snap_views(3);
}

static void body_undo(void)
{
	int pts[2 * 10], i, x, y;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	for (i = 0; i < 10; i++) {
		texel_point(3 + i, ROW, &pts[2 * i], &pts[2 * i + 1]);
	}
	texel_point(7, ROW, &undo_px, &undo_py);
	snap_views(0);
	add_drag(pts, 10, NULL);
	x = pts[18];
	y = pts[19];
	add_step(x, y, 0, probe_painted);
	add_key(x, y, '\b', SDL_KMOD_NONE); /* Undo */
	add_step(x, y, 0, probe_undone);
	add_key(x, y, 'R', SDL_KMOD_LSHIFT); /* Shift+R: Redo */
	add_step(x, y, 0, probe_redone);
	run_loop();
	smode_end();
}

MU_TEST(one_3d_stroke_is_one_undo_step_and_undo_restores_texels_and_views)
{
	VFUNC saved_undoit = vl.undoit;
	int changed, wrong;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	/* the Home screen's undo, as main() installs it */
	vl.undoit = stack_undo;
	run_model(body_undo, SMODE_LAYOUT_SPLIT, false);
	vl.undoit = saved_undoit;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	/* painted: one step, both views show the pen colour */
	count_changes(&seen.tex[1], 3, ROW, 12, ROW, PEN_C, &changed, &wrong);
	mu_assert_int_eq(10, changed);
	mu_assert_int_eq(0, wrong);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	mu_check(seen.px[0] == rgb_of(pattern(7, ROW)));
	mu_check(seen.px[1] == rgb_of(pattern(7, ROW)));
	mu_check(seen.px[2] == rgb_of(PEN_C));
	mu_check(seen.px[3] == rgb_of(PEN_C));
	/* undone: the texture as it was, and both views show it */
	count_changes(&seen.tex[2], 0, 0, -1, -1, -1, &changed, &wrong);
	mu_assert_int_eq(0, changed);
	mu_check(seen.px[4] == rgb_of(pattern(7, ROW)));
	mu_check(seen.px[5] == rgb_of(pattern(7, ROW)));
	/* redone */
	count_changes(&seen.tex[3], 3, ROW, 12, ROW, PEN_C, &changed, &wrong);
	mu_assert_int_eq(10, changed);
	mu_assert_int_eq(0, wrong);
	mu_check(seen.px[6] == rgb_of(PEN_C));
	mu_check(seen.px[7] == rgb_of(PEN_C));
}

/*----------------------------------------------------------------------------
 * The views' refs follow their windows
 *--------------------------------------------------------------------------*/

/* Does view's ref hold its window's indices? */
static bool ref_matches(int view)
{
	Wndo* w = smode_view_wndo(view);
	uint32_t* direct;
	UBYTE* ref;
	UBYTE* row;
	bool same = true;
	int y;

	if (w == NULL || smode_view_buffers(view, &direct, &ref) < Success ||
		(row = malloc((size_t)w->width)) == NULL) {
		return false;
	}
	for (y = 0; y < w->height && same; y++) {
		pj_get_hseg(w, row, 0, (Coor)y, w->width);
		same = memcmp(row, ref + (size_t)y * w->width, (size_t)w->width) == 0;
	}
	free(row);
	return same;
}

/* ModeRedraw of both views, then whether both refs match: ok[k]. */
static void redraw_and_match(int k)
{
	smode_redraw(SMODE_VIEW_PROXY);
	smode_redraw(SMODE_VIEW_TEXTURE);
	seen.ok[k] = ref_matches(SMODE_VIEW_PROXY) && ref_matches(SMODE_VIEW_TEXTURE);
}

static void probe_ref_painted(void)
{
	redraw_and_match(0);
	read_texture(&seen.tex[0]);
}

static void probe_ref_undone(void)
{
	redraw_and_match(1);
	read_texture(&seen.tex[1]);
}

static void body_ref_sync(void)
{
	int pts[2 * 10], i, x, y;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	for (i = 0; i < 10; i++) {
		texel_point(3 + i, ROW, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 10, NULL);
	x = pts[18];
	y = pts[19];
	add_step(x, y, 0, probe_ref_painted);
	add_key(x, y, '\b', SDL_KMOD_NONE); /* Undo */
	add_step(x, y, 0, probe_ref_undone);
	run_loop();
	/* the next frame, its texture the views' */
	next_frame(NULL);
	smode_drain();
	seen.n[0] = vs.frame_ix;
	redraw_and_match(2);
	smode_end();
}

MU_TEST(ref_still_matches_the_window_after_stroke_undo_and_frame_change)
{
	VFUNC saved_undoit = vl.undoit;
	int changed, wrong;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	vl.undoit = stack_undo;
	run_model(body_ref_sync, SMODE_LAYOUT_SPLIT, false);
	vl.undoit = saved_undoit;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	/* it painted, then undid */
	count_changes(&seen.tex[0], 3, ROW, 12, ROW, PEN_C, &changed, &wrong);
	mu_assert_int_eq(10, changed);
	count_changes(&seen.tex[1], 0, 0, -1, -1, -1, &changed, &wrong);
	mu_assert_int_eq(0, changed);
	mu_assert_int_eq(1, seen.n[0]);
	mu_check(seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_check(seen.ok[2]);
}

/*----------------------------------------------------------------------------
 * Box and Line
 *--------------------------------------------------------------------------*/

static void probe_line_tool(void)
{
	use_tool(LINE_PTOOL, opq_INKID);
	vs.ccolor = PEN_C2;
	seen.undo[1] = undo_stack_count();
}

static void body_box_line(void)
{
	int x0, y0, x1, y1;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(BOX_PTOOL, opq_INKID);
	seen.undo[0] = undo_stack_count();
	/* Box: two clicks, texels (2, 2) to (6, 5) */
	texel_point(2, 2, &x0, &y0);
	texel_point(6, 5, &x1, &y1);
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, NULL);
	add_click(x1, y1);
	add_step(x1, y1, 0, probe_line_tool);
	/* Line: two clicks, texels (8, 9) to (13, 9) */
	texel_point(8, 9, &x0, &y0);
	texel_point(13, 9, &x1, &y1);
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, NULL);
	add_click(x1, y1);
	add_step(x1, y1, 0, NULL);
	run_loop();
	seen.undo[2] = undo_stack_count();
	read_texture(&seen.tex[0]);
	dump_png("objpaint_paint_box");
	smode_end();
}

MU_TEST(box_fill_and_line_tools_bake_through_the_3d_view)
{
	int x, y, wrong = 0, changed = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_model(body_box_line, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			Pixel v = tex_at(&seen.tex[0], x, y);
			Pixel want = pattern(x, y);

			if (x >= 2 && x <= 6 && y >= 2 && y <= 5) {
				want = PEN_C;
			} else if (y == 9 && x >= 8 && x <= 13) {
				want = PEN_C2;
			}
			changed += v != pattern(x, y);
			wrong += v != want;
		}
	}
	mu_assert_int_eq(5 * 4 + 6, changed);
	mu_assert_int_eq(0, wrong);
	/* one step each */
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	mu_assert_int_eq((int)seen.undo[0] + 2, (int)seen.undo[2]);
}

/*----------------------------------------------------------------------------
 * Glass: reads the index image, fits the result to the palette
 *--------------------------------------------------------------------------*/

#define GLASS_X0 1
#define GLASS_Y0 3
#define GLASS_X1 14
#define GLASS_Y1 12

static void body_glass_box(void)
{
	int x0, y0, x1, y1;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(BOX_PTOOL, tsp_INKID);
	texel_point(GLASS_X0, GLASS_Y0, &x0, &y0);
	texel_point(GLASS_X1, GLASS_Y1, &x1, &y1);
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, NULL);
	add_click(x1, y1);
	add_step(x1, y1, 0, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	smode_end();
}

/* What Glass at the current settings makes of index old on the real
 * pencel, through the ink's own dot function. */
static Pixel glass_of(Pixel old)
{
	Pixel keep = (Pixel)pj_get_dot(undof, 0, 0), c;

	pj_put_dot(undof, old, 0, 0);
	make_render_cashes();
	c = (*vl.ink->dot)(vl.ink, 0, 0);
	free_render_cashes();
	pj_put_dot(undof, keep, 0, 0);
	return c;
}

MU_TEST(glass_ink_in_3d_reads_the_index_image_and_bakes_fitted_colours)
{
	Pixel fitted[256];
	int x, y, i, wrong = 0, changed = 0, outside = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_model(body_glass_box, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	use_tool(BOX_PTOOL, tsp_INKID);
	for (i = 0; i < 256; i++) {
		fitted[i] = glass_of((Pixel)i);
	}
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			Pixel v = tex_at(&seen.tex[0], x, y);

			if (x >= GLASS_X0 && x <= GLASS_X1 && y >= GLASS_Y0 && y <= GLASS_Y1) {
				wrong += v != fitted[pattern(x, y)];
				changed += v != pattern(x, y);
			} else {
				outside += v != pattern(x, y);
			}
		}
	}
	mu_assert_int_eq(0, wrong);
	mu_assert_int_eq(0, outside);
	/* the glass changed most of them: it read each texel, not one value */
	mu_check(changed > (GLASS_X1 - GLASS_X0 + 1) * (GLASS_Y1 - GLASS_Y0 + 1) / 2);
}

/*----------------------------------------------------------------------------
 * Smear at the silhouette
 *--------------------------------------------------------------------------*/

static void body_smear(void)
{
	int pts[2 * 40], n = 0, i, x0, y0, edge;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, smea_INKID);
	vs.use_brush = 1;
	set_brush_size(1);
	/* from texel 12 of row 7 right, a pixel at a time, to 3 pixels past
	 * the face's right edge, and back, down a row each way */
	texel_point(12, 7, &x0, &y0);
	edge = (int)floor(geo.x + geo.w / 2.0 + 0.5 * geo.ppu);
	for (i = x0; i <= edge + 3 && n < 20; i++, n++) {
		pts[2 * n] = i;
		pts[2 * n + 1] = y0;
	}
	for (i = edge + 3; i >= x0 && n < 40; i--, n++) {
		pts[2 * n] = i;
		pts[2 * n + 1] = y0 + 1;
	}
	add_drag(pts, n, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	smode_end();
}

MU_TEST(smear_at_a_silhouette_never_pulls_in_the_gradient)
{
	bool on_face[256];
	int x, y, changed = 0, foreign = 0, off_face = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	memset(on_face, 0, sizeof(on_face));
	for (y = 0; y < CELL; y++) {
		for (x = 0; x < CELL; x++) {
			on_face[pattern(x, y)] = true;
		}
	}
	run_model(body_smear, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			Pixel v = tex_at(&seen.tex[0], x, y);

			if (v == pattern(x, y)) {
				continue;
			}
			++changed;
			if (x >= CELL || y >= CELL) {
				++off_face;
			}
			/* only what the face showed: never the fill or a gradient
			 * colour from beyond its edge */
			if (!on_face[v]) {
				++foreign;
			}
		}
	}
	mu_check(changed > 0);
	mu_assert_int_eq(0, off_face);
	mu_assert_int_eq(0, foreign);
}

/*----------------------------------------------------------------------------
 * Tile: proven safe (n-02-05), so allowed
 *--------------------------------------------------------------------------*/

static bool cel_value[256];

static void body_tile(void)
{
	Rectangle r = {40, 30, 10, 7};
	int x0, y0, x1, y1, x, y;

	if (!open_session(PPT)) {
		return;
	}
	/* a cel of the texture's unused corner, values 100 .. 139 */
	for (y = r.y; y < r.y + r.height; y++) {
		for (x = r.x; x < r.x + r.width; x++) {
			Pixel c = (Pixel)(100 + ((x * 5) ^ (y * 3)) % 40);

			pj_put_dot(vb.pencel, c, x, y);
			cel_value[c] = true;
		}
	}
	seen.n[1] = cel_get_rect(&r);
	read_texture(&seen.tex[1]);
	use_tool(BOX_PTOOL, celt_INKID);
	/* the whole face and beyond: view coordinates past the cel and past
	 * the pencel's size */
	texel_point(0, 0, &x0, &y0);
	texel_point(15, 15, &x1, &y1);
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1 + 30, y1 + 30, 0, NULL);
	add_click(x1 + 30, y1 + 30);
	add_step(x1, y1, 0, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	seen.n[0] = global_int("clicks");
	free_the_cel();
	smode_end();
}

MU_TEST(tile_ink_in_3d_is_refused_or_proven_safe)
{
	int x, y, face = 0, not_cel = 0, outside = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	memset(cel_value, 0, sizeof(cel_value));
	run_model(body_tile, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(Success, seen.n[1]);
	mu_assert_int_eq(0, seen.n[0]); /* allowed: it painted */
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			Pixel v = tex_at(&seen.tex[0], x, y);

			if (x < CELL && y < CELL) {
				face += v != pattern(x, y);
				not_cel += !cel_value[v];
			} else {
				outside += v != tex_at(&seen.tex[1], x, y);
			}
		}
	}
	/* every texel of the face took the cel's tiles; nothing else moved */
	mu_assert_int_eq(0, not_cel);
	mu_check(face > CELL * CELL / 2);
	mu_assert_int_eq(0, outside);
}

/*----------------------------------------------------------------------------
 * Colour pick
 *--------------------------------------------------------------------------*/

static void show_nothing(Pixel c)
{
	(void)c;
}

static void body_pick(void)
{
	int x, y, i;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	/* the pick reads what pen-down points at */
	for (i = 0; i < 3; i++) {
		static const int tx[3] = {7, 2, 13}, ty[3] = {4, 11, 0};

		texel_point(tx[i], ty[i], &x, &y);
		step_count = 0;
		add_step(x, y, 0, NULL);
		add_step(x, y, 0, NULL);
		add_step(x, y, MBPEN, NULL);
		add_step(x, y, 0, NULL);
		install_driver(x, y);
		vs.ccolor = PEN_C;
		seen.n[i] = get_a_end(show_nothing);
		remove_driver();
	}
	/* the background: no texel, the colour stays */
	x = geo.x + 2;
	y = geo.y + 2;
	step_count = 0;
	add_step(x, y, 0, NULL);
	add_step(x, y, MBPEN, NULL);
	add_step(x, y, 0, NULL);
	install_driver(x, y);
	vs.ccolor = PEN_C;
	seen.n[3] = get_a_end(show_nothing);
	remove_driver();
	smode_end();
}

MU_TEST(colour_pick_over_the_3d_view_returns_the_texel_index)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_model(body_pick, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq((int)pattern(7, 4), seen.n[0]);
	mu_assert_int_eq((int)pattern(2, 11), seen.n[1]);
	mu_assert_int_eq((int)pattern(13, 0), seen.n[2]);
	mu_assert_int_eq(PEN_C, seen.n[3]);
}

/*----------------------------------------------------------------------------
 * Texel-size brush
 *--------------------------------------------------------------------------*/

static int brush_in_stroke;

static void probe_brush(void)
{
	brush_in_stroke = get_brush_size();
}

/* Texels painted with the pen colour. */
static int pen_texels(const Texture* t)
{
	int i, n = 0;

	for (i = 0; i < TEX_W * TEX_H; i++) {
		n += t->px[i] == PEN_C;
	}
	return n;
}

static int dab_ppt;

/* With Texel-Size Brush on, a dab of a brush 2 pixels across (size 1) on
 * the top left corner of texel (7, 7), the camera putting dab_ppt pixels
 * on a texel. */
static void body_dab(void)
{
	int x, y, pts[4];

	if (!open_session(dab_ppt)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	vs.use_brush = 1;
	set_brush_type(CIRCLE_BRUSH);
	set_brush_size(1);
	seen.n[0] = get_brush_size();
	smode_dispatch_menu(1); /* Texel-Size Brush on */
	smode_drain();
	brush_in_stroke = -1;
	x = (int)floor(geo.x + geo.w / 2.0 + (7.0 / CELL - 0.5) * geo.ppu + 0.5);
	y = (int)floor(geo.y + geo.h / 2.0 - (0.5 - 7.0 / CELL) * geo.ppu + 0.5);
	pts[0] = pts[2] = x;
	pts[1] = pts[3] = y;
	add_drag(pts, 2, probe_brush);
	add_step(x, y, 0, NULL);
	run_loop();
	seen.n[1] = brush_in_stroke;
	seen.n[2] = get_brush_size();
	read_texture(&seen.tex[0]);
	smode_end();
}

MU_TEST(texel_size_brush_scales_with_distance_and_is_restored_after_the_stroke)
{
	int near_n, far_n, near_size, far_size;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	dab_ppt = PPT;
	run_model_at(body_dab, SMODE_LAYOUT_PROXY, false, PPT);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(1, seen.n[0]);
	near_size = seen.n[1];
	mu_assert_int_eq(1, seen.n[2]); /* the user's size after the stroke */
	near_n = pen_texels(&seen.tex[0]);
	vs.use_brush = 0;
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	dab_ppt = PPT_FAR;
	run_model_at(body_dab, SMODE_LAYOUT_PROXY, false, PPT_FAR);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	far_size = seen.n[1];
	mu_assert_int_eq(1, seen.n[2]);
	far_n = pen_texels(&seen.tex[0]);
	/* 2 texels across: 12 pixels near (size 11), 6 far (size 5) */
	mu_assert_int_eq(2 * PPT - 1, near_size);
	mu_assert_int_eq(2 * PPT_FAR - 1, far_size);
	/* the same texels at either distance: a disk 2 texels across on the
	 * corner of 4 */
	mu_assert_int_eq(4, near_n);
	mu_assert_int_eq(4, far_n);
}

/*----------------------------------------------------------------------------
 * The user's mask, in texture space
 *--------------------------------------------------------------------------*/

static Bitmap* saved_mask;
static Bitmap* user_mask;

static bool masked(int x, int y)
{
	return ((x + y) & 1) != 0 && y < 8;
}

static void body_mask(void)
{
	int x0, y0, x1, y1, x, y;

	if (!open_session(PPT)) {
		return;
	}
	saved_mask = mask_rast;
	if (alloc_mask(&user_mask, TEX_W, TEX_H) < Success) {
		return;
	}
	pj_clear_rast(user_mask);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			if (masked(x, y)) {
				pj_put_dot(user_mask, 1, x, y);
			}
		}
	}
	mask_rast = user_mask;
	use_tool(BOX_PTOOL, opq_INKID);
	vs.use_mask = 1;
	texel_point(2, 2, &x0, &y0);
	texel_point(12, 12, &x1, &y1);
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, NULL);
	add_click(x1, y1);
	add_step(x1, y1, 0, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	vs.use_mask = 0;
	mask_rast = saved_mask;
	free_mask(user_mask);
	user_mask = NULL;
	smode_end();
}

MU_TEST(user_texture_mask_blocks_baked_texels)
{
	int x, y, painted = 0, kept = 0, wrong = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_model(body_mask, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			Pixel v = tex_at(&seen.tex[0], x, y);
			bool in = x >= 2 && x <= 12 && y >= 2 && y <= 12;

			if (in && masked(x, y)) {
				kept += v == pattern(x, y);
				wrong += v != pattern(x, y);
			} else if (in) {
				painted += v == PEN_C;
				wrong += v != PEN_C;
			} else {
				wrong += v != pattern(x, y);
			}
		}
	}
	mu_assert_int_eq(0, wrong);
	mu_check(kept > 10);
	mu_check(painted > 50);
}

/*----------------------------------------------------------------------------
 * The brush ring on a curved surface
 *--------------------------------------------------------------------------*/

#define SPH_RING_CAP 1100

static int ring_off[2 * SPH_RING_CAP], ring_cone[2 * SPH_RING_CAP];
static int sph_off_box[4], sph_cone_box[4];

/* The ring at screen point (x, y) into xy; its count. */
static int ring_at(int x, int y, int* xy)
{
	icb.sx = (SHORT)x;
	icb.sy = (SHORT)y;
	icb.state = 0;
	smode_views_track_ring();
	return smode_view_ring(xy, SPH_RING_CAP);
}

/* The points of ring xy (n) that are on the model, by the module's index
 * pick, and the box they span. */
static int ring_on_model(const int* xy, int n, int box[4])
{
	const AniModeViewOps* ops = smode_view_ops();
	Wndo* w = smode_view_wndo(SMODE_VIEW_PROXY);
	int i, on = 0;

	box[0] = box[1] = 1 << 20;
	box[2] = box[3] = -(1 << 20);
	for (i = 0; i < n && w != NULL; i++) {
		int mx = xy[2 * i] - geo.div, my = xy[2 * i + 1];

		on += ops->pick_index(NULL, SMODE_VIEW_PROXY, mx, my) >= 0;
		box[0] = xy[2 * i] < box[0] ? xy[2 * i] : box[0];
		box[1] = xy[2 * i + 1] < box[1] ? xy[2 * i + 1] : box[1];
		box[2] = xy[2 * i] > box[2] ? xy[2 * i] : box[2];
		box[3] = xy[2 * i + 1] > box[3] ? xy[2 * i + 1] : box[3];
	}
	return on;
}

static void body_sphere_ring(void)
{
	int x, y;

	if (!open_session(PPT)) {
		return;
	}
	vs.use_brush = 1;
	set_brush_type(CIRCLE_BRUSH);
	set_brush_size(23);
	/* right of the middle, near the silhouette: the sphere's radius is
	 * half a unit */
	x = geo.x + geo.w / 2 + (int)(0.30 * geo.ppu);
	y = geo.y + geo.h / 2 - (int)(0.10 * geo.ppu);
	seen.n[0] = ring_at(x, y, ring_off);
	dump_png("objpaint_ring_sphere_off");
	smode_dispatch_menu(6);
	smode_drain();
	seen.n[1] = ring_at(x, y, ring_cone);
	dump_png("objpaint_ring_sphere_cone");
	smode_dispatch_menu(7);
	smode_drain();
	seen.n[2] = ring_at(x, y, NULL);
	seen.n[3] = ring_on_model(ring_off, seen.n[0], sph_off_box);
	seen.n[4] = ring_on_model(ring_cone, seen.n[1], sph_cone_box);
	set_brush_size(0);
	smode_end();
}

/* Not a check of the picture (the phase verifier looks at the PNGs): both
 * rings are on the model, stop short of the silhouette, and the cone's is
 * inside the unlimited one. */
MU_TEST(ring_on_a_sphere_near_the_silhouette_with_limit_off_and_normal_cone)
{
	const int* off_box = sph_off_box;
	const int* cone_box = sph_cone_box;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	use_sphere = true;
	run_model(body_sphere_ring, SMODE_LAYOUT_PROXY, false);
	use_sphere = false;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_check(seen.n[0] > 8 && seen.n[0] <= SPH_RING_CAP);
	mu_check(seen.n[1] > 8 && seen.n[1] <= SPH_RING_CAP);
	mu_assert_int_eq(seen.n[0], seen.n[2]);
	mu_assert_int_eq(seen.n[0], seen.n[3]);
	mu_assert_int_eq(seen.n[1], seen.n[4]);
	mu_check(cone_box[0] >= off_box[0] && cone_box[1] >= off_box[1] && cone_box[2] <= off_box[2] &&
			 cone_box[3] <= off_box[3]);
	mu_check(cone_box[2] - cone_box[0] < off_box[2] - off_box[0] ||
			 cone_box[3] - cone_box[1] < off_box[3] - off_box[1]);
}

/*----------------------------------------------------------------------------
 * A surface of another texture
 *--------------------------------------------------------------------------*/

/* A pixel of the 3D view, rows from the middle out and each from the
 * right, that shows the model (the module's index pick answers there) with
 * the active texture (the brush ring is not empty there) or, active false,
 * another texture (no ring); false if there is none. */
static bool model_point(bool active, int* x, int* y)
{
	const AniModeViewOps* ops = smode_view_ops();
	int k, mx, my;

	for (k = 0; k < 2 * geo.h; k++) {
		my = geo.h / 2 + ((k & 1) ? -(k + 1) / 2 : k / 2);
		if (my < 0 || my >= geo.h) {
			continue;
		}
		for (mx = geo.w - 1; mx >= 0; mx--) {
			if (ops->pick_index(NULL, SMODE_VIEW_PROXY, mx, my) < 0) {
				continue;
			}
			icb.sx = (SHORT)(geo.x + mx);
			icb.sy = (SHORT)(geo.y + my);
			icb.state = 0;
			smode_views_track_ring();
			if ((smode_view_ring(NULL, 0) > 0) == active) {
				*x = geo.x + mx;
				*y = geo.y + my;
				return true;
			}
		}
	}
	*x = *y = -1;
	return false;
}

static void body_other(void)
{
	Texture before;
	int x, y;

	if (!open_session(PPT)) {
		return;
	}
	seen.n[5] = global_int("synced");
	use_tool(DRAW_PTOOL, opq_INKID);
	read_texture(&before);
	/* parts.obj framed: one part shows frame 0's texture, the other
	 * frame 1's */
	smode_dispatch_menu(5);
	smode_drain();
	seen.n[7] = model_point(true, &x, &y);
	model_point(false, &x, &y);
	seen.n[6] = x;
	add_click(x, y);
	add_step(x, y, 0, NULL);
	run_loop();
	seen.n[0] = global_int("clicks");
	seen.n[1] = global_int("cview");
	seen.n[2] = global_int("refused");
	seen.n[3] = global_int("cx");
	read_texture(&seen.tex[0]);
	seen.n[4] = memcmp(&before, &seen.tex[0], sizeof(before)) == 0;
	smode_end();
}

MU_TEST(stroke_on_another_material_is_refused_and_reaches_mode_click)
{
	mu_check(begin_sized(2, 32, 24));
	memset(&seen, 0, sizeof(seen));
	run_model(body_other, SMODE_LAYOUT_PROXY, true);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_check(seen.n[5] >= 0);
	mu_check(seen.n[6] >= 0);
	mu_check(seen.n[7]); /* the active texture shows too */
	mu_assert_int_eq(1, seen.n[0]);
	mu_assert_int_eq(SMODE_VIEW_PROXY, seen.n[1]);
	mu_assert_int_eq(SMODE_REFUSED_SURFACE, seen.n[2]);
	mu_assert_int_eq(seen.n[6] - geo.x, seen.n[3]);
	mu_assert_int_eq(1, seen.n[4]); /* nothing painted */
}

/*----------------------------------------------------------------------------
 * The split layout: the texture view at each flush
 *--------------------------------------------------------------------------*/

#define ROW_A 3
#define ROW_B 10

static void snap_texview(int k)
{
	seen.px[2 * k] = texview_px(8, ROW_A);
	seen.px[2 * k + 1] = texview_px(8, ROW_B);
	seen.probes++;
}

static void probe_in_a(void)
{
	snap_texview(0);
}

static void probe_in_b(void)
{
	snap_texview(1);
}

static void probe_after_tool(void)
{
	snap_texview(2);
	read_texture(&seen.tex[0]);
	dump_png("objpaint_paint_split");
}

static void body_split(void)
{
	int pts[2 * 8], i, x, y;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	/* two strokes of one Draw: row ROW_A, then row ROW_B */
	for (i = 0; i < 8; i++) {
		texel_point(4 + i, ROW_A, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 8, probe_in_a);
	for (i = 0; i < 8; i++) {
		texel_point(4 + i, ROW_B, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 8, probe_in_b);
	x = pts[14];
	y = pts[15];
	add_key(x, y, END_KEY, SDL_KMOD_NONE); /* ends the tool */
	add_step(x, y, 0, probe_after_tool);
	run_loop();
	smode_end();
}

MU_TEST(split_layout_texture_view_updates_at_each_flush)
{
	uint32_t old_a, old_b, pen = 0;
	int changed, wrong, x, y;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_model(body_split, SMODE_LAYOUT_SPLIT, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(3, seen.probes);
	old_a = rgb_of(pattern(8, ROW_A));
	old_b = rgb_of(pattern(8, ROW_B));
	pen = rgb_of(PEN_C);
	mu_check(old_a != pen && old_b != pen);
	/* in stroke A: not yet */
	mu_check(seen.px[0] == old_a);
	mu_check(seen.px[1] == old_b);
	/* in stroke B: A was flushed at its pen-down, B not yet */
	mu_check(seen.px[2] == pen);
	mu_check(seen.px[3] == old_b);
	/* after the tool: both */
	mu_check(seen.px[4] == pen);
	mu_check(seen.px[5] == pen);
	changed = wrong = 0;
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			bool in = (y == ROW_A || y == ROW_B) && x >= 4 && x <= 11;
			Pixel v = tex_at(&seen.tex[0], x, y);

			changed += v != pattern(x, y);
			wrong += in ? v != PEN_C : v != pattern(x, y);
		}
	}
	mu_assert_int_eq(16, changed);
	mu_assert_int_eq(0, wrong);
}

/*----------------------------------------------------------------------------
 * The grid snaps in screen space; cycle draw cycles
 *--------------------------------------------------------------------------*/

#define GRID_PX 12 /* the grid's spacing in the view, about */

static int grid_g;         /* the view's grid spacing, as the swap scales it */
static int grid_in_stroke; /* vl.grid.width inside the stroke */
static int grid_corner[4]; /* the box's corners, window coordinates, unsnapped */

static void probe_grid(void)
{
	grid_in_stroke = vl.grid.width;
}

static void probe_cycle_tool(void)
{
	use_tool(DRAW_PTOOL, opq_INKID);
	vs.cycle_draw = 1;
	vs.cdraw_ix = 0;
}

static void body_grid_cycle(void)
{
	Wndo* w;
	int x0, y0, x1, y1;

	if (!open_session(PPT)) {
		return;
	}
	w = smode_view_wndo(SMODE_VIEW_PROXY);
	use_tool(BOX_PTOOL, opq_INKID);
	vs.use_grid = 1;
	vs.gridx = vs.gridy = 0;
	vs.gridw = scale_vscoor(GRID_PX, w->width);
	vs.gridh = scale_vscoor(GRID_PX, w->height);
	grid_g = uscale_vscoor(vs.gridw, w->width);
	seen.n[2] = uscale_vscoor(vs.gridh, w->height);
	seen.n[3] = vl.grid.width; /* the pencel's, idle */
	/* a Box between points off the grid */
	texel_point(2, 2, &x0, &y0);
	texel_point(11, 9, &x1, &y1);
	x0 += 2;
	y0 += 2;
	x1 -= 2;
	y1 -= 2;
	grid_corner[0] = x0 - w->behind.x;
	grid_corner[1] = y0 - w->behind.y;
	grid_corner[2] = x1 - w->behind.x;
	grid_corner[3] = y1 - w->behind.y;
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, probe_grid);
	add_click(x1, y1);
	add_step(x1, y1, 0, NULL);
	run_loop();
	vs.use_grid = 0;
	read_texture(&seen.tex[0]);
	seen.n[4] = vl.grid.width;
	smode_end();
}

static void body_cycle(void)
{
	int pts[2 * 10], i;

	if (!open_session(PPT)) {
		return;
	}
	probe_cycle_tool();
	for (i = 0; i < 10; i++) {
		texel_point(3 + i, 13, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 10, NULL);
	run_loop();
	vs.cycle_draw = 0;
	read_texture(&seen.tex[1]);
	smode_end();
}

/* The texel column (row) of the +X face proxy window pixel wx (wy) shows. */
static int texel_col(int wx)
{
	double left = geo.w / 2.0 + geo.div - 0.5 * geo.ppu;

	return (int)floor((wx + 0.5 - left) / (geo.ppu / CELL));
}

static int texel_row(int wy)
{
	double top = geo.h / 2.0 - 0.5 * geo.ppu;

	return (int)floor((wy + 0.5 - top) / (geo.ppu / CELL));
}

static int snap(int v, int g)
{
	return ((v + g / 2) / g) * g;
}

MU_TEST(grid_snaps_in_screen_space_and_cycle_draw_cycles_in_3d)
{
	bool in_bundle[256];
	int x, y, tx0, ty0, tx1, ty1, changed = 0, wrong = 0, kinds = 0, outside = 0;
	bool seen_value[256];

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	grid_in_stroke = -1;
	run_model(body_grid_cycle, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_check(grid_g >= GRID_PX - 1 && grid_g <= GRID_PX + 1);
	mu_assert_int_eq(grid_g, seen.n[2]);
	/* in the stroke the grid is the view's; idle again, the pencel's */
	mu_assert_int_eq(grid_g, grid_in_stroke);
	mu_assert_int_eq(seen.n[3], seen.n[4]);
	/* the box's corners snapped to the view's grid */
	tx0 = texel_col(snap(grid_corner[0], grid_g));
	ty0 = texel_row(snap(grid_corner[1], grid_g));
	tx1 = texel_col(snap(grid_corner[2], grid_g));
	ty1 = texel_row(snap(grid_corner[3], grid_g));
	mu_check(tx0 != 2 || ty0 != 2 || tx1 != 11 || ty1 != 9);
	count_changes(&seen.tex[0], tx0, ty0, tx1, ty1, PEN_C, &changed, &wrong);
	mu_assert_int_eq((tx1 - tx0 + 1) * (ty1 - ty0 + 1), changed);
	mu_assert_int_eq(0, wrong);

	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
	mu_check(begin());
	run_model(body_cycle, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	memset(in_bundle, 0, sizeof(in_bundle));
	memset(seen_value, 0, sizeof(seen_value));
	for (x = 0; x < cluster_count(); x++) {
		in_bundle[vs.buns[vs.use_bun].bundle[x]] = true;
	}
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			Pixel v = tex_at(&seen.tex[1], x, y);

			if (v == pattern(x, y)) {
				continue;
			}
			if (y != 13 || x < 3 || x > 12 || !in_bundle[v]) {
				++outside;
			}
			if (!seen_value[v]) {
				seen_value[v] = true;
				++kinds;
			}
		}
	}
	mu_assert_int_eq(0, outside);
	mu_check(kinds >= 2); /* the colour moved on along the stroke */
}

/*----------------------------------------------------------------------------
 * Poly in the 3D view keeps the user's shape
 *--------------------------------------------------------------------------*/

/* The user's last shape, in pencel coordinates, before the session. */
static const SHORT user_poly[3][2] = {{5, 7}, {40, 9}, {21, 30}};

static void save_user_poly(void)
{
	LLpoint pts[3];
	Poly p;
	int i;

	for (i = 0; i < 3; i++) {
		pts[i].x = user_poly[i][0];
		pts[i].y = user_poly[i][1];
		pts[i].z = 0;
		pts[i].next = &pts[(i + 1) % 3];
	}
	p.pt_count = 3;
	p.clipped_list = &pts[0];
	p.reserved = 0;
	p.polymagic = 0;
	save_poly(poly_name, &p);
}

/* Is poly_name the user's shape? */
static bool is_user_poly(void)
{
	Poly p;
	LLpoint* pt;
	bool same;
	int i;

	memset(&p, 0, sizeof(p));
	if (load_a_poly(poly_name, &p) < Success) {
		return false;
	}
	same = p.pt_count == 3;
	pt = p.clipped_list;
	for (i = 0; same && i < 3; i++, pt = pt->next) {
		same = pt->x == user_poly[i][0] && pt->y == user_poly[i][1];
	}
	free_polypoints(&p);
	return same;
}

/* During the stroke, poly_name becomes a directory, so putting the user's
 * shape back fails. */
static bool poly_block;
static char poly_real[2048];

static void probe_block_poly(void)
{
	if (poly_block) {
		pj_real_path(poly_name, poly_real, sizeof(poly_real));
		unlink(poly_real);
		mkdir(poly_real, 0700);
	}
}

static void body_poly(void)
{
	int x[3], y[3], i;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(POLYF_PTOOL, opq_INKID);
	vs.fillp = 1;
	seen.undo[0] = undo_stack_count();
	/* a filled triangle over texels (3, 3), (12, 3), (7, 11): three
	 * clicks, then the right button closes it */
	texel_point(3, 3, &x[0], &y[0]);
	texel_point(12, 3, &x[1], &y[1]);
	texel_point(7, 11, &x[2], &y[2]);
	for (i = 0; i < 3; i++) {
		add_click(x[i], y[i]);
	}
	add_step(x[2], y[2], 0, probe_block_poly);
	add_step(x[2], y[2], MBRIGHT, NULL);
	add_step(x[2], y[2], 0, NULL);
	add_step(x[2], y[2], 0, NULL);
	run_loop();
	seen.undo[1] = undo_stack_count();
	read_texture(&seen.tex[0]);
	smode_end();
}

MU_TEST(poly_stroke_in_3d_keeps_the_users_poly_file)
{
	int changed, wrong;

	/* the user has a shape: the stroke paints, and the shape is still theirs */
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	save_user_poly();
	mu_check(is_user_poly());
	run_model(body_poly, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	count_changes(&seen.tex[0], 3, 3, 12, 11, PEN_C, &changed, &wrong);
	mu_check(changed > 20);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	mu_check(is_user_poly());
	mu_check(!pj_exists("=:AATEMP3D.PLY"));

	/* no shape before: none after */
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	pj_delete(poly_name);
	run_model(body_poly, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	count_changes(&seen.tex[0], 3, 3, 12, 11, PEN_C, &changed, &wrong);
	mu_check(changed > 20);
	mu_check(!pj_exists(poly_name));

	/* the shape cannot be put back: the kept copy stays, and the next
	 * stroke puts it back first */
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	save_user_poly();
	poly_block = true;
	run_model(body_poly, SMODE_LAYOUT_PROXY, false);
	poly_block = false;
	mu_assert_int_eq(Success, body_begin);
	mu_check(pj_exists("=:AATEMP3D.PLY"));
	rmdir(poly_real);
	mu_check(!pj_exists(poly_name));
	/* in the same fixture: its temp directory holds the kept copy */
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	memset(&seen, 0, sizeof(seen));
	run_model(body_poly, SMODE_LAYOUT_PROXY, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(is_user_poly());
	mu_check(!pj_exists("=:AATEMP3D.PLY"));
}

/*----------------------------------------------------------------------------
 * A stroke across the cube's edge: a UV seam
 *--------------------------------------------------------------------------*/

static void body_seam(void)
{
	int pts[2 * 25], i;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	/* along the middle row of the view, from left of the edge to right */
	for (i = 0; i < 25; i++) {
		pts[2 * i] = (int)(geo.x + geo.w / 2.0 + (i - 12) * geo.ppu / 24.0);
		pts[2 * i + 1] = (int)(geo.y + geo.h / 2.0 + geo.ppu / 8.0);
	}
	add_drag(pts, 25, NULL);
	add_key(pts[48], pts[49], END_KEY, SDL_KMOD_NONE);
	add_step(pts[48], pts[49], 0, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	seen.undo[1] = undo_stack_count();
	dump_png("objpaint_paint_seam");
	smode_end();
}

/* The cube turned 45 degrees shows its +X face and its +Y face either side
 * of their shared edge: a UV seam, +X in texel columns 0 .. 15 and +Y in
 * 32 .. 47, the edge at +X's column 15 and +Y's column 32.  A stroke across
 * it paints both faces, up to the edge on each, in the same rows: the line
 * is continuous on the model. */
MU_TEST(stroke_across_a_uv_seam_paints_both_islands_continuously)
{
	int x, y, rows_x = 0, rows_y = 0, both = 0, outside = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	cube_az = 45;
	run_model(body_seam, SMODE_LAYOUT_SPLIT, false);
	cube_az = 0;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	for (y = 0; y < TEX_H; y++) {
		bool on_x = false, on_y = false;

		for (x = 0; x < TEX_W; x++) {
			if (tex_at(&seen.tex[0], x, y) == pattern(x, y)) {
				continue;
			}
			if (y >= CELL || (x >= CELL && x < 2 * CELL) || x >= 3 * CELL) {
				outside++;
			}
		}
		on_x = tex_at(&seen.tex[0], CELL - 1, y) == PEN_C;
		on_y = tex_at(&seen.tex[0], 2 * CELL, y) == PEN_C;
		rows_x += on_x;
		rows_y += on_y;
		both += on_x && on_y;
	}
	mu_assert_int_eq(0, outside);
	mu_check(rows_x > 0 && rows_y > 0);
	mu_check(both > 0); /* the same row meets the edge from both sides */
	for (x = 4; x < CELL; x++) { /* and the line runs into the edge on each */
		bool col_x = false, col_y = false;

		for (y = 0; y < CELL; y++) {
			col_x = col_x || tex_at(&seen.tex[0], x, y) == PEN_C;
			col_y = col_y || tex_at(&seen.tex[0], 2 * CELL + CELL - 1 - x, y) == PEN_C;
		}
		mu_check(col_x);
		mu_check(col_y);
	}
}

/*----------------------------------------------------------------------------
 * The glancing cutoff on the cube
 *--------------------------------------------------------------------------*/

static void body_glancing(void)
{
	int pts[2 * 16], i;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	/* from the middle of the view (+Y), leftwards across the cube's edge
	 * onto +X and off the cube */
	for (i = 0; i < 16; i++) {
		pts[2 * i] = (int)(geo.x + geo.w / 2.0 - i * geo.ppu / 20.0);
		pts[2 * i + 1] = (int)(geo.y + geo.h / 2.0);
	}
	add_drag(pts, 16, NULL);
	add_key(pts[30], pts[31], END_KEY, SDL_KMOD_NONE);
	add_step(pts[30], pts[31], 0, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	smode_end();
}

/* Turned az degrees, the stroke crosses +Y (texel columns 32 .. 47) and +X
 * (0 .. 15).  The camera is about 3 units from the centre, so the view rays
 * meet +X at about 84 .. 86 degrees with az 76 and 51 .. 63 degrees with az
 * 50; the default cutoff is 80 degrees. */
static void glancing_at(int az, int* on_x, int* on_y)
{
	int x, y;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	cube_az = az;
	run_model(body_glancing, SMODE_LAYOUT_PROXY, false);
	cube_az = 0;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	*on_x = *on_y = 0;
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			if (tex_at(&seen.tex[0], x, y) != pattern(x, y)) {
				*on_x += x < CELL;
				*on_y += x >= 2 * CELL && x < 3 * CELL;
			}
		}
	}
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
}

MU_TEST(glancing_cutoff_a_face_seen_at_85_degrees_takes_nothing_at_60_it_does)
{
	int on_x, on_y;

	glancing_at(76, &on_x, &on_y);
	mu_check(on_y > 0);
	mu_assert_int_eq(0, on_x);
	/* the same stroke does reach +X: with the cutoff off it paints there */
	cube_options = "glancing=90";
	glancing_at(76, &on_x, &on_y);
	cube_options = NULL;
	mu_check(on_x > 0);
	glancing_at(50, &on_x, &on_y);
	mu_check(on_y > 0);
	mu_check(on_x > 0);
}

/*----------------------------------------------------------------------------
 * Limit modes on the cube: a large box over two faces
 *--------------------------------------------------------------------------*/

static void body_limit_box(void)
{
	int x0, y0, x1, y1;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(BOX_PTOOL, opq_INKID);
	/* from the +X face, left of the edge, across onto the +Y face */
	x0 = (int)(geo.x + geo.w / 2.0 - geo.ppu * 0.5);
	y0 = (int)(geo.y + geo.h / 2.0 - geo.ppu * 0.3);
	x1 = (int)(geo.x + geo.w / 2.0 + geo.ppu * 0.5);
	y1 = (int)(geo.y + geo.h / 2.0 + geo.ppu * 0.3);
	add_step(x0, y0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, NULL);
	add_click(x1, y1);
	add_key(x1, y1, END_KEY, SDL_KMOD_NONE);
	add_step(x1, y1, 0, NULL);
	run_loop();
	read_texture(&seen.tex[0]);
	smode_end();
}

/* The cube turned 45 degrees, its +X face (texel columns 0 .. 15) and +Y
 * face (32 .. 47) both showing, a box begun on +X across both.  The cube
 * is one part of one material, and one UV island (neighbouring cells meet
 * along UV edges at the same coordinates), but its faces have positions of
 * their own, so no edge joins them.  Off, Part, Material and UV Island
 * paint both faces; Normal Cone and Plane (connected only by default) only
 * the face first touched; nothing else ever changes. */
MU_TEST(each_limit_mode_paints_only_the_permitted_surface_of_a_large_box)
{
	static const struct {
		const char* options;
		bool both;
	} modes[] = {
		{"limit=0", true},
		{"limit=1", true},
		{"limit=2", true},
		{"limit=3", true},
		{"limit=4", false},
		{"limit=5", false},
	};
	size_t m;

	for (m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
		int x, y, on_x = 0, on_y = 0, outside = 0;

		mu_check(begin());
		memset(&seen, 0, sizeof(seen));
		cube_az = 45;
		cube_options = modes[m].options;
		run_model(body_limit_box, SMODE_LAYOUT_PROXY, false);
		cube_az = 0;
		cube_options = NULL;
		mu_assert_int_eq(Success, body_begin);
		mu_check(seen.open);
		for (y = 0; y < TEX_H; y++) {
			for (x = 0; x < TEX_W; x++) {
				if (tex_at(&seen.tex[0], x, y) == pattern(x, y)) {
					continue;
				}
				if (y < CELL && x < CELL) {
					on_x++;
				} else if (y < CELL && x >= 2 * CELL && x < 3 * CELL) {
					on_y++;
				} else {
					outside++;
				}
			}
		}
		if (outside != 0 || on_x == 0 || (on_y != 0) != modes[m].both) {
			printf("  %s: +X %d texels, +Y %d, elsewhere %d\n", modes[m].options, on_x, on_y,
				   outside);
		}
		mu_assert_int_eq(0, outside);
		mu_check(on_x > 100);
		mu_check(modes[m].both ? on_y > 100 : on_y == 0);
		if (ptool_saved) {
			vl.ptool = saved_ptool;
			ptool_saved = false;
		}
		undo_cleanup();
		undo_fixture_cleanup();
	}
}

/*----------------------------------------------------------------------------
 * Every pen tool: only the face, and undo restores the frame
 *--------------------------------------------------------------------------*/

#define SWEEP_UNDOS 12

static struct {
	uint64_t base; /* before the gesture */
	uint64_t undo[SWEEP_UNDOS + 1];
	Texture tex[SWEEP_UNDOS + 1];
	int probes;
} sweep;

static void probe_sweep(void)
{
	if (sweep.probes <= SWEEP_UNDOS) {
		sweep.undo[sweep.probes] = undo_stack_count();
		read_texture(&sweep.tex[sweep.probes]);
	}
	sweep.probes++;
}

static void probe_sweep_base(void)
{
	sweep.base = undo_stack_count();
}

static SHORT sweep_tool;

enum { GESTURE_ANY, GESTURE_MOVE, GESTURE_TEXT };
static int sweep_gesture;
static int sweep_ink = opq_INKID;

/* A drag across the face, two clicks, the right button and a key that
 * ends a waiting tool: a gesture every drawing tool takes, as one or more
 * strokes.  Move and Copy take a box and a drop; Text a box and keys. */
static void add_gesture(void)
{
	int pts[2 * 6], i, x0, y0, x1, y1, x2, y2;

	texel_point(5, 6, &x0, &y0);
	texel_point(11, 12, &x1, &y1);
	switch (sweep_gesture) {
		case GESTURE_MOVE:
			/* the box texels (3, 3) .. (7, 7), dropped 4 texels on */
			texel_point(3, 3, &x0, &y0);
			texel_point(7, 7, &x1, &y1);
			texel_point(9, 9, &x2, &y2);
			add_click(x0, y0);
			add_click(x1, y1);
			add_click(x1, y1); /* the box is right: pick it up */
			add_step((x1 + x2) / 2, (y1 + y2) / 2, 0, NULL);
			add_step(x2, y2, 0, NULL);
			add_click(x2, y2); /* and drop it */
			break;
		case GESTURE_TEXT:
			texel_point(2, 2, &x0, &y0);
			texel_point(14, 14, &x1, &y1);
			add_click(x0, y0);
			add_click(x1, y1);
			add_key(x1, y1, 'H', SDL_KMOD_LSHIFT);
			add_key(x1, y1, 'I', SDL_KMOD_LSHIFT);
			add_step(x1, y1, MBRIGHT, NULL);
			add_step(x1, y1, 0, NULL);
			add_step(x1, y1, 0, NULL);
			break;
		default:
			for (i = 0; i < 6; i++) {
				texel_point(3 + i, 4 + i, &pts[2 * i], &pts[2 * i + 1]);
			}
			add_drag(pts, 6, NULL);
			add_click(x0, y0);
			add_click(x1, y1);
			add_step(x1, y1, MBRIGHT, NULL);
			add_step(x1, y1, 0, NULL);
			add_step(x1, y1, 0, NULL);
			break;
	}
	add_key(x1, y1, END_KEY, SDL_KMOD_NONE);
	add_key(x1, y1, END_KEY, SDL_KMOD_NONE);
}

/* The gesture, then Undo until nothing of it is left, snapping the texture
 * and the undo count before and after each. */
static void body_sweep(void)
{
	int x, y, i;

	if (!open_session(PPT)) {
		return;
	}
	use_tool(sweep_tool, sweep_ink);
	vs.fillp = 1;
	texel_point(8, 8, &x, &y);
	add_step(x, y, 0, probe_sweep_base);
	add_gesture();
	add_step(x, y, 0, probe_sweep);
	for (i = 0; i < SWEEP_UNDOS; i++) {
		add_key(x, y, '\b', SDL_KMOD_NONE); /* Undo */
		add_step(x, y, 0, probe_sweep);
	}
	run_loop();
	smode_end();
}

/* The gesture with tool and ink: only the +X face's texels change (its
 * cell's neighbours are other faces, so the seam padding has nowhere to
 * go), strokes undo steps, one per stroke that changed texels, and undoing
 * them gives the frame back byte for byte. */
static void sweep_one(SHORT tool, int ink, int gesture, int strokes, const char* name)
{
	VFUNC saved_undoit = vl.undoit;
	int k, steps, outside = 0, changed = 0, x, y, wrong;
	bool one_each = true;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	memset(&sweep, 0, sizeof(sweep));
	sweep_tool = tool;
	sweep_ink = ink;
	sweep_gesture = gesture;
	vl.undoit = stack_undo;
	run_model(body_sweep, SMODE_LAYOUT_PROXY, false);
	vl.undoit = saved_undoit;
	sweep_ink = opq_INKID;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(SWEEP_UNDOS + 1, sweep.probes);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			if (tex_at(&sweep.tex[0], x, y) != pattern(x, y)) {
				changed++;
				outside += x >= CELL || y >= CELL;
			}
		}
	}
	steps = (int)(sweep.undo[0] - sweep.base);
	for (k = 1; k <= steps && k <= SWEEP_UNDOS; k++) {
		one_each = one_each && sweep.undo[k] == sweep.undo[0] - (uint64_t)k;
	}
	if (outside != 0 || changed == 0 || steps != strokes || !one_each) {
		printf("  %s: %d texels changed, %d outside the face, %d undo steps, %d expected\n", name,
			   changed, outside, steps, strokes);
	}
	mu_assert_int_eq(0, outside);
	mu_check(changed > 0);
	mu_assert_int_eq(strokes, steps);
	mu_check(one_each);
	if (steps >= 0 && steps <= SWEEP_UNDOS) {
		/* every step undone: the frame as it was, byte for byte */
		count_changes(&sweep.tex[steps], 0, 0, -1, -1, -1, &changed, &wrong);
		mu_assert_int_eq(0, changed);
	}
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
}

/* Every pen tool, the gesture in the 3D view on the cube's +X face: only
 * that face's texels change (its cell's neighbours are other faces, so the
 * seam padding has nowhere to go), each stroke that changes texels is one
 * undo step, and undoing them gives the frame back byte for byte. */
MU_TEST(every_pen_tool_in_3d_changes_only_the_face_and_undoes_byte_for_byte)
{
	static const struct {
		SHORT id;
		const char* name;
		int gesture;
		int strokes; /* that change texels */
	} tools[] = {
		/* the drag, then a click on its line (no change) and one off it */
		{DRAW_PTOOL, "Draw", GESTURE_ANY, 2},
		{STREAK_PTOOL, "Streak", GESTURE_ANY, 2},
		{DRIZ_PTOOL, "Drizzle", GESTURE_ANY, 2},
		{EDGE_PTOOL, "Edge", GESTURE_ANY, 2},
		{SHAPEF_PTOOL, "Shape", GESTURE_ANY, 2},
		/* random dots: the second click lands on new texels too */
		{SPRAY_PTOOL, "Spray", GESTURE_ANY, 3},
		{GEL_PTOOL, "Gel", GESTURE_ANY, 3},
		/* each click its own region */
		{FILL_PTOOL, "Fill", GESTURE_ANY, 3},
		/* one shape from the drag's pen-down and the clicks; what the
		 * second click begins the right button cancels or ends */
		{BOX_PTOOL, "Box", GESTURE_ANY, 1},
		{CIRCLE_PTOOL, "Circle", GESTURE_ANY, 1},
		{LINE_PTOOL, "Line", GESTURE_ANY, 1},
		{OVALF_PTOOL, "Oval", GESTURE_ANY, 1},
		{STARF_PTOOL, "Star", GESTURE_ANY, 1},
		{PETLF_PTOOL, "Petal", GESTURE_ANY, 1},
		{RPOLYF_PTOOL, "RPoly", GESTURE_ANY, 1},
		{SPIRAL_PTOOL, "Spiral", GESTURE_ANY, 1},
		{POLYF_PTOOL, "Poly", GESTURE_ANY, 1},
		{CURVE_PTOOL, "Spline", GESTURE_ANY, 1},
		{FLOOD_PTOOL, "Fill To", GESTURE_ANY, 1},
		{SEP_PTOOL, "Sep", GESTURE_ANY, 1},
		{MOVE_PTOOL, "Move", GESTURE_MOVE, 1},
		{COPY_PTOOL, "Copy", GESTURE_MOVE, 1},
		{TEXT_PTOOL, "Text", GESTURE_TEXT, 1},
	};
	size_t t;

	for (t = 0; t < sizeof(tools) / sizeof(tools[0]); t++) {
		sweep_one(tools[t].id, opq_INKID, tools[t].gesture, tools[t].strokes, tools[t].name);
	}
}

/* One ink of each class of design 7.6 that paints in 3D, on a Box: colour
 * only, reads the pixel underneath, reads neighbours.  (Scrape, the swap
 * screen's, is refused and Tile proven safe by their own tests.) */
MU_TEST(an_ink_of_each_class_in_3d_changes_only_the_face_and_undoes_byte_for_byte)
{
	static const struct {
		int ink;
		const char* name;
	} inks[] = {
		{vsp_INKID, "V Grad"}, {tsp_INKID, "Glass"}, {dar_INKID, "Dark"},
		{soft_INKID, "Soften"}, {emb_INKID, "Emboss"},
	};
	size_t i;

	for (i = 0; i < sizeof(inks) / sizeof(inks[0]); i++) {
		sweep_one(BOX_PTOOL, inks[i].ink, GESTURE_ANY, 1, inks[i].name);
	}
}

/*----------------------------------------------------------------------------
 * No paint path reads direct
 *--------------------------------------------------------------------------*/

static unsigned long noise_seed;

static void poison_view(int view)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w = smode_view_wndo(view);
	size_t i, n;

	if (w == NULL || smode_view_buffers(view, &direct, &ref) < Success) {
		return;
	}
	n = (size_t)w->width * w->height;
	for (i = 0; i < n; i++) {
		noise_seed = noise_seed * 1103515245ul + 12345ul;
		direct[i] = (uint32_t)(noise_seed >> 8) & 0xFFFFFFu;
	}
}

static void probe_poison(void)
{
	poison_view(SMODE_VIEW_PROXY);
	poison_view(SMODE_VIEW_TEXTURE);
	seen.probes++;
}

static bool poison;

static void probe_soften_tool(void)
{
	use_tool(DRAW_PTOOL, soft_INKID);
	vs.use_brush = 1;
	set_brush_size(2);
	if (poison) {
		probe_poison();
	}
}

static void body_poison(void)
{
	int pts[2 * 12], i, x0, y0, x1, y1;
	void (*probe)(void) = poison ? probe_poison : NULL;

	if (!open_session(PPT)) {
		return;
	}
	/* Glass over a box (reads the texel under each pixel), then Soften
	 * along a row (reads neighbours), the views poisoned before and
	 * inside each stroke */
	use_tool(BOX_PTOOL, tsp_INKID);
	texel_point(1, 1, &x0, &y0);
	texel_point(9, 8, &x1, &y1);
	add_step(x0, y0, 0, probe);
	add_click(x0, y0);
	add_step(x1, y1, 0, probe);
	add_click(x1, y1);
	add_step(x1, y1, 0, probe_soften_tool);
	for (i = 0; i < 12; i++) {
		texel_point(2 + i, 6 + (i & 1), &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 12, probe);
	add_step(pts[22], pts[23], 0, NULL);
	run_loop();
	read_texture(&seen.tex[poison ? 1 : 0]);
	smode_end();
}

MU_TEST(no_3d_paint_path_reads_the_direct_buffer)
{
	int changed, wrong;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	poison = false;
	vs.use_brush = 0;
	run_model(body_poison, SMODE_LAYOUT_SPLIT, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
	vs.use_brush = 0;
	mu_check(begin());
	poison = true;
	noise_seed = 1;
	seen.open = false;
	seen.probes = 0;
	run_model(body_poison, SMODE_LAYOUT_SPLIT, false);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(4, seen.probes); /* the views were poisoned */
	count_changes(&seen.tex[0], 0, 0, -1, -1, -1, &changed, &wrong);
	mu_check(changed > 20);
	mu_check(memcmp(&seen.tex[0], &seen.tex[1], sizeof(seen.tex[0])) == 0);
}

/*----------------------------------------------------------------------------
 * objpaint.poc in the 3D view
 *--------------------------------------------------------------------------*/

#define ITEM_3D 202
#define ITEM_QUIT 106
#define ITEM_UNDO 601
#define ITEM_REDO 602

/* objpaint.mu's message for an ink the 3D view refuses. */
#define INK_3D_TEXT                                                           \
	"Scrape reads the swap screen, which is the size of the texture, not of " \
	"the 3D view, so it cannot paint here. Use it in the 2D view."

static char texts[4][512];
static int text_count, files, questions, choices, unexpected;
/* Qquestion's answer, and the last question asked. */
static int question_answer = 1;
static char question_text[512];

static int poc_hook(const Po_request* req, void* data)
{
	(void)data;
	switch (req->kind) {
		case PO_REQ_TEXT:
			if (text_count < 4) {
				snprintf(texts[text_count], sizeof(texts[0]), "%s",
						 req->text != NULL ? req->text : "");
			}
			++text_count;
			return 1;
		case PO_REQ_QUESTION:
			++questions;
			snprintf(question_text, sizeof(question_text), "%s",
					 req->text != NULL ? req->text : "");
			return question_answer;
		case PO_REQ_CHOICE:
			++choices;
			return 1; /* export over the originals */
		case PO_REQ_FILE:
			++files;
			snprintf(req->path, (size_t)req->path_size, "%s", at("parts.obj"));
			return 1;
		default:
			++unexpected;
			return 0;
	}
}

static const char* const state_names[] = {
	"$objpaint.obj",   "$objpaint.count", "$objpaint.size",  "$objpaint.frame", "$objpaint.layout",
	"$objpaint.state", "$objpaint.part",  "$objpaint.tex.0", "$objpaint.tex.1", "$objpaint.tex.2"};

static void clear_state(void)
{
	size_t i;

	for (i = 0; i < sizeof(state_names) / sizeof(state_names[0]); i++) {
		po_libglobalv.plGlobalVarDelete((char*)state_names[i]);
	}
}

static void add_picture_drivers(void)
{
	extern Local_pdr BMP_local_pdr;
	extern Local_pdr PNG_local_pdr;

	add_local_pdr(&BMP_local_pdr);
	add_local_pdr(&PNG_local_pdr);
}

typedef void (*Poc_body)(PocoActivation* activation, int session);

static Poc_body poc_body;
static int poc_sessions;
/* The $objpaint.* state is kept from one run to the next (a resume). */
static bool poc_keep_state;

/* The painter starts with no model when the flic holds none: such a
 * session picks Model > Load Model, whose file requester the hook
 * answers, and main comes back with the model.  True if it did. */
static bool load_from_empty_session(PocoActivation* activation)
{
	PocoCallbackValue v = poco_activation_get_global(activation, "have_model");

	if (v.kind != POCO_CALLBACK_VALUE_INT || v.value.int_value != 0) {
		return false;
	}
	set_quiet(false);
	if (smode_begin(activation) >= Success) {
		smode_dispatch_menu(101); /* Model > Load Model */
		smode_end();
	}
	set_quiet(true);
	return true;
}

static Errcode poc_run_body(PocoActivation* activation, void* data)
{
	(void)data;
	if (load_from_empty_session(activation)) {
		return Success;
	}
	act = activation;
	set_quiet(false);
	poc_body(activation, poc_sessions++);
	set_quiet(true);
	act = NULL;
	return Success;
}

static Errcode run_objpaint(Poc_body body)
{
	static const char* const fixtures[] = {"parts.obj", "quad.mtl", "a.png", "b.bmp"};
	char from[1024];
	size_t i;
	Errcode err;

	if (copy_file(OBJPAINT_POC, at("objpaint.poc")) < 0 ||
		copy_file(OBJPAINT_MU, at("objpaint.mu")) < 0 ||
		(pj_mkdir_utf8(at("objpaint")) != 0 && !pj_folder_exists(at("objpaint"))) ||
		copy_file(OBJPAINT_EXPORT_POC, at("objpaint/export.poc")) < 0 ||
		copy_file(OBJPAINT_POE, at("objpaint.poe")) < 0) {
		return Err_create;
	}
	for (i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++) {
		snprintf(from, sizeof(from), "%s/%s", OBJPAINT_FIXTURE_DIR, fixtures[i]);
		if (copy_file(from, at(fixtures[i])) < 0) {
			return Err_create;
		}
	}
	text_count = files = questions = choices = unexpected = 0;
	memset(texts, 0, sizeof(texts));
	question_answer = 1;
	question_text[0] = 0;
	if (!poc_keep_state) {
		clear_state();
	}
	poc_sessions = 0;
	poc_body = body;
	body_begin = Err_uninit;
	smode_set_runner(poc_run_body, NULL);
	po_set_requester_hook(poc_hook, NULL);
	add_picture_drivers();
	set_quiet(true);
	err = qrun_pocofile((char*)at("objpaint.poc"), false);
	set_quiet(false);
	if (!poc_keep_state) {
		clear_state();
	}
	return err;
}

static void body_poc_scrape(PocoActivation* activation, int session)
{
	int x, y;

	(void)session;
	body_begin = smode_begin(activation);
	if (body_begin < Success) {
		return;
	}
	smode_drain();
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	real_pencel = vb.pencel;
	take_geometry(PPT);
	seen.open = smode_view_wndo(SMODE_VIEW_PROXY) != NULL;
	read_texture(&seen.tex[0]);
	use_tool(DRAW_PTOOL, rvl_INKID);
	text_count = 0;
	model_point(true, &x, &y);
	seen.n[0] = x;
	if (x >= 0) {
		add_click(x, y);
		add_step(x, y, 0, NULL);
		run_loop();
	}
	read_texture(&seen.tex[1]);
	seen.n[1] = smode_paint(SMODE_VIEW_PROXY);
	smode_dispatch_menu(ITEM_QUIT);
	smode_end();
}

MU_TEST(scrape_ink_is_refused_in_3d_with_a_message)
{
	mu_check(begin_frames(3));
	memset(&seen, 0, sizeof(seen));
	run_objpaint(body_poc_scrape);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(0, unexpected);
	mu_check(seen.n[0] >= 0);
	mu_assert_int_eq(1, seen.n[1]); /* objpaint paints in its 3D view */
	/* refused, with objpaint.mu's message, and nothing painted */
	mu_assert_int_eq(1, text_count);
	mu_assert_string_eq(INK_3D_TEXT, texts[0]);
	mu_check(memcmp(&seen.tex[0], &seen.tex[1], sizeof(seen.tex[0])) == 0);
}

/*------------------------------------- a click on another texture's surface */

/* parts.obj in objpaint.poc's 3D view: one part shows frame 0's texture
 * (a.png), the other frame 1's (b.bmp).  A pen-down on the second is
 * refused; the script offers to switch to its frame.  Three clicks there
 * in one menu loop: answered no, answered yes, then on the surface of the
 * frame now current, which paints and asks nothing. */
static int other_x, other_y;

static void probe_after_no(void)
{
	seen.n[3] = questions;
	seen.n[4] = vs.frame_ix;
	snprintf(texts[3], sizeof(texts[3]), "%s", question_text);
	read_texture(&seen.tex[1]);
	question_answer = 1;
}

static void probe_after_yes(void)
{
	seen.n[5] = questions;
	seen.n[6] = vs.frame_ix;
	/* the same point would paint now: it has a ring */
	icb.sx = (SHORT)other_x;
	icb.sy = (SHORT)other_y;
	icb.state = 0;
	smode_views_track_ring();
	seen.n[7] = smode_view_ring(NULL, 0);
	read_texture(&seen.tex[2]);
	question_answer = 0;
}

static void probe_after_paint(void)
{
	seen.n[9] = questions;
	seen.n[10] = vs.frame_ix;
	read_texture(&seen.tex[3]);
}

static void body_poc_other(PocoActivation* activation, int session)
{
	(void)session;
	body_begin = smode_begin(activation);
	if (body_begin < Success) {
		return;
	}
	smode_drain();
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	real_pencel = vb.pencel;
	take_geometry(PPT);
	seen.open = smode_view_wndo(SMODE_VIEW_PROXY) != NULL;
	use_tool(DRAW_PTOOL, opq_INKID);
	seen.n[0] = model_point(false, &other_x, &other_y) ? other_x : -1;
	seen.n[1] = vs.frame_ix;
	read_texture(&seen.tex[0]);
	if (seen.n[0] < 0) {
		smode_end();
		return;
	}
	seen.n[2] = questions;
	text_count = 0;
	question_answer = 0;
	add_click(other_x, other_y);
	add_step(other_x, other_y, 0, probe_after_no);
	add_click(other_x, other_y);
	add_step(other_x, other_y, 0, probe_after_yes);
	add_click(other_x, other_y);
	add_step(other_x, other_y, 0, NULL);
	add_step(other_x, other_y, 0, probe_after_paint);
	run_loop();
	smode_end();
}

MU_TEST(objpaint_refused_click_on_another_texture_offers_to_switch_frames)
{
	mu_check(begin_frames(3));
	memset(&seen, 0, sizeof(seen));
	run_objpaint(body_poc_other);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_assert_int_eq(0, unexpected);
	mu_check(seen.n[0] >= 0);
	mu_assert_int_eq(0, seen.n[1]);
	/* asked, naming the other texture; no: frame 0 stays, nothing painted */
	mu_assert_int_eq(seen.n[2] + 1, seen.n[3]);
	mu_assert_int_eq(0, seen.n[4]);
	mu_check(strstr(texts[3], "b.bmp") != NULL);
	mu_check(memcmp(&seen.tex[0], &seen.tex[1], sizeof(seen.tex[0])) == 0);
	/* yes: frame 1, whose surface the ring now shows */
	mu_assert_int_eq(seen.n[3] + 1, seen.n[5]);
	mu_assert_int_eq(1, seen.n[6]);
	mu_check(seen.n[7] > 0);
	/* a click there paints frame 1 and asks nothing */
	mu_assert_int_eq(seen.n[5], seen.n[9]);
	mu_assert_int_eq(1, seen.n[10]);
	mu_check(memcmp(&seen.tex[2], &seen.tex[3], sizeof(seen.tex[0])) != 0);
	mu_assert_int_eq(0, text_count);
}

/*------------------------------------------------- export of a 3D stroke */

typedef struct {
	int w, h;
	unsigned char* pixels;
} Png;

static unsigned long be32(const unsigned char* p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) |
		   (unsigned long)p[3];
}

/* An 8-bit indexed PNG with unfiltered rows, as the host writes them. */
static int read_png(const char* path, Png* png)
{
	size_t size, pos = 8, idat_n = 0, raw_n = 0;
	unsigned char* data = slurp(path, &size);
	unsigned char* idat;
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
			return -3;
		}
		memcpy(png->pixels + (size_t)y * (size_t)png->w, raw + (size_t)y * (size_t)(png->w + 1) + 1,
			   (size_t)png->w);
	}
	mz_free(raw);
	return png->pixels != NULL ? 0 : -1;
}

static Pixel poc_before[64 * 64], poc_after[64 * 64];
static int poc_w, poc_h;

static void read_frame(Pixel* out)
{
	int x, y;

	poc_w = real_pencel->width;
	poc_h = real_pencel->height;
	for (y = 0; y < poc_h && y < 64; y++) {
		for (x = 0; x < poc_w && x < 64; x++) {
			out[y * 64 + x] = (Pixel)pj_get_dot(real_pencel, x, y);
		}
	}
}

static void body_poc_export(PocoActivation* activation, int session)
{
	int x, y, pts[8], i;

	(void)session;
	body_begin = smode_begin(activation);
	if (body_begin < Success) {
		return;
	}
	smode_drain();
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	real_pencel = vb.pencel;
	take_geometry(PPT);
	seen.open = smode_view_wndo(SMODE_VIEW_PROXY) != NULL;
	read_frame(poc_before);
	use_tool(DRAW_PTOOL, opq_INKID);
	vs.use_brush = 1;
	set_brush_size(3);
	model_point(true, &x, &y);
	seen.n[0] = x;
	if (x < 0) {
		smode_end();
		return;
	}
	/* a short stroke left from there */
	for (i = 0; i < 4; i++) {
		pts[2 * i] = x - 2 - 3 * i;
		pts[2 * i + 1] = y;
	}
	add_drag(pts, 4, NULL);
	/* Model > Export Textures..., from the keyboard */
	add_key(pts[6], y, 'm', SDL_KMOD_NONE);
	add_key(pts[6], y, 'e', SDL_KMOD_NONE);
	run_loop();
	dump_png("objpaint_paint_poc");
	undo_fixture_seek(0);
	real_pencel = vb.pencel;
	read_frame(poc_after);
	smode_end();
}

MU_TEST(objpaint_3d_stroke_round_trips_through_export)
{
	Png png;
	int x, y, bad = 0, changed = 0;

	mu_check(begin_frames(3));
	memset(&seen, 0, sizeof(seen));
	run_objpaint(body_poc_export);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_check(seen.n[0] >= 0);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(1, choices);
	for (y = 0; y < poc_h; y++) {
		for (x = 0; x < poc_w; x++) {
			changed += poc_before[y * 64 + x] != poc_after[y * 64 + x];
		}
	}
	mu_check(changed > 0);
	/* a.png is the frame as painted in the 3D view */
	mu_assert_int_eq(0, read_png(at("a.png"), &png));
	mu_assert_int_eq(poc_w, png.w);
	mu_assert_int_eq(poc_h, png.h);
	for (y = 0; y < poc_h; y++) {
		for (x = 0; x < poc_w; x++) {
			bad += png.pixels[y * png.w + x] != poc_after[y * 64 + x];
		}
	}
	free(png.pixels);
	mu_assert_int_eq(0, bad);
}

/*------------------------------------------------- the spec, end to end */

/* objpaint.poc on the fixture model, in the Mixed layout: a stroke in the
 * 3D view (PEN_C), a stroke in the 2D view (PEN_C2), both undone, both
 * redone, the textures exported; then the painter quits and the next run
 * resumes. */
#define ITEM_MIXED 204

static Pixel e2e_frame[5][64 * 64]; /* before, painted, undone, redone, resumed */
static int e2e_count[5][2];         /* texels of PEN_C and PEN_C2 in each */
static long e2e_view_px[2];         /* resumed: PEN_C2 in the 2D view, PEN_C in the 3D */
static bool e2e_resuming;

static void e2e_snap(int k)
{
	int i;

	read_frame(e2e_frame[k]);
	e2e_count[k][0] = e2e_count[k][1] = 0;
	for (i = 0; i < 64 * 64; i++) {
		e2e_count[k][0] += e2e_frame[k][i] == PEN_C;
		e2e_count[k][1] += e2e_frame[k][i] == PEN_C2;
	}
}

static void probe_e2e_second_colour(void)
{
	vs.ccolor = PEN_C2;
}

static void probe_e2e_painted(void)
{
	e2e_snap(1);
}

static void probe_e2e_undone(void)
{
	e2e_snap(2);
}

/* Edit > Undo and Edit > Redo, as the menu bar picks them. */
static void probe_e2e_menu_undo(void)
{
	smode_dispatch_menu(ITEM_UNDO);
}

static void probe_e2e_menu_redo(void)
{
	smode_dispatch_menu(ITEM_REDO);
}

static void probe_e2e_redone(void)
{
	e2e_snap(3);
}

/* Pixels of view showing rgb. */
static long e2e_view_count(int view, uint32_t rgb)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w = smode_view_wndo(view);
	long n = 0;
	size_t i;

	if (w == NULL || smode_view_buffers(view, &direct, &ref) < Success) {
		return -1;
	}
	for (i = 0; i < (size_t)w->width * (size_t)w->height; i++) {
		n += (direct[i] & 0xFFFFFFu) == (rgb & 0xFFFFFFu);
	}
	return n;
}

static void body_e2e(PocoActivation* activation, int session)
{
	Wndo* tw;
	Rectangle* box;
	int x, y, pts[16], i, tx0, ty0, px, py;

	if (session > 0) {
		return;
	}
	body_begin = smode_begin(activation);
	if (body_begin < Success) {
		return;
	}
	smode_drain();
	if (e2e_resuming) {
		real_pencel = vb.pencel;
		e2e_snap(4);
		e2e_view_px[0] = e2e_view_count(SMODE_VIEW_TEXTURE, rgb_of(PEN_C2));
		e2e_view_px[1] = e2e_view_count(SMODE_VIEW_PROXY, rgb_of(PEN_C));
		dump_png("objpaint_e2e_resumed");
		smode_dispatch_menu(ITEM_QUIT);
		smode_end();
		return;
	}
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	real_pencel = vb.pencel;
	take_geometry(PPT);
	seen.open = smode_view_wndo(SMODE_VIEW_PROXY) != NULL &&
				(tw = smode_view_wndo(SMODE_VIEW_TEXTURE)) != NULL;
	if (!seen.open) {
		smode_end();
		return;
	}
	e2e_snap(0);
	use_tool(DRAW_PTOOL, opq_INKID);
	vs.use_brush = 1;
	set_brush_size(3);
	/* the 3D stroke: left from a point on the model with a ring */
	model_point(true, &x, &y);
	seen.n[0] = x;
	if (x < 0) {
		smode_end();
		return;
	}
	for (i = 0; i < 4; i++) {
		pts[2 * i] = x - 2 - 3 * i;
		pts[2 * i + 1] = y;
	}
	add_drag(pts, 4, NULL);
	add_key(pts[6], y, END_KEY, SDL_KMOD_NONE); /* ends the tool */
	/* the 2D stroke: along a row of the texture as the 2D view shows it */
	box = zoom_box_rect_for_test();
	tx0 = tw->behind.x + box->x + 4;
	ty0 = tw->behind.y + box->y + 6;
	add_step(tx0, ty0, 0, probe_e2e_second_colour);
	for (i = 0; i < 8; i++) {
		pts[2 * i] = tx0 + i;
		pts[2 * i + 1] = ty0;
	}
	add_drag(pts, 8, NULL);
	/* the rest with the pointer parked over the 3D view's background, so
	 * the brush cursor is not drawn into the texture the probes read */
	px = geo.x + 2;
	py = geo.y + 2;
	add_key(px, py, END_KEY, SDL_KMOD_NONE);
	add_step(px, py, 0, probe_e2e_painted);
	/* Undo both (the key, then Edit > Undo), Redo both (Edit > Redo,
	 * then the key) */
	add_key(px, py, '\b', SDL_KMOD_NONE);
	add_step(px, py, 0, probe_e2e_menu_undo);
	add_step(px, py, 0, probe_e2e_undone);
	add_step(px, py, 0, probe_e2e_menu_redo);
	add_key(px, py, 'R', SDL_KMOD_LSHIFT);
	add_step(px, py, 0, probe_e2e_redone);
	/* Model > Export Textures..., from the keyboard */
	add_key(px, py, 'm', SDL_KMOD_NONE);
	add_key(px, py, 'e', SDL_KMOD_NONE);
	run_loop();
	dump_png("objpaint_e2e_painted");
	smode_dispatch_menu(ITEM_QUIT);
	smode_end();
}

MU_TEST(objpaint_2d_and_3d_strokes_undo_redo_export_and_resume)
{
	VFUNC saved_undoit = vl.undoit;
	Png png;
	int x, y, bad = 0;

	mu_check(begin_frames(3));
	memset(&seen, 0, sizeof(seen));
	memset(e2e_count, 0, sizeof(e2e_count));
	vl.undoit = stack_undo; /* the Home screen's undo, as main() installs it */
	e2e_resuming = false;
	clear_state();
	poc_keep_state = true; /* what this run leaves is the next run's resume */
	run_objpaint(body_e2e);
	poc_keep_state = false;
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.open);
	mu_check(seen.n[0] >= 0);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(1, files);    /* the fresh load: parts.obj */
	mu_assert_int_eq(1, choices); /* export over the originals */
	/* both strokes painted, each in its colour, on the texture */
	mu_assert_int_eq(0, e2e_count[0][0]);
	mu_assert_int_eq(0, e2e_count[0][1]);
	mu_check(e2e_count[1][0] > 0);
	mu_check(e2e_count[1][1] > 0);
	/* both undone: the texture as it was; both redone */
	mu_check(memcmp(e2e_frame[2], e2e_frame[0], sizeof(e2e_frame[0])) == 0);
	mu_check(memcmp(e2e_frame[3], e2e_frame[1], sizeof(e2e_frame[0])) == 0);
	/* the exported texture holds both strokes */
	mu_assert_int_eq(0, read_png(at("a.png"), &png));
	mu_assert_int_eq(poc_w, png.w);
	mu_assert_int_eq(poc_h, png.h);
	for (y = 0; y < poc_h; y++) {
		for (x = 0; x < poc_w; x++) {
			bad += png.pixels[y * png.w + x] != e2e_frame[3][y * 64 + x];
		}
	}
	free(png.pixels);
	mu_assert_int_eq(0, bad);

	/* quit, and the next run resumes the session */
	e2e_resuming = true;
	body_begin = Err_uninit;
	poc_keep_state = true;
	run_objpaint(body_e2e);
	poc_keep_state = false;
	e2e_resuming = false;
	vl.undoit = saved_undoit;
	clear_state();
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(0, files); /* resumed: nothing imported */
	mu_check(memcmp(e2e_frame[4], e2e_frame[1], sizeof(e2e_frame[0])) == 0);
	/* the resumed session shows them: the 2D stroke in the 2D view, the
	 * 3D one in the 3D view */
	mu_check(e2e_view_px[0] > 0);
	mu_check(e2e_view_px[1] > 0);
}

MU_TEST_SUITE(objpaint_paint_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(draw_stroke_on_a_cube_face_changes_the_expected_texels);
	MU_RUN_TEST(a_stroke_over_thin_texels_paints_every_texel_it_covers);
	MU_RUN_TEST(repainting_the_colour_a_pixel_shows_still_paints_the_texels_it_hides);
	MU_RUN_TEST(one_3d_stroke_is_one_undo_step_and_undo_restores_texels_and_views);
	MU_RUN_TEST(box_fill_and_line_tools_bake_through_the_3d_view);
	MU_RUN_TEST(glass_ink_in_3d_reads_the_index_image_and_bakes_fitted_colours);
	MU_RUN_TEST(smear_at_a_silhouette_never_pulls_in_the_gradient);
	MU_RUN_TEST(scrape_ink_is_refused_in_3d_with_a_message);
	MU_RUN_TEST(tile_ink_in_3d_is_refused_or_proven_safe);
	MU_RUN_TEST(colour_pick_over_the_3d_view_returns_the_texel_index);
	MU_RUN_TEST(texel_size_brush_scales_with_distance_and_is_restored_after_the_stroke);
	MU_RUN_TEST(user_texture_mask_blocks_baked_texels);
	MU_RUN_TEST(stroke_on_another_material_is_refused_and_reaches_mode_click);
	MU_RUN_TEST(ring_on_a_sphere_near_the_silhouette_with_limit_off_and_normal_cone);
	MU_RUN_TEST(split_layout_texture_view_updates_at_each_flush);
	MU_RUN_TEST(grid_snaps_in_screen_space_and_cycle_draw_cycles_in_3d);
	MU_RUN_TEST(no_3d_paint_path_reads_the_direct_buffer);
	MU_RUN_TEST(poly_stroke_in_3d_keeps_the_users_poly_file);
	MU_RUN_TEST(stroke_across_a_uv_seam_paints_both_islands_continuously);
	MU_RUN_TEST(each_limit_mode_paints_only_the_permitted_surface_of_a_large_box);
	MU_RUN_TEST(glancing_cutoff_a_face_seen_at_85_degrees_takes_nothing_at_60_it_does);
	MU_RUN_TEST(every_pen_tool_in_3d_changes_only_the_face_and_undoes_byte_for_byte);
	MU_RUN_TEST(an_ink_of_each_class_in_3d_changes_only_the_face_and_undoes_byte_for_byte);
	MU_RUN_TEST(objpaint_3d_stroke_round_trips_through_export);
	MU_RUN_TEST(objpaint_2d_and_3d_strokes_undo_redo_export_and_resume);
	MU_RUN_TEST(objpaint_refused_click_on_another_texture_offers_to_switch_frames);
	MU_RUN_TEST(ref_still_matches_the_window_after_stroke_undo_and_frame_change);
}

int main(void)
{
	MU_RUN_SUITE(objpaint_paint_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
