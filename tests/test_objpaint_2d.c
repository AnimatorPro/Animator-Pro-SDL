/* test_objpaint_2d.c - objpaint.poc, the OBJ painter, in the headless
 * Animator fixture with the real objpaint.poe: main loads the fixture model
 * (tests/objpaint/) into frames and enters the mode; the crop warning, the
 * resume rule and the saved $objpaint.* state; the Model, View and Texture
 * menus; a stroke painted through the texture view and exported.
 *
 * The script's requesters (Qfile, Qchoice, Qquestion, Qtext) are answered by
 * the requester hook (po_set_requester_hook), which also logs what they
 * said.  Sessions run through smode_set_runner and the dispatch functions;
 * the stroke runs through the session's real menu loop with scripted input.
 *
 * With OBJPAINT_PNG_DIR set in the environment the wireframe test writes
 * objpaint_2d_wire.png there: the 2D view of the fixture model with its UV
 * wireframe on. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "errcodes.h"
#include "golden_frame.h"
#include "idriver.h"
#include "inks.h"
#include "input.h"
#include "jfile.h"
#include "jimk.h"
#include "menus.h"
#include "miniz.h"
#include "op_fixture.h"
#include "options.h"
#include "pentools.h"
#include "picdrive.h"
#include "pocolib.h"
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

#ifndef OBJPAINT_POC
#error OBJPAINT_POC must name src/resource/objpaint.poc
#endif

/* objpaint.mu's items. */
#define ITEM_LOAD 101
#define ITEM_EXPORT_ALL 103
#define ITEM_SAVE_FLIC 105
#define ITEM_QUIT 106
#define ITEM_WIREFRAME 201
#define ITEM_NEXT 301
#define ITEM_PREVIOUS 302
#define ITEM_ALPHA 303

#define TEX_W 32
#define TEX_H 24
#define FIXTURE_FRAMES 3
#define WIRE_RGB 0xDCDCDCu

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
	data = (unsigned char*)malloc((size_t)n + 1);
	if (data != NULL) {
		*size = fread(data, 1, (size_t)n, f);
		data[*size] = '\0';
	}
	fclose(f);
	return data;
}

/* The script, its menus, the export include, the module and the fixture
 * model, in the test's directory. */
static int stage(void)
{
	static const char* const fixtures[] = {"quad.obj", "quad.mtl",  "crop.obj", "crop.mtl",
										   "other.obj", "other.mtl", "a.png",   "b.bmp",
										   "c.bmp"};
	char from[1024];
	size_t i;

	if (copy_file(OBJPAINT_POC, at("objpaint.poc")) < 0 ||
		copy_file(OBJPAINT_MU, at("objpaint.mu")) < 0 ||
		(pj_mkdir_utf8(at("objpaint")) != 0 && !pj_folder_exists(at("objpaint"))) ||
		copy_file(OBJPAINT_EXPORT_POC, at("objpaint/export.poc")) < 0 ||
		copy_file(OBJPAINT_POE, at("objpaint.poe")) < 0) {
		return -1;
	}
	for (i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++) {
		snprintf(from, sizeof(from), "%s/%s", OBJPAINT_FIXTURE_DIR, fixtures[i]);
		if (copy_file(from, at(fixtures[i])) < 0) {
			return -1;
		}
	}
	return 0;
}

/*----------------------------------------------------------------------------
 * Global variables
 *--------------------------------------------------------------------------*/

static const char* const state_names[] = {
	"$objpaint.obj",   "$objpaint.count", "$objpaint.size",  "$objpaint.frame",
	"$objpaint.layout", "$objpaint.state", "$objpaint.tex.0", "$objpaint.tex.1",
	"$objpaint.tex.2", "objpaint.save_to", "$objpaint.part"};

static void clear_state(void)
{
	size_t i;

	for (i = 0; i < sizeof(state_names) / sizeof(state_names[0]); i++) {
		po_libglobalv.plGlobalVarDelete((char*)state_names[i]);
	}
}

/* The variable's value, "" if it is not set. */
static const char* gvar(const char* name)
{
	static char value[2048];

	value[0] = '\0';
	if (po_libglobalv.plGlobalVarGet((char*)name, value) < Success) {
		value[0] = '\0';
	}
	return value;
}

static bool ends_with(const char* s, const char* tail)
{
	size_t n = strlen(s);
	size_t m = strlen(tail);

	return n >= m && strcmp(s + n - m, tail) == 0;
}

/*----------------------------------------------------------------------------
 * The requester hook: scripted answers, and a log of what was asked
 *--------------------------------------------------------------------------*/

typedef struct {
	int kind;
	int answer;
	char path[1024];   /* for PO_REQ_FILE and PO_REQ_STRING */
	int width, height; /* for PO_REQ_SIZE */
} Answer;

static Answer answers[16];
static int answer_count;
static int answer_ix;
static char asked[16384];            /* "<kind>: <text>\n" per request */
static int asked_n[PO_REQ_SIZE + 1]; /* requests of each kind */
static int size_asked[4];            /* the last PO_REQ_SIZE: width, height, min, max */
static int unexpected;               /* requests with no answer left, or of another kind */
static char choice_buttons[256];

static void expect(int kind, int answer, const char* path)
{
	Answer* a;

	if (answer_count >= (int)(sizeof(answers) / sizeof(answers[0]))) {
		return;
	}
	a = &answers[answer_count++];
	a->kind = kind;
	a->answer = answer;
	snprintf(a->path, sizeof(a->path), "%s", path != NULL ? path : "");
}

/* A Qsize answer: 1 chosen as width x height, 0 cancelled. */
static void expect_size(int answer, int width, int height)
{
	expect(PO_REQ_SIZE, answer, NULL);
	answers[answer_count - 1].width = width;
	answers[answer_count - 1].height = height;
}

static int hook(const Po_request* req, void* data)
{
	static const char* const kinds[] = {"text", "choice", "question", "file",   "menu",
										"list", "color",  "number",   "string", "size"};
	size_t n = strlen(asked);
	int i;

	(void)data;
	snprintf(asked + n, sizeof(asked) - n, "%s: %s\n", kinds[req->kind], req->text);
	asked_n[req->kind]++;
	if (req->kind == PO_REQ_CHOICE) {
		choice_buttons[0] = '\0';
		for (i = 0; i < req->count; i++) {
			n = strlen(choice_buttons);
			snprintf(choice_buttons + n, sizeof(choice_buttons) - n, "%s|", req->buttons[i]);
		}
	}
	if (req->kind == PO_REQ_TEXT) {
		return 1; /* a message: closed */
	}
	if (req->kind == PO_REQ_SIZE) {
		size_asked[0] = *req->number;
		size_asked[1] = *req->number2;
		size_asked[2] = req->min;
		size_asked[3] = req->max;
	}
	if (answer_ix >= answer_count || answers[answer_ix].kind != req->kind) {
		++unexpected;
		return 0;
	}
	if ((req->kind == PO_REQ_FILE || req->kind == PO_REQ_STRING) &&
		answers[answer_ix].answer != 0) {
		snprintf(req->path, (size_t)req->path_size, "%s", answers[answer_ix].path);
	}
	if (req->kind == PO_REQ_SIZE && answers[answer_ix].answer != 0) {
		*req->number = answers[answer_ix].width;
		*req->number2 = answers[answer_ix].height;
	}
	return answers[answer_ix++].answer;
}

static void reset_answers(void)
{
	answer_count = 0;
	answer_ix = 0;
	asked[0] = '\0';
	memset(asked_n, 0, sizeof(asked_n));
	memset(size_asked, 0, sizeof(size_asked));
	unexpected = 0;
	choice_buttons[0] = '\0';
}

/*----------------------------------------------------------------------------
 * Scripted input, for the stroke through the real menu loop
 *--------------------------------------------------------------------------*/

typedef struct {
	SHORT x, y;
	LONG buttons;
	USHORT key;
} Step;

static Step steps[128];
static int step_count;
static int step_ix;
static int tail_polls;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver step_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static bool driver_installed;

/* The steps, then Escape while the session is idle so the loop ends. */
static Errcode step_input(Idriver* idr)
{
	idr->buttons = 0;
	idr->key_code = 0;
	SDL_SetModState(SDL_KMOD_NONE);
	if (step_ix < step_count) {
		const Step* s = &steps[step_ix++];

		drv_pos[0] = s->x;
		drv_pos[1] = s->y;
		idr->buttons = s->buttons;
		idr->key_code = s->key;
		return Success;
	}
	++tail_polls;
	if (smode_active() && !smode_closing() && !smode_in_callback() && (tail_polls & 1) != 0) {
		idr->key_code = ESCKEY;
	}
	return Success;
}

static Idr_library step_lib = {NULL, NULL, step_input, NULL};

static void add_step(int x, int y, LONG buttons, USHORT key)
{
	if (step_count < (int)(sizeof(steps) / sizeof(steps[0]))) {
		steps[step_count].x = (SHORT)x;
		steps[step_count].y = (SHORT)y;
		steps[step_count].buttons = buttons;
		steps[step_count].key = key;
		++step_count;
	}
}

static void add_key(int x, int y, USHORT key)
{
	add_step(x, y, 0, key);
	add_step(x, y, 0, 0);
	add_step(x, y, 0, 0);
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
	driver_installed = false;
}

/*----------------------------------------------------------------------------
 * Running objpaint.poc
 *--------------------------------------------------------------------------*/

typedef void (*Session_body)(PocoActivation* activation, int session);

static Session_body session_body;
static PocoActivation* act;
static int sessions;
static Pentool* saved_ptool;

/* Outside a session errors go to stderr (quiet), so a broken script ends
 * the test instead of waiting on an error box; a session needs the input
 * screen for its menus. */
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

/* The painter starts with no model when the flic holds none: a test that
 * loads one has the first session pick Model > Load Model (its Qfile
 * answer queued), which restarts main with the path. */
static bool load_first;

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

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	if (load_first) {
		load_first = false;
		if (load_from_empty_session(activation)) {
			return Success;
		}
	}
	act = activation;
	set_quiet(false);
	session_body(activation, sessions++);
	set_quiet(true);
	act = NULL;
	return Success;
}

static int never_abort(void* data)
{
	(void)data;
	return 0;
}

/* The picture drivers the app registers at start-up; the fixture does
 * not. */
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

/* Run objpaint.poc as the Poco menu runs a script; each session it opens is
 * handed to body. */
static Errcode run_objpaint(Session_body body)
{
	sessions = 0;
	session_body = body;
	smode_set_runner(run_body, NULL);
	smode_set_abort_check(never_abort, NULL);
	po_set_requester_hook(hook, NULL);
	add_picture_drivers();
	return qrun_pocofile((char*)at("objpaint.poc"), false);
}

/* A one-off script, outside the painter. */
static Errcode run_script(const char* body)
{
	FILE* f = fopen(at("once.poc"), "w");

	if (f == NULL) {
		return Err_create;
	}
	fprintf(f, "int main()\n{\n%s\nreturn 0;\n}\n", body);
	fclose(f);
	return qrun_pocofile((char*)at("once.poc"), false);
}

static void test_setup(void)
{
	load_first = false;
	step_count = 0;
	saved_ptool = NULL;
	reset_answers();
}

static void test_teardown(void)
{
	remove_driver();
	if (saved_ptool != NULL) {
		vl.ptool = saved_ptool;
		saved_ptool = NULL;
	}
	po_set_requester_hook(NULL, NULL);
	smode_set_runner(NULL, NULL);
	set_quiet(false);
	smode_set_abort_check(NULL, NULL);
	clear_state();
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(FIXTURE_FRAMES) < Success) {
		return 0;
	}
	/* loud: the session's menu loop needs the input screen */
	if (undo_init() < Success) {
		return 0;
	}
	undo_clear_all();
	undo_fixture_draw_pattern(5);
	clear_state();
	set_quiet(true);
	return stage() == 0;
}

/*----------------------------------------------------------------------------
 * Looking at a session
 *--------------------------------------------------------------------------*/

static struct {
	Errcode begin[4];
	Errcode end[4];
	bool ok[16];
	int n[16];
	char status[4][256];
} seen;

static Pull* find_item(SHORT id)
{
	Menuhdr* pull = smode_pull();
	Pull* p;
	Pull* ip;

	if (pull == NULL) {
		return NULL;
	}
	for (p = pull->mbs; p != NULL; p = p->next) {
		for (ip = p->children->children; ip != NULL; ip = ip->next) {
			if (ip->id == id) {
				return ip;
			}
		}
	}
	return NULL;
}

/* The item's check mark, as the pull-down would show it now. */
static bool checked(SHORT id)
{
	Pull* item;

	smode_apply_pull_state();
	item = find_item(id);
	return item != NULL && ((char*)item->data)[0] == '*';
}

/* Pixels of the texture view's true-colour picture equal to rgb. */
static int view_count(uint32_t rgb)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w = smode_view_wndo(SMODE_VIEW_TEXTURE);
	int i, n = 0;

	smode_drain();
	if (w == NULL || smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) < Success) {
		return -1;
	}
	for (i = 0; i < w->width * w->height; i++) {
		n += (direct[i] & 0xFFFFFFu) == rgb;
	}
	return n;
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

/* Frame ix's pixels are the fixture texture's indices and palette. */
static bool frame_is_fixture(int ix)
{
	int x, y, i;

	undo_fixture_seek(ix);
	if (vb.pencel->width != TEX_W || vb.pencel->height != TEX_H) {
		return false;
	}
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			if ((int)pj_get_dot(vb.pencel, x, y) != op_fixture_bmp_index(x, y)) {
				return false;
			}
		}
	}
	for (i = 0; i < 16; i++) {
		const Rgb3* c = &vb.pencel->cmap->ctab[i];
		unsigned long rgb = ((unsigned long)c->r << 16) | ((unsigned long)c->g << 8) | c->b;

		if (rgb != op_fixture_bmp_pal(i)) {
			return false;
		}
	}
	return true;
}

/* Begin, record, quit. */
static void body_load(PocoActivation* activation, int session)
{
	(void)activation;
	seen.begin[session] = smode_begin(activation);
	seen.n[0] = smode_layout();
	seen.ok[0] = smode_view_ops() != NULL; /* ObjViewAttach in mode_enter */
	seen.ok[1] = smode_view_wndo(SMODE_VIEW_TEXTURE) != NULL;
	seen.n[1] = vs.frame_ix;
	snprintf(seen.status[session], sizeof(seen.status[0]), "%s", smode_panel_status());
	seen.ok[2] = checked(ITEM_WIREFRAME);
	smode_dispatch_menu(ITEM_QUIT);
	seen.ok[3] = smode_closing();
	seen.end[session] = smode_end();
}

/* The quad's model: Model > Load Model's Qfile, then the flic replaced. */
static void expect_fresh_quad(void)
{
	load_first = true;
	expect(PO_REQ_FILE, 1, at("quad.obj"));
	expect(PO_REQ_QUESTION, 1, NULL);
}

/*----------------------------------------------------------------------------
 * Tests
 *--------------------------------------------------------------------------*/

MU_TEST(objpaint_main_loads_fixture_model_and_enters_the_mode)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	run_objpaint(body_load);
	mu_assert_int_eq(1, sessions);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(2, answer_ix);
	mu_assert_int_eq(0, asked_n[PO_REQ_CHOICE]); /* nothing cropped */
	mu_check(strstr(asked, "question: Replace the current flic with the 2 textures of quad.obj "
						   "(32x24)?") != NULL);
	mu_assert_int_eq(SMODE_LAYOUT_TEXTURE, seen.n[0]);
	mu_check(seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_check(seen.ok[2]); /* the wireframe is on */
	mu_assert_int_eq(0, seen.n[1]);
	mu_check(strstr(seen.status[0], "quad.obj") != NULL);
	mu_check(strstr(seen.status[0], "texture 1 of 2") != NULL);
	mu_check(strstr(seen.status[0], "a.png") != NULL);
	mu_check(seen.ok[3]);
	mu_assert_int_eq(Success, seen.end[0]);
	mu_check(!smode_active());
	/* one frame per texture, at the texture size, each the texture */
	mu_assert_int_eq(2, undo_fixture_frame_count());
	mu_check(frame_is_fixture(0));
	mu_check(frame_is_fixture(1));
}

MU_TEST(objpaint_starts_with_no_model_and_asks_nothing)
{
	unsigned long before;

	mu_check(begin());
	before = undo_fixture_checksum();
	memset(&seen, 0, sizeof(seen));
	run_objpaint(body_load);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(0, answer_ix);
	mu_check(asked[0] == '\0'); /* not a requester */
	mu_assert_int_eq(1, sessions);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(SMODE_LAYOUT_TEXTURE, seen.n[0]);
	mu_check(!seen.ok[0]); /* the module is not attached */
	mu_check(seen.ok[1]);  /* the 2D view shows the flic */
	mu_check(strstr(seen.status[0], "No model") != NULL);
	mu_check(seen.ok[3]);
	mu_assert_int_eq(Success, seen.end[0]);
	/* the flic and the saved state as they were */
	mu_check(undo_fixture_checksum() == before);
	mu_assert_int_eq(FIXTURE_FRAMES, undo_fixture_frame_count());
	mu_assert_string_eq("", gvar("$objpaint.obj"));
}

/* A model with UVs and no material: no texture to paint on. */
static const char notex_obj[] =
	"v 0 0 0\nv 1 0 0\nv 1 1 0\n"
	"vt 0 0\nvt 1 0\nvt 1 1\n"
	"f 1/1 2/2 3/3\n";

MU_TEST(objpaint_blank_texture_size_is_the_size_panel)
{
	FILE* f;

	mu_check(begin());
	f = fopen(at("notex.obj"), "w");
	mu_check(f != NULL);
	if (f == NULL) {
		return;
	}
	fputs(notex_obj, f);
	fclose(f);
	memset(&seen, 0, sizeof(seen));
	load_first = true;
	expect(PO_REQ_FILE, 1, at("notex.obj"));
	expect(PO_REQ_CHOICE, 2, NULL);   /* Blank Texture */
	expect_size(1, 40, 20);           /* width and height on one panel */
	expect(PO_REQ_QUESTION, 1, NULL); /* replace the flic */
	run_objpaint(body_load);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(4, answer_ix);
	mu_assert_int_eq(1, asked_n[PO_REQ_SIZE]);
	mu_assert_int_eq(0, asked_n[PO_REQ_STRING]);
	mu_assert_int_eq(0, asked_n[PO_REQ_NUMBER]);
	mu_check(strstr(asked, "size: New texture size") != NULL);
	/* it starts at 256 x 256, and takes 1 .. 4096 */
	mu_assert_int_eq(256, size_asked[0]);
	mu_assert_int_eq(256, size_asked[1]);
	mu_assert_int_eq(1, size_asked[2]);
	mu_assert_int_eq(4096, size_asked[3]);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(40, vb.pencel->width);
	mu_assert_int_eq(20, vb.pencel->height);
	/* blank is black */
	mu_assert_int_eq(0, (int)pj_get_dot(vb.pencel, 5, 5));
	mu_check(vb.pencel->cmap->ctab[0].r == 0 && vb.pencel->cmap->ctab[0].g == 0 &&
			 vb.pencel->cmap->ctab[0].b == 0);

	/* an answer past 4096 is held to it */
	reset_answers();
	memset(&seen, 0, sizeof(seen));
	clear_state();
	load_first = true;
	expect(PO_REQ_FILE, 1, at("notex.obj"));
	expect(PO_REQ_CHOICE, 2, NULL);
	expect_size(1, 16, 5000);
	expect(PO_REQ_QUESTION, 1, NULL);
	run_objpaint(body_load);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(16, vb.pencel->width);
	mu_assert_int_eq(4096, vb.pencel->height);

	/* cancelling the size panel cancels the load */
	reset_answers();
	memset(&seen, 0, sizeof(seen));
	clear_state();
	load_first = true;
	expect(PO_REQ_FILE, 1, at("notex.obj"));
	expect(PO_REQ_CHOICE, 2, NULL);
	expect_size(0, 0, 0);
	run_objpaint(body_load);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(3, answer_ix);
	mu_assert_int_eq(0, asked_n[PO_REQ_QUESTION]);
}

MU_TEST(objpaint_load_keeps_the_users_picture_settings_across_the_reset)
{
	/* ResizeReset alone puts the alpha setting and the colour back */
	mu_check(begin());
	vs.pic_write_alpha = PIC_IO_WRITE_ALPHA;
	vs.ccolor = 77;
	mu_check(run_script("ResizeReset(40, 30);") >= Success);
	mu_check(vs.pic_write_alpha != PIC_IO_WRITE_ALPHA || vs.ccolor != 77);
	mu_assert_int_eq(PIC_IO_NO_ALPHA, vs.pic_write_alpha);

	/* the painter's load keeps them */
	vs.pic_write_alpha = PIC_IO_WRITE_ALPHA;
	vs.ccolor = 77;
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	run_objpaint(body_load);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(TEX_W, vb.pencel->width);
	mu_assert_int_eq(PIC_IO_WRITE_ALPHA, vs.pic_write_alpha);
	mu_assert_int_eq(77, vs.ccolor);
	vs.pic_write_alpha = PIC_IO_NO_ALPHA;
}

MU_TEST(objpaint_crop_warning_is_shown_and_cancel_loads_nothing)
{
	unsigned long before;

	mu_check(begin());
	before = undo_fixture_checksum();
	memset(&seen, 0, sizeof(seen));
	load_first = true;
	expect(PO_REQ_FILE, 1, at("crop.obj"));
	expect(PO_REQ_CHOICE, 2, NULL); /* Cancel */
	run_objpaint(body_load);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(2, answer_ix);
	/* the warning: which file, its size and the new one, what it means */
	mu_check(strstr(asked, "choice: A flic has one size, so these textures will be cropped to "
						   "32x24") != NULL);
	mu_check(strstr(asked, "\nc.bmp: 32x40 to 32x24\n") != NULL);
	mu_check(strstr(asked, "a.png:") == NULL);
	mu_check(strstr(asked, "no longer land on the same parts of the image") != NULL);
	mu_assert_string_eq("Continue|Cancel|", choice_buttons);
	/* and nothing happened: the painter, with no model */
	mu_assert_int_eq(0, asked_n[PO_REQ_QUESTION]);
	mu_assert_int_eq(1, sessions);
	mu_check(!seen.ok[0]); /* no view ops: the module is not attached */
	mu_check(strstr(seen.status[0], "No model") != NULL);
	mu_assert_int_eq(FIXTURE_FRAMES, undo_fixture_frame_count());
	mu_assert_int_eq(UNDO_FIXTURE_WIDTH, vb.pencel->width);
	mu_check(undo_fixture_checksum() == before);
	mu_assert_string_eq("", gvar("$objpaint.obj"));

	/* Continue loads it, cropped */
	reset_answers();
	load_first = true;
	expect(PO_REQ_FILE, 1, at("crop.obj"));
	expect(PO_REQ_CHOICE, 1, NULL);
	expect(PO_REQ_QUESTION, 1, NULL);
	run_objpaint(body_load);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(1, sessions);
	mu_assert_int_eq(2, undo_fixture_frame_count());
	mu_assert_int_eq(TEX_W, vb.pencel->width);
	mu_assert_int_eq(TEX_H, vb.pencel->height);
	mu_check(strstr(gvar("$objpaint.tex.1"), "0 0 1 32 40 ") == gvar("$objpaint.tex.1"));
}

/* Session one: to texture 2, alpha on, a dot painted, quit. */
static void body_paint_and_quit(PocoActivation* activation, int session)
{
	seen.begin[session] = smode_begin(activation);
	smode_dispatch_menu(ITEM_NEXT);
	smode_dispatch_menu(ITEM_ALPHA);
	pj_put_dot(vb.pencel, 15, 3, 3);
	dirty_frame = 1;
	seen.n[session] = vs.frame_ix;
	smode_dispatch_menu(ITEM_QUIT);
	seen.end[session] = smode_end();
}

/* A later session: what it opened on. */
static void body_look(PocoActivation* activation, int session)
{
	seen.begin[session] = smode_begin(activation);
	seen.n[session] = vs.frame_ix;
	seen.n[4 + session] = (int)pj_get_dot(vb.pencel, 3, 3);
	seen.ok[session] = checked(ITEM_ALPHA);
	snprintf(seen.status[session], sizeof(seen.status[0]), "%s", smode_panel_status());
	smode_dispatch_menu(ITEM_QUIT);
	seen.end[session] = smode_end();
}

MU_TEST(objpaint_state_is_written_at_exit_and_resume_skips_the_import)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	run_objpaint(body_paint_and_quit);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(1, seen.n[0]);
	/* the state mode_exit left */
	mu_check(ends_with(gvar("$objpaint.obj"), "/quad.obj"));
	mu_assert_string_eq("2", gvar("$objpaint.count"));
	mu_assert_string_eq("32 24", gvar("$objpaint.size"));
	mu_assert_string_eq("1", gvar("$objpaint.frame"));
	mu_assert_string_eq("1", gvar("$objpaint.layout"));
	mu_check(strncmp(gvar("$objpaint.tex.0"), "0 0 0 0 0 ", 10) == 0);
	mu_check(ends_with(gvar("$objpaint.tex.0"), "/a.png"));
	mu_check(strncmp(gvar("$objpaint.tex.1"), "0 1 0 0 0 ", 10) == 0); /* alpha on */
	mu_check(ends_with(gvar("$objpaint.tex.1"), "/b.bmp"));
	mu_assert_string_eq("", gvar("$objpaint.tex.2"));
	mu_assert_string_eq(
		"wire=1 wire_rgb=dcdcdc dot_rgb=ff0000 surround_rgb=000000 "
		"backfaces=0 affine=0 grad_top=87ceeb grad_bottom=0047ab up_y=0 "
		"isolate=0 active_wire_rgb=ffffff paint_backfaces=0 glancing=80 "
		"seam_padding=1 limit=0 limit_angle=45 limit_dist=2 limit_connected=-1 "
		"texel_brush=0",
		gvar("$objpaint.state"));

	/* the next run: straight back to it, nothing asked, no import */
	reset_answers();
	run_objpaint(body_look);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(0, answer_ix);
	mu_assert_int_eq(0, asked_n[PO_REQ_QUESTION]);
	mu_assert_int_eq(0, asked_n[PO_REQ_FILE]);
	mu_check(strstr(asked, "Replace") == NULL);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(1, seen.n[0]);   /* the saved frame */
	mu_assert_int_eq(15, seen.n[4]);  /* the dot is still there */
	mu_check(seen.ok[0]);             /* the texture's alpha came back */
	mu_check(strstr(seen.status[0], "texture 2 of 2  b.bmp") != NULL);
	mu_assert_int_eq(2, undo_fixture_frame_count());
}

MU_TEST(objpaint_resume_is_refused_when_flic_size_or_frame_count_differs)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	run_objpaint(body_paint_and_quit);
	mu_assert_int_eq(Success, seen.begin[0]);

	/* a frame more: the flic is no longer the model's textures.  The
	 * painter opens with no model, asks nothing and changes nothing, and
	 * the saved state stays for the model */
	mu_check(run_script("SetFrameCount(3);") >= Success);
	reset_answers();
	run_objpaint(body_look);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(0, answer_ix);
	mu_assert_int_eq(0, asked_n[PO_REQ_QUESTION]);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_check(strstr(seen.status[0], "No model") != NULL);
	mu_assert_int_eq(3, undo_fixture_frame_count());
	mu_check(ends_with(gvar("$objpaint.obj"), "/quad.obj"));
	mu_assert_string_eq("2", gvar("$objpaint.count"));

	/* another size, the same frame count: the same */
	mu_check(run_script("ResizeReset(30, 24); SetFrameCount(2);") >= Success);
	mu_assert_int_eq(2, undo_fixture_frame_count());
	reset_answers();
	run_objpaint(body_look);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(0, asked_n[PO_REQ_QUESTION]);
	mu_check(strstr(seen.status[0], "No model") != NULL);
	mu_assert_int_eq(30, vb.pencel->width);
	mu_assert_string_eq("32 24", gvar("$objpaint.size"));
}

/* Session one picks Model > Load Model...; session two is the new model. */
static void body_load_item(PocoActivation* activation, int session)
{
	if (session > 1) {
		return;
	}
	seen.begin[session] = smode_begin(activation);
	if (session == 0) {
		smode_dispatch_menu(ITEM_LOAD);
		seen.ok[0] = smode_closing();
	} else {
		snprintf(seen.status[1], sizeof(seen.status[0]), "%s", smode_panel_status());
		seen.n[2] = undo_fixture_frame_count();
		smode_dispatch_menu(ITEM_QUIT);
	}
	seen.end[session] = smode_end();
}

MU_TEST(objpaint_load_model_item_restarts_main_with_the_chosen_path)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	expect(PO_REQ_FILE, 1, at("other.obj")); /* Load Model... */
	expect(PO_REQ_QUESTION, 1, NULL);        /* replace the flic */
	run_objpaint(body_load_item);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(4, answer_ix);
	mu_assert_int_eq(2, sessions);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_check(seen.ok[0]); /* the item closed the session */
	mu_assert_int_eq(Success, seen.begin[1]);
	/* main ran again with the path: it asked for no model itself */
	mu_assert_int_eq(2, asked_n[PO_REQ_FILE]);
	mu_check(strstr(asked, "question: Replace the current flic with the 1 textures of other.obj")
			 != NULL);
	mu_check(strstr(seen.status[1], "other.obj") != NULL);
	mu_check(strstr(seen.status[1], "texture 1 of 1  b.bmp") != NULL);
	mu_assert_int_eq(1, seen.n[2]);
	mu_check(ends_with(gvar("$objpaint.obj"), "/other.obj"));
	mu_assert_string_eq("1", gvar("$objpaint.count"));
}

static void body_texture_menu(PocoActivation* activation, int session)
{
	seen.begin[session] = smode_begin(activation);
	seen.n[0] = vs.frame_ix;
	seen.ok[0] = checked(ITEM_ALPHA);
	smode_dispatch_menu(ITEM_ALPHA); /* texture 1's alpha on */
	seen.ok[1] = checked(ITEM_ALPHA);
	smode_dispatch_menu(ITEM_NEXT);
	seen.n[1] = vs.frame_ix;
	seen.ok[2] = checked(ITEM_ALPHA);
	snprintf(seen.status[0], sizeof(seen.status[0]), "%s", smode_panel_status());
	smode_dispatch_menu(ITEM_NEXT); /* wraps */
	seen.n[2] = vs.frame_ix;
	seen.ok[3] = checked(ITEM_ALPHA);
	smode_dispatch_menu(ITEM_PREVIOUS); /* wraps back */
	seen.n[3] = vs.frame_ix;
	seen.ok[4] = checked(ITEM_ALPHA);
	smode_dispatch_menu(ITEM_PREVIOUS);
	seen.n[4] = vs.frame_ix;
	seen.ok[5] = checked(ITEM_ALPHA);
	smode_dispatch_menu(ITEM_QUIT);
	seen.end[session] = smode_end();
}

MU_TEST(objpaint_texture_next_previous_step_frames_and_update_alpha_checkmark)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	run_objpaint(body_texture_menu);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(0, seen.n[0]);
	mu_check(!seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_assert_int_eq(1, seen.n[1]);
	mu_check(!seen.ok[2]); /* texture 2 has none */
	mu_check(strstr(seen.status[0], "texture 2 of 2  b.bmp") != NULL);
	mu_assert_int_eq(0, seen.n[2]);
	mu_check(seen.ok[3]);
	mu_assert_int_eq(1, seen.n[3]);
	mu_check(!seen.ok[4]);
	mu_assert_int_eq(0, seen.n[4]);
	mu_check(seen.ok[5]);
	mu_check(strncmp(gvar("$objpaint.tex.0"), "0 1 ", 4) == 0);
}

static void body_wireframe(PocoActivation* activation, int session)
{
	bool used = false;

	seen.begin[session] = smode_begin(activation);
	smode_set_texture_zoom(4, 0, 0);
	seen.n[0] = view_count(WIRE_RGB);
	seen.ok[0] = checked(ITEM_WIREFRAME);
	dump_png("objpaint_2d_wire");
	smode_dispatch_menu(ITEM_WIREFRAME);
	seen.n[1] = view_count(WIRE_RGB);
	seen.ok[1] = checked(ITEM_WIREFRAME);
	seen.ok[2] = smode_panel_button_on(3);
	smode_dispatch_menu(ITEM_WIREFRAME);
	seen.n[2] = view_count(WIRE_RGB);
	seen.ok[3] = checked(ITEM_WIREFRAME);
	/* W does the same */
	smode_dispatch_key('w', 0, &used);
	seen.ok[4] = used;
	seen.n[3] = view_count(WIRE_RGB);
	seen.ok[5] = checked(ITEM_WIREFRAME);
	smode_dispatch_menu(ITEM_QUIT);
	seen.end[session] = smode_end();
}

MU_TEST(objpaint_wireframe_item_toggles_the_overlay_and_its_checkmark)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	run_objpaint(body_wireframe);
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_check(seen.n[0] > 0); /* UV edges over the texture */
	mu_check(seen.ok[0]);
	mu_assert_int_eq(0, seen.n[1]);
	mu_check(!seen.ok[1]);
	mu_check(!seen.ok[2]);
	mu_assert_int_eq(seen.n[0], seen.n[2]);
	mu_check(seen.ok[3]);
	mu_check(seen.ok[4]);
	mu_assert_int_eq(0, seen.n[3]);
	mu_check(!seen.ok[5]);
	mu_assert_string_eq(
		"wire=0 wire_rgb=dcdcdc dot_rgb=ff0000 surround_rgb=000000 "
		"backfaces=0 affine=0 grad_top=87ceeb grad_bottom=0047ab up_y=0 "
		"isolate=0 active_wire_rgb=ffffff paint_backfaces=0 glancing=80 "
		"seam_padding=1 limit=0 limit_angle=45 limit_dist=2 limit_connected=-1 "
		"texel_brush=0",
		gvar("$objpaint.state"));
}

/*------------------------------------------------------ paint and export */

typedef struct {
	int w, h, colors;
	unsigned char pal[256][3];
	unsigned char* pixels;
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
		} else if (memcmp(type, "PLTE", 4) == 0) {
			png->colors = (int)(len / 3);
			memcpy(png->pal, body, len <= 768 ? len : 768);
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
		memcpy(png->pixels + (size_t)y * (size_t)png->w,
			   raw + (size_t)y * (size_t)(png->w + 1) + 1, (size_t)png->w);
	}
	mz_free(raw);
	return png->pixels != NULL ? 0 : -1;
}

#define STROKE_COLOUR 9
#define STROKE_ROW 10

static Pixel painted[TEX_W * TEX_H];

/* Screen point of texel tx, ty at the texture view's zoom. */
static void texel_point(int tx, int ty, int* x, int* y)
{
	Rectangle* box = zoom_box_rect_for_test();
	Wndo* w = smode_view_wndo(SMODE_VIEW_TEXTURE);

	*x = w->behind.x + box->x + (tx - vl.zrect.x) * vs.zoomscale + 1;
	*y = w->behind.y + box->y + (ty - vl.zrect.y) * vs.zoomscale + 1;
}

static void body_paint_export(PocoActivation* activation, int session)
{
	Pentool* pt;
	int i, x, y, x0, y0;

	seen.begin[session] = smode_begin(activation);
	if (seen.begin[session] < Success || smode_view_wndo(SMODE_VIEW_TEXTURE) == NULL) {
		return;
	}
	smode_set_texture_zoom(4, 0, 0);
	/* the Draw tool, opaque, a one-pixel pen */
	saved_ptool = vl.ptool;
	pt = id_find_option(ptool_list, DRAW_PTOOL);
	if (pt != NULL) {
		vl.ptool = pt;
	}
	id_set_curink(opq_INKID);
	vs.ccolor = STROKE_COLOUR;
	vs.use_brush = 0;
	vs.use_grid = 0;
	vs.use_mask = 0;
	vs.make_mask = 0;
	vs.multi = 0;
	set_render_clip(NULL);
	/* a stroke along a texel row, from 4 to 20 */
	texel_point(4, STROKE_ROW, &x0, &y0);
	add_step(x0, y0, 0, 0);
	for (i = 4; i <= 20; i += 2) {
		texel_point(i, STROKE_ROW, &x, &y);
		add_step(x, y, MBPEN, 0);
	}
	add_step(x, y, 0, 0);
	add_step(x, y, 0, 0);
	/* Model > Export Textures..., from the keyboard */
	add_key(x, y, 'm');
	add_key(x, y, 'e');
	install_driver(x0, y0);
	seen.n[0] = smode_menu_loop();
	remove_driver();
	seen.n[1] = vs.frame_ix;
	seen.end[session] = smode_end();
}

MU_TEST(objpaint_paint_in_uv_view_then_export_round_trips_the_stroke)
{
	Png png;
	int x, y, bad = 0, stroke = 0, i, bad_pal = 0;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	expect(PO_REQ_CHOICE, 1, NULL);   /* over the originals */
	expect(PO_REQ_QUESTION, 1, NULL); /* the files to be written */
	run_objpaint(body_paint_export);
	if (saved_ptool != NULL) {
		vl.ptool = saved_ptool;
		saved_ptool = NULL;
	}
	mu_assert_int_eq(Success, seen.begin[0]);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(4, answer_ix);
	mu_check(strstr(asked, "choice: Export the textures where?") != NULL);
	mu_check(strstr(asked, "/a.png\n") != NULL);
	mu_check(strstr(asked, "/b.bmp\n") != NULL);
	mu_assert_int_eq(0, seen.n[1]);

	/* the frame as painted */
	undo_fixture_seek(0);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			painted[y * TEX_W + x] = (Pixel)pj_get_dot(vb.pencel, x, y);
		}
	}
	for (x = 4; x <= 20; x++) {
		stroke += painted[STROKE_ROW * TEX_W + x] == STROKE_COLOUR;
	}
	mu_assert_int_eq(17, stroke);
	mu_check(op_fixture_bmp_index(5, STROKE_ROW) != STROKE_COLOUR);

	/* a.png is that frame, pixels and palette */
	mu_assert_int_eq(0, read_png(at("a.png"), &png));
	mu_assert_int_eq(TEX_W, png.w);
	mu_assert_int_eq(TEX_H, png.h);
	for (i = 0; i < TEX_W * TEX_H; i++) {
		bad += png.pixels[i] != painted[i];
	}
	for (i = 0; i < 16; i++) {
		bad_pal += png.pal[i][0] != vb.pencel->cmap->ctab[i].r ||
				   png.pal[i][1] != vb.pencel->cmap->ctab[i].g ||
				   png.pal[i][2] != vb.pencel->cmap->ctab[i].b;
	}
	mu_assert_int_eq(0, bad);
	mu_assert_int_eq(0, bad_pal);

	/* against the original a.png: only the stroke's texels changed, and
	 * the original's palette entries are kept in order */
	{
		Png orig;
		int changed = 0, wrong = 0;

		mu_assert_int_eq(0, read_png(OBJPAINT_FIXTURE_DIR "/a.png", &orig));
		mu_assert_int_eq(orig.w, png.w);
		mu_assert_int_eq(orig.h, png.h);
		for (y = 0; y < TEX_H; y++) {
			for (x = 0; x < TEX_W; x++) {
				bool on_stroke = y == STROKE_ROW && x >= 4 && x <= 20;
				int want = on_stroke ? STROKE_COLOUR : orig.pixels[y * TEX_W + x];

				changed += png.pixels[y * TEX_W + x] != orig.pixels[y * TEX_W + x];
				wrong += png.pixels[y * TEX_W + x] != want;
			}
		}
		mu_assert_int_eq(0, wrong);
		mu_check(changed > 0);
		/* the frame's palette is 256 entries; the original's come first */
		mu_check(png.colors >= orig.colors);
		mu_check(memcmp(orig.pal, png.pal, (size_t)orig.colors * 3) == 0);
		free(orig.pixels);
	}
	free(png.pixels);
}

/* Session one picks Model > Save Flic...; session two is the painter back. */
static void body_save_flic(PocoActivation* activation, int session)
{
	if (session > 1) {
		return;
	}
	seen.begin[session] = smode_begin(activation);
	if (session == 0) {
		smode_dispatch_menu(ITEM_NEXT);
		smode_dispatch_menu(ITEM_SAVE_FLIC);
		seen.ok[0] = smode_closing();
	} else {
		seen.n[1] = vs.frame_ix;
		snprintf(seen.status[1], sizeof(seen.status[0]), "%s", smode_panel_status());
		smode_dispatch_menu(ITEM_QUIT);
	}
	seen.end[session] = smode_end();
}

MU_TEST(objpaint_save_flic_item_saves_outside_the_mode_and_comes_back)
{
	unsigned long sums[2];

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	expect_fresh_quad();
	expect(PO_REQ_FILE, 1, at("painted.flc"));
	run_objpaint(body_save_flic);
	mu_assert_int_eq(0, unexpected);
	mu_assert_int_eq(3, answer_ix);
	mu_assert_int_eq(2, sessions);
	mu_check(seen.ok[0]);
	mu_assert_int_eq(Success, seen.begin[1]);
	mu_assert_int_eq(0, asked_n[PO_REQ_QUESTION] - 1); /* no resume question */
	mu_assert_int_eq(1, seen.n[1]);                    /* back on the frame it left */
	mu_check(strstr(seen.status[1], "texture 2 of 2") != NULL);
	mu_assert_int_eq(2, undo_fixture_flic_frames(at("painted.flc"), sums, 2));
	mu_check(frame_is_fixture(0));
}

MU_TEST_SUITE(objpaint_2d_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(objpaint_main_loads_fixture_model_and_enters_the_mode);
	MU_RUN_TEST(objpaint_starts_with_no_model_and_asks_nothing);
	MU_RUN_TEST(objpaint_blank_texture_size_is_the_size_panel);
	MU_RUN_TEST(objpaint_load_keeps_the_users_picture_settings_across_the_reset);
	MU_RUN_TEST(objpaint_crop_warning_is_shown_and_cancel_loads_nothing);
	MU_RUN_TEST(objpaint_state_is_written_at_exit_and_resume_skips_the_import);
	MU_RUN_TEST(objpaint_resume_is_refused_when_flic_size_or_frame_count_differs);
	MU_RUN_TEST(objpaint_load_model_item_restarts_main_with_the_chosen_path);
	MU_RUN_TEST(objpaint_texture_next_previous_step_frames_and_update_alpha_checkmark);
	MU_RUN_TEST(objpaint_paint_in_uv_view_then_export_round_trips_the_stroke);
	MU_RUN_TEST(objpaint_wireframe_item_toggles_the_overlay_and_its_checkmark);
	MU_RUN_TEST(objpaint_save_flic_item_saves_outside_the_mode_and_comes_back);
}

int main(void)
{
	MU_RUN_SUITE(objpaint_2d_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
