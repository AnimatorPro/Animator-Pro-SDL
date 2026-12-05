/* undo_fixture.c - see undo_fixture.h */

#include <SDL3/SDL.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _MSC_VER
#include <direct.h>
#include <io.h>
#define rmdir _rmdir
#define setenv(name, value, overwrite) _putenv_s(name, value)
#else
#include <unistd.h>
#endif

#include "aaconfig.h"
#include "brush.h"
#include "cmap.h"
#include "errcodes.h"
#include "flx.h"
#include "fli.h"
#include "inks.h"
#include "jfile.h"
#include "jimk.h"
#include "pentools.h"
#include "rastcall.h"
#include "rastcurs.h"
#include "rcel.h"
#include "resource.h"
#include "vpsubs.h"
#include "vdevcall.h"
#include "vsetfile.h"

#include "input.h"
#include "u8file.h"
#include "undo_fixture.h"

extern void cleanup_all(Errcode err);
extern Errcode set_temp_path(const char* new_path);

/* Normally defined by main.c, which tests do not link. */
char* cl_poco_name;
char* cl_flic_name;

static bool booted;
/* How many errors_to_stderr(true) are not yet undone, and the input
 * screen the first of them took away. */
static int quiet_depth;
static void* quiet_screen;
static bool flic_open;
static char fixture_dir[PATH_MAX];
static char prefs_dir[PATH_MAX];
/* Screen size asked for by undo_fixture_set_screen_size (0 = as booted),
 * and the size the screen was booted at. */
static SHORT want_screen_w, want_screen_h;
static SHORT boot_screen_w, boot_screen_h;

static Errcode init_after_screen(void* data)
{
	(void)data;

	init_cursors();
	vb.screen->menu_cursor = &menu_cursor.hdr;
	vb.screen->cursor = &menu_cursor.hdr;
	set_cursor_ccolor((Pixel*)(&vs.ccolor));
	return init_brushes();
}

static void remove_entries(const char* dir)
{
	char** names;
	char path[PATH_MAX * 2];
	int i, n;

	if ((n = undo_fixture_dir_names(dir, &names)) < 0) {
		return;
	}
	for (i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		if (pj_folder_exists(path)) {
			remove_entries(path);
			rmdir(path);
		} else {
			remove(path);
		}
	}
	undo_fixture_free_names(names, n);
}

static void remove_tree(const char* dir)
{
	/* Only ever called on directories this fixture created under TMPDIR. */
	if (strstr(dir, "undo_fixture") == NULL) {
		return;
	}
	remove_entries(dir);
	if (rmdir(dir) != 0) {
		fprintf(stderr, "undo_fixture: could not remove %s\n", dir);
	}
}

typedef struct {
	char** names;
	int count, size;
} Name_list;

static bool add_name(const char* name, void* data)
{
	Name_list* list = data;

	if (list->count == list->size) {
		int size = list->size ? list->size * 2 : 16;
		char** names = realloc(list->names, size * sizeof(*names));

		if (names == NULL) {
			return false;
		}
		list->names = names;
		list->size = size;
	}
	if ((list->names[list->count] = malloc(strlen(name) + 1)) == NULL) {
		return false;
	}
	strcpy(list->names[list->count++], name);
	return true;
}

int undo_fixture_dir_names(const char* dir, char*** names)
{
	Name_list list = {NULL, 0, 0};

	*names = NULL;
	if (pj_dir_each(dir, add_name, &list) < Success) {
		return -1;
	}
	*names = list.names;
	return list.count;
}

void undo_fixture_free_names(char** names, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		free(names[i]);
	}
	free(names);
}

/* Make a new directory <TMPDIR>/<prefix>XXXXXX and put its path in dir. */
static Errcode make_temp_dir(const char* prefix, char* dir, size_t size)
{
	const char* tmp = getenv("TMPDIR");
	char tmpl[PATH_MAX];

#ifdef _MSC_VER
	if (tmp == NULL || tmp[0] == '\0') {
		tmp = getenv("TEMP");
	}
#endif
	if (tmp == NULL || tmp[0] == '\0') {
		tmp = "/tmp";
	}
	snprintf(tmpl, sizeof(tmpl), "%s/%sXXXXXX", tmp, prefix);
#ifdef _MSC_VER
	if (_mktemp_s(tmpl, sizeof(tmpl)) != 0 || pj_make_dir(tmpl) < Success) {
		return Err_nogood;
	}
#else
	if (mkdtemp(tmpl) == NULL) {
		return Err_nogood;
	}
#endif
	snprintf(dir, size, "%s", tmpl);
	return Success;
}

static Errcode make_fixture_dir(void)
{
	return make_temp_dir("undo_fixture", fixture_dir, sizeof(fixture_dir));
}

static Errcode boot(void)
{
	Errcode err;

	if (booted) {
		return Success;
	}

	setenv("SDL_VIDEODRIVER", "dummy", 1);
	setenv("SDL_AUDIODRIVER", "dummy", 1);

	/* The preferences path is cached on first use, so it gets a directory
	 * of its own that lives as long as the process (until shutdown), where
	 * the $ GlobalVars file survives each test's cleanup.  Each test points
	 * the temp path at its own directory. */
	if (prefs_dir[0] == '\0') {
		if ((err = make_temp_dir("undo_fixture_prefs", prefs_dir, sizeof(prefs_dir))) < Success) {
			return err;
		}
	}
	setenv("VPAINT_PREFS_DIR", prefs_dir, 1);

	err = init_pj_startup(NULL, NULL, 0, NULL, "pj_help", "aa.mu");
	if (err < Success) {
		return err;
	}
	if ((err = init_pj_resources()) < Success) {
		return err;
	}
	if ((err = init_ptools()) < Success) {
		return err;
	}
	if ((err = init_inks()) < Success) {
		return err;
	}

	vs = default_vs;

	if ((err = open_pj_startup_screen(init_after_screen, NULL)) < Success) {
		return err;
	}
	boot_screen_w = vb.screen->wndo.width;
	boot_screen_h = vb.screen->wndo.height;
	booted = true;
	return Success;
}

void undo_fixture_set_screen_size(int width, int height)
{
	want_screen_w = (SHORT)width;
	want_screen_h = (SHORT)height;
}

/* Reopen the screen at the size undo_fixture_set_screen_size asked for, the
 * way the app's own screen-size change does, with no flic open. */
static Errcode apply_screen_size(void)
{
	Screen_mode sm;
	SHORT w = want_screen_w ? want_screen_w : boot_screen_w;
	SHORT h = want_screen_h ? want_screen_h : boot_screen_h;

	if (vb.screen->wndo.width == w && vb.screen->wndo.height == h) {
		return Success;
	}
	close_downto_screen();
	free_undof();
	cleanup_screen();
	cleanup_brushes();
	cleanup_cursors();
	sm = vconfg.smode;
	sm.width = w;
	sm.height = h;
	return init_screen(&sm, &sm, init_after_screen, NULL);
}

Errcode undo_fixture_init(int frame_count)
{
	return undo_fixture_init_size(frame_count, UNDO_FIXTURE_WIDTH, UNDO_FIXTURE_HEIGHT);
}

Errcode undo_fixture_init_size(int frame_count, int width, int height)
{
	Errcode err;

	if (flic_open) {
		undo_fixture_cleanup();
	}
	if ((err = make_fixture_dir()) < Success) {
		return err;
	}
	if ((err = boot()) < Success) {
		return err;
	}
	if ((err = apply_screen_size()) < Success) {
		return err;
	}

	/* Point the temp path at this test's directory. */
	snprintf(vconfg.temp_path, sizeof(vconfg.temp_path), "%s", fixture_dir);
	if ((err = set_temp_path(vconfg.temp_path)) < Success) {
		return err;
	}

	vs = default_vs;
	if ((err = set_penwndo_size((SHORT)width, (SHORT)height)) < Success) {
		return err;
	}
	if ((err = empty_tempflx(frame_count)) < Success) {
		return err;
	}
	/* Reopening the temp flic reloads its settings file, so make one. */
	{
		Vset_flidef fdef;
		if ((err = load_default_settings(&fdef)) < Success) {
			return err;
		}
		vs = default_vs;
	}
	flic_open = true;

	vs.frame_ix = 0;
	vs.bframe_ix = 0;
	dirty_frame = 0;
	fli_abs_tseek(undof, vs.frame_ix);
	pj_rcel_copy(undof, vb.pencel);
	pj_cmap_copy(undof->cmap, vb.pencel->cmap);
	return Success;
}

void undo_fixture_cleanup(void)
{
	if (flic_open) {
		close_temp_flx();
		flic_open = false;
	}
	if (fixture_dir[0] != '\0') {
		remove_tree(fixture_dir);
		fixture_dir[0] = '\0';
	}
}

void undo_fixture_shutdown(void)
{
	undo_fixture_cleanup();
	if (quiet_depth > 0) {
		/* errors still to stderr: the screen goes back for its cleanup */
		quiet_depth = 1;
		undo_fixture_errors_to_stderr(false, NULL);
	}
	if (booted) {
		cleanup_all(Success);
		booted = false;
	}
	if (prefs_dir[0] != '\0') {
		remove_tree(prefs_dir);
		prefs_dir[0] = '\0';
	}
}

const char* undo_fixture_dir(void)
{
	return fixture_dir;
}

int undo_fixture_frame_count(void)
{
	return flic_open ? flix.hdr.frame_count : 0;
}

int undo_fixture_frame(void)
{
	return vs.frame_ix;
}

void undo_fixture_seek(int ix)
{
	flx_seek_frame((SHORT)ix);
}

void undo_fixture_draw_pattern(int seed)
{
	int x, y;
	Rcel* c = vb.pencel;

	for (y = 0; y < c->height; y++) {
		for (x = 0; x < c->width; x++) {
			Pixel p = (Pixel)(((x * 3 + y * 5 + seed * 17) ^ (seed + 1)) & 0xFF);
			pj_put_dot(c, p, x, y);
		}
	}
	for (x = 0; x < 16; x++) {
		c->cmap->ctab[x + 1].r = (UBYTE)((seed * 29 + x * 7) & 0xFF);
		c->cmap->ctab[x + 1].g = (UBYTE)((seed * 13 + x * 3) & 0xFF);
		c->cmap->ctab[x + 1].b = (UBYTE)((seed * 5 + x * 11) & 0xFF);
	}
	dirty_frame = 1;
}

unsigned long undo_fixture_checksum(void)
{
	Rcel* c = vb.pencel;
	unsigned long sum = 5381;
	Pixel row[1024];
	int x, y;
	const UBYTE* cm = (const UBYTE*)c->cmap->ctab;

	for (y = 0; y < c->height; y++) {
		pj_get_hseg(c, row, 0, y, c->width);
		for (x = 0; x < c->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	for (x = 0; x < COLORS * 3; x++) {
		sum = sum * 33 + cm[x];
	}
	return sum;
}

int undo_fixture_flic_frames(const char* path, unsigned long* sums, int max)
{
	Flifile flif;
	Rcel* rc = NULL;
	Pixel row[1024];
	int count, i, x, y;

	memset(&flif, 0, sizeof(flif));
	if (pj_fli_open((char*)path, &flif, XREADONLY) < Success) {
		return -1;
	}
	count = flif.hdr.frame_count;
	if (valloc_ramcel(&rc, flif.hdr.width, flif.hdr.height) < Success) {
		pj_fli_close(&flif);
		return -1;
	}
	for (i = 0; i < count && i < max; i++) {
		unsigned long sum = 5381;
		Errcode err = i == 0 ? pj_fli_read_first(NULL, &flif, rc, false)
							 : pj_fli_read_next(NULL, &flif, rc, false);

		if (err < Success) {
			count = -1;
			break;
		}
		for (y = 0; y < rc->height; y++) {
			pj_get_hseg(rc, row, 0, y, rc->width);
			for (x = 0; x < rc->width; x++) {
				sum = sum * 33 + row[x];
			}
		}
		sums[i] = sum;
	}
	pj_rcel_free(rc);
	pj_fli_close(&flif);
	return count;
}

unsigned long undo_fixture_file_sum(const char* path)
{
	char real[PATH_MAX];
	unsigned long sum = 5381;
	FILE* f = pj_fopen_utf8(pj_real_path(path, real, sizeof(real)), "rb"); /* UTF-8 */
	int c;

	if (f == NULL) {
		return 0;
	}
	while ((c = fgetc(f)) != EOF) {
		sum = sum * 33 + (unsigned char)c;
	}
	fclose(f);
	return sum | 1;
}

#define FIXTURE_FLI_CREATE_TIME offsetof(Fli_head, id.create_time)
#define FIXTURE_FLI_UPDATE_TIME offsetof(Fli_head, id.update_time)

static bool fixture_is_flic_time(long pos)
{
	return (pos >= (long)FIXTURE_FLI_CREATE_TIME && pos < (long)FIXTURE_FLI_CREATE_TIME + 4) ||
		   (pos >= (long)FIXTURE_FLI_UPDATE_TIME && pos < (long)FIXTURE_FLI_UPDATE_TIME + 4);
}

unsigned long undo_fixture_flic_sum_untimed(const char* path)
{
	char real[PATH_MAX];
	unsigned long sum = 5381;
	FILE* f = pj_fopen_utf8(pj_real_path(path, real, sizeof(real)), "rb"); /* UTF-8 */
	long pos = 0;
	int c;

	if (f == NULL) {
		return 0;
	}
	while ((c = fgetc(f)) != EOF) {
		if (!fixture_is_flic_time(pos)) {
			sum = sum * 33 + (unsigned char)c;
		}
		pos++;
	}
	fclose(f);
	return sum | 1;
}

static uint32_t fixture_get32(const unsigned char* p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void fixture_put32(unsigned char* p, uint32_t v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

bool undo_fixture_age_flic(const char* path, long seconds)
{
	char real[PATH_MAX];
	unsigned char head[sizeof(Fli_head)];
	FILE* f = fopen(pj_real_path(path, real, sizeof(real)), "r+b");
	bool ok;

	if (f == NULL) {
		return false;
	}
	ok = fread(head, 1, sizeof(head), f) == sizeof(head) && (head[4] | head[5] << 8) == FLIHR_MAGIC;
	if (ok) {
		unsigned char* ct = head + FIXTURE_FLI_CREATE_TIME;
		unsigned char* ut = head + FIXTURE_FLI_UPDATE_TIME;

		fixture_put32(ct, fixture_get32(ct) - (uint32_t)seconds);
		fixture_put32(ut, fixture_get32(ut) - (uint32_t)seconds);
		ok = fseek(f, 0, SEEK_SET) == 0 && fwrite(head, 1, sizeof(head), f) == sizeof(head);
	}
	ok = fclose(f) == 0 && ok;
	return ok;
}

int undo_fixture_age_undo_flics(const char* suffix, long seconds)
{
	char dir[PATH_MAX];
	char path[PATH_MAX * 2];
	char** names;
	int i, entries;
	size_t sl = strlen(suffix);
	int count = 0;

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	if ((entries = undo_fixture_dir_names(dir, &names)) < 0) {
		return 0;
	}
	for (i = 0; i < entries; i++) {
		size_t n = strlen(names[i]);

		if (n < sl || strcmp(names[i] + n - sl, suffix) != 0) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		if (undo_fixture_age_flic(path, seconds)) {
			count++;
		}
	}
	undo_fixture_free_names(names, entries);
	return count;
}

void* undo_fixture_errors_to_stderr(bool on, void* token)
{
	(void)token; /* the fixture keeps the screen itself */
	if (on) {
		if (quiet_depth++ == 0) {
			quiet_screen = icb.input_screen;
		}
		icb.input_screen = NULL;
		return quiet_screen;
	}
	/* A test's teardown may undo what its start never did (the start was
	 * skipped or failed): there is nothing to give back then. */
	if (quiet_depth > 0 && --quiet_depth == 0) {
		icb.input_screen = quiet_screen;
		quiet_screen = NULL;
	}
	return NULL;
}
