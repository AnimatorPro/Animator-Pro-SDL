/* undo_redo.c - multi-step undo/redo.
 *
 * Each undo step is a full-frame snapshot (pixels and palette) saved to a
 * file in <temp path>/undo, tagged with the frame it belongs to.  Performing
 * an undo or redo first seeks to that frame, snapshots the frame's current
 * state onto the opposite stack, then restores the saved image.
 */

#include "undo_redo.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strdup _strdup
#else
#include <strings.h>
#endif
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#include "aaconfig.h"
#include "broadcas.h"
#include "celmenu.h"
#include "cmap.h"
#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "flipath.h"
#include "flx.h"
#include "jfile.h"
#include "jimk.h"
#include "mask.h"
#include "memory.h"
#include "pentools.h"
#include "picfile.h"
#include "rastcall.h"
#include "raster.h"
#include "vpsubs.h"
#include "redo.h"
#include "tfile.h"
#include "util.h"
#include "xfile.h"
#include "zoom.h"

static UndoSystem undo_system;

/* Parts of a Flic snapshot that live in memory, not in the copied file. */
struct UndoFlicState {
	SHORT frame_ix;
	SHORT start_seg, stop_seg;
	SHORT overlays_in_table;
	Flx_overlay** overlays;
};

static const char* undo_get_prefix_for_type(const UndoType type)
{
	switch (type) {
		case UNDO_DRAW:
			return "draw";
		case UNDO_FRAME:
			return "frame";
		case UNDO_RCEL:
			return "rcel";
		case UNDO_PALETTE:
			return "palette";
		case UNDO_POSITION:
			return "position";
		case UNDO_COMPOSITE:
			return "composite";
		case UNDO_TIME_SEGMENT:
			return "time";
		case UNDO_SPEED:
			return "speed";
		default:
			return NULL;
	}
}

static const char* undo_get_extension_for_type(const UndoType type)
{
	switch (type) {
		case UNDO_DRAW:
		case UNDO_FRAME:
		case UNDO_RCEL:
		case UNDO_COMPOSITE:
			return "cel";
		case UNDO_PALETTE:
			return "col";
		case UNDO_POSITION:
			return "rect";
		case UNDO_TIME_SEGMENT:
			return "flc";
		default:
			return NULL;
	}
}

static void undo_clear_undo_cell(void)
{
	if (undo_system.undo_cel) {
		pj_close_raster(undo_system.undo_cel);
		undo_system.undo_cel = NULL;
	}
}

static char* undo_get_full_path(const char* file_name)
{
	static char full_path[PATH_MAX];

	snprintf(full_path, PATH_MAX, "%s/%s", undo_system.undo_dir, file_name);
	return full_path;
}

/* Snapshot names are <what>_<time>_<counter>.<kind>.<ext>.  One counter
 * serves every name and is seeded past the highest counter already in the
 * undo directory (undo_seed_names), so a new name never repeats one a
 * persisted entry holds, even when the clock has stepped back. */
static unsigned long long undo_name_counter;

static bool undo_seed_name(const char* name, void* data)
{
	unsigned long long c;

	(void)data;
	if (sscanf(name, "%*[^_]_%*lld_%llu", &c) == 1 && c >= undo_name_counter) {
		undo_name_counter = c + 1;
	}
	return true;
}

static void undo_seed_names(void)
{
	pj_dir_each(undo_system.undo_dir, undo_seed_name, NULL);
}

static bool undo_name_taken(const char* name)
{
	struct stat sb;

	return stat(undo_get_full_path(name), &sb) == 0;
}

/* Is 'name' unused?  A ".tmp" name is also the base of the cel files
 * derived from it (.flc, .pic), which must be unused too. */
static bool undo_name_free(const char* name)
{
	static const char* const derived[] = {".flc", ".pic"};
	size_t n = strlen(name);
	char other[64];
	int i;

	if (undo_name_taken(name)) {
		return false;
	}
	if (n < 4 || strcmp(name + n - 4, ".tmp") != 0) {
		return true;
	}
	for (i = 0; i < 2; i++) {
		snprintf(other, sizeof(other), "%.*s%s", (int)(n - 4), name, derived[i]);
		if (undo_name_taken(other)) {
			return false;
		}
	}
	return true;
}

/* A new snapshot name that no file in the undo directory has. */
static void undo_make_name(char* buf, size_t size, const char* what, const char* kind, const char* ext)
{
	do {
		snprintf(buf, size, "%s_%lld_%06llu.%s.%s", what, (long long)time(NULL), undo_name_counter++,
				 kind, ext);
	} while (!undo_name_free(buf));
}

/* Generate a unique filename for an undo or redo file. */
static const char* undo_generate_filename(const UndoType type, const char* kind)
{
	static char file_name[64];

	undo_make_name(file_name, sizeof(file_name), undo_get_prefix_for_type(type), kind,
				   undo_get_extension_for_type(type));
	return file_name;
}

static UndoNode* undo_create_node(UndoType type, const char* filename)
{
	UndoNode* node = calloc(1, sizeof(UndoNode));
	if (node == NULL) {
		return NULL;
	}

	node->type = type;
	snprintf(node->filename, sizeof(node->filename), "%s", filename);
	node->start_frame = node->end_frame = vs.frame_ix;
	return node;
}

static void undo_free_flic_state(struct UndoFlicState* st)
{
	Flxfile tmp;

	if (st == NULL) {
		return;
	}
	memset(&tmp, 0, sizeof(tmp));
	tmp.overlays = st->overlays;
	tmp.overlays_in_table = st->overlays_in_table;
	free_flx_overlays(&tmp);
	free(st);
}

static void undo_free_node(UndoNode* node)
{
	if (node) {
		if (node->filename[0] != '\0') {
			pj_delete(undo_get_full_path(node->filename));
		}
		undo_free_flic_state(node->flic);
		if (node->cel_flc[0] != '\0') {
			pj_delete(undo_get_full_path(node->cel_flc));
		}
		if (node->cel_file[0] != '\0') {
			pj_delete(undo_get_full_path(node->cel_file));
		}
		if (node->cel_rast[0] != '\0') {
			pj_delete(undo_get_full_path(node->cel_rast));
		}
		if (node->alt_file[0] != '\0') {
			pj_delete(undo_get_full_path(node->alt_file));
		}
		if (node->mask_file[0] != '\0') {
			pj_delete(undo_get_full_path(node->mask_file));
		}
		free(node);
	}
}

/* Deep copy of an overlay table; NULL with *ok false on out of memory. */
static Flx_overlay** undo_clone_overlays(Flx_overlay** src, int count, bool* ok)
{
	Flx_overlay** table;
	int i;

	*ok = true;
	if (src == NULL || count <= 0) {
		return NULL;
	}
	table = pj_zalloc(count * sizeof(Flx_overlay*));
	if (table == NULL) {
		*ok = false;
		return NULL;
	}
	for (i = 0; i < count; i++) {
		Flx_overlay** tail = &table[i];
		const Flx_overlay* o;

		for (o = src[i]; o != NULL; o = o->next) {
			LONG size = (o->flags & FOVL_FLIF) ? OFFSET(Flx_overlay, overlay) + o->overlay.size
											   : POSTOSET(Flx_overlay, cpos);
			Flx_overlay* c = pj_malloc(size);

			if (c == NULL) {
				Flxfile tmp;
				memset(&tmp, 0, sizeof(tmp));
				tmp.overlays = table;
				tmp.overlays_in_table = count;
				free_flx_overlays(&tmp);
				*ok = false;
				return NULL;
			}
			memcpy(c, o, size);
			c->next = NULL;
			*tail = c;
			tail = &c->next;
		}
	}
	return table;
}

static struct UndoFlicState* undo_capture_flic_state(void)
{
	bool ok;
	struct UndoFlicState* st = calloc(1, sizeof(*st));

	if (st == NULL) {
		return NULL;
	}
	st->frame_ix = vs.frame_ix;
	st->start_seg = vs.start_seg;
	st->stop_seg = vs.stop_seg;
	st->overlays_in_table = flix.overlays_in_table;
	st->overlays = undo_clone_overlays(flix.overlays, flix.overlays_in_table, &ok);
	if (!ok) {
		free(st);
		return NULL;
	}
	return st;
}

static void undo_clear_redo_stack(void)
{
	while (undo_system.redo_head != NULL) {
		UndoNode* temp = undo_system.redo_head;
		undo_system.redo_head = temp->next;
		undo_free_node(temp);
	}
	undo_system.redo_count = 0;
}

/* The redo stack a new entry put aside.  A new entry invalidates Redo, but
 * the operation that made it may still be aborted and its entry popped
 * again; then Redo comes back exactly as it was.  The parked stack belongs
 * to the entry pushed on top of parked_under: popping back down to
 * parked_under restores it.  Undo, Redo, saving the manifest and clearing
 * the history make the loss final. */
/* The entry a modal editor session took on entry (undo_session_begin), while
 * that session is open; NULL when none, or once a history barrier dropped
 * it. */
static const UndoNode* undo_session_node;
static int undo_session_depth;

static UndoNode* redo_parked;
static uint64_t redo_parked_count;
static const UndoNode* redo_parked_under;
static bool redo_is_parked;

static void undo_drop_parked_redo(void)
{
	while (redo_parked != NULL) {
		UndoNode* temp = redo_parked;
		redo_parked = temp->next;
		undo_free_node(temp);
	}
	redo_parked_count = 0;
	redo_parked_under = NULL;
	redo_is_parked = false;
}

/* A new entry has just gone on the undo stack on top of 'under': Redo is
 * no longer available, but keep it aside in case the entry is popped.  A
 * second entry made while the first is still parked (redo already empty)
 * leaves the first parking alone, so Redo returns only once the stack is
 * back where it was before the first. */
static void undo_park_redo(const UndoNode* under)
{
	if (redo_is_parked && undo_system.redo_head == NULL) {
		return;
	}
	undo_drop_parked_redo();
	redo_parked = undo_system.redo_head;
	redo_parked_count = undo_system.redo_count;
	redo_parked_under = under;
	redo_is_parked = true;
	undo_system.redo_head = NULL;
	undo_system.redo_count = 0;
}

/* After an undo_pop: if the stack is back to where it was before the entry
 * that parked Redo, put Redo back. */
static void undo_unpark_redo(void)
{
	if (!redo_is_parked || undo_system.undo_head != redo_parked_under) {
		return;
	}
	undo_clear_redo_stack();
	undo_system.redo_head = redo_parked;
	undo_system.redo_count = redo_parked_count;
	redo_parked = NULL;
	redo_parked_count = 0;
	redo_parked_under = NULL;
	redo_is_parked = false;
}

static void undo_clear_undo_stack(void)
{
	while (undo_system.undo_head != NULL) {
		UndoNode* temp = undo_system.undo_head;
		undo_system.undo_head = temp->next;
		undo_free_node(temp);
	}
	undo_system.undo_count = 0;
}

static void undo_push_node(UndoNode* node)
{
	node->next = undo_system.undo_head;
	undo_system.undo_head = node;
	undo_system.undo_count++;
}

static void redo_push_node(UndoNode* node)
{
	node->next = undo_system.redo_head;
	undo_system.redo_head = node;
	undo_system.redo_count++;
}

/* ---- Persistence across Exit and relaunch ----
 *
 * undo_save_manifest() writes <undo dir>/manifest describing both stacks;
 * undo_init() reads it back, but only when it is the same version, was
 * written by a build with the same record layout (um_abi) for the temp flic
 * that is now open (same update_time), every file it names is still there
 * and every frame number fits its flic (um_stack_fits).  Anything else is thrown away together with
 * every other file in the undo directory.
 */

#define UNDO_MANIFEST "manifest"
#define UNDO_MANIFEST_TMP "manifest.tmp"
#define UNDO_MANIFEST_MAGIC 0x4d444e55UL /* "UNDM" */
#define UNDO_MANIFEST_END 0x444e4555UL   /* "UEND" */
#define UNDO_MANIFEST_VERSION 8UL
#define UNDO_MAX_OVERLAY_SIZE (256L * 1024 * 1024)
#define UNDO_MAX_NODES 1000000UL

/* Fcelpos and Flx_overlay records (next pointer included) are written as
 * raw bytes, so a manifest is only good for a build with the same layout:
 * pointer size, record sizes and byte order. */
#define UM_ABI_WORDS 5

static void um_abi(uint32_t* abi)
{
	static const unsigned char order[4] = {1, 2, 3, 4};
	uint32_t probe;

	memcpy(&probe, order, sizeof(probe));
	abi[0] = (uint32_t)sizeof(void*);
	abi[1] = (uint32_t)sizeof(Fcelpos);
	abi[2] = (uint32_t)sizeof(Flx_overlay);
	abi[3] = (uint32_t)OFFSET(Flx_overlay, overlay);
	abi[4] = probe;
}

static bool um_put32(FILE* f, uint32_t v);
static bool um_get32(FILE* f, uint32_t* v);

static bool um_put_abi(FILE* f)
{
	uint32_t abi[UM_ABI_WORDS];
	int i;

	um_abi(abi);
	for (i = 0; i < UM_ABI_WORDS; i++) {
		if (!um_put32(f, abi[i])) {
			return false;
		}
	}
	return true;
}

static bool um_abi_matches(FILE* f)
{
	uint32_t abi[UM_ABI_WORDS];
	uint32_t v;
	int i;

	um_abi(abi);
	for (i = 0; i < UM_ABI_WORDS; i++) {
		if (!um_get32(f, &v) || v != abi[i]) {
			return false;
		}
	}
	return true;
}

static bool um_put32(FILE* f, uint32_t v)
{
	unsigned char b[4];

	b[0] = (unsigned char)(v & 0xff);
	b[1] = (unsigned char)((v >> 8) & 0xff);
	b[2] = (unsigned char)((v >> 16) & 0xff);
	b[3] = (unsigned char)((v >> 24) & 0xff);
	return fwrite(b, 1, 4, f) == 4;
}

static bool um_get32(FILE* f, uint32_t* v)
{
	unsigned char b[4];

	if (fread(b, 1, 4, f) != 4) {
		return false;
	}
	*v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
	return true;
}

static bool um_put_name(FILE* f, const char* name)
{
	char buf[64];

	memset(buf, 0, sizeof(buf));
	snprintf(buf, sizeof(buf), "%s", name);
	return fwrite(buf, 1, sizeof(buf), f) == sizeof(buf);
}

/* Names come from a file on disk: they must stay inside the undo directory. */
static bool um_get_name(FILE* f, char* name)
{
	char buf[64];

	if (fread(buf, 1, sizeof(buf), f) != sizeof(buf) || memchr(buf, 0, sizeof(buf)) == NULL) {
		return false;
	}
	if (strchr(buf, '/') != NULL || strchr(buf, '\\') != NULL || strstr(buf, "..") != NULL) {
		return false;
	}
	memcpy(name, buf, sizeof(buf));
	return true;
}

static bool um_put64(FILE* f, int64_t v)
{
	return um_put32(f, (uint32_t)((uint64_t)v & 0xffffffffUL)) &&
		   um_put32(f, (uint32_t)((uint64_t)v >> 32));
}

static bool um_get64(FILE* f, int64_t* v)
{
	uint32_t lo, hi;

	if (!um_get32(f, &lo) || !um_get32(f, &hi)) {
		return false;
	}
	*v = (int64_t)(((uint64_t)hi << 32) | lo);
	return true;
}

static bool um_put_cel_src(FILE* f, const UndoCelSource* c)
{
	uint32_t len = (uint32_t)strlen(c->path);

	return um_put32(f, len) && fwrite(c->path, 1, len, f) == len &&
		   um_put32(f, (uint32_t)c->id.create_time) && um_put32(f, (uint32_t)c->id.create_user) &&
		   um_put32(f, (uint32_t)c->id.update_time) && um_put32(f, (uint32_t)c->id.update_user) &&
		   um_put64(f, c->size) && um_put64(f, c->mtime_s) && um_put32(f, (uint32_t)c->mtime_ns) &&
		   um_put32(f, (uint32_t)(unsigned char)c->user);
}

static bool um_get_cel_src(FILE* f, UndoCelSource* c)
{
	uint32_t len, a, b, d, e, ns, user;

	if (!um_get32(f, &len) || len >= sizeof(c->path) || fread(c->path, 1, len, f) != len) {
		return false;
	}
	c->path[len] = '\0';
	if (memchr(c->path, 0, len) != NULL || !um_get32(f, &a) || !um_get32(f, &b) ||
		!um_get32(f, &d) || !um_get32(f, &e) || !um_get64(f, &c->size) ||
		!um_get64(f, &c->mtime_s) || !um_get32(f, &ns) || !um_get32(f, &user) || user > 1) {
		return false;
	}
	c->id.create_time = (LONG)(int32_t)a;
	c->id.create_user = (LONG)(int32_t)b;
	c->id.update_time = (LONG)(int32_t)d;
	c->id.update_user = (LONG)(int32_t)e;
	c->mtime_ns = (int32_t)ns;
	c->user = (char)user;
	return true;
}

static size_t um_overlay_size(const Flx_overlay* o)
{
	return (o->flags & FOVL_FLIF) ? OFFSET(Flx_overlay, overlay) + o->overlay.size
								  : POSTOSET(Flx_overlay, cpos);
}

static bool um_put_flic_state(FILE* f, const struct UndoFlicState* st)
{
	int i;

	if (!um_put32(f, (uint32_t)(uint16_t)st->frame_ix) ||
		!um_put32(f, (uint32_t)(uint16_t)st->start_seg) ||
		!um_put32(f, (uint32_t)(uint16_t)st->stop_seg) ||
		!um_put32(f, (uint32_t)(uint16_t)(st->overlays ? st->overlays_in_table : 0))) {
		return false;
	}
	if (st->overlays == NULL) {
		return true;
	}
	for (i = 0; i < st->overlays_in_table; i++) {
		const Flx_overlay* o;
		uint32_t n = 0;

		for (o = st->overlays[i]; o != NULL; o = o->next) {
			n++;
		}
		if (!um_put32(f, n)) {
			return false;
		}
		for (o = st->overlays[i]; o != NULL; o = o->next) {
			size_t size = um_overlay_size(o);

			if (!um_put32(f, (uint32_t)size) || fwrite(o, 1, size, f) != size) {
				return false;
			}
		}
	}
	return true;
}

static bool um_get_flic_state(FILE* f, struct UndoFlicState** out)
{
	struct UndoFlicState* st = calloc(1, sizeof(*st));
	uint32_t a, b, c, d;
	int i;

	if (st == NULL) {
		return false;
	}
	*out = st; /* freed by the caller on failure */
	if (!um_get32(f, &a) || !um_get32(f, &b) || !um_get32(f, &c) || !um_get32(f, &d)) {
		return false;
	}
	st->frame_ix = (SHORT)a;
	st->start_seg = (SHORT)b;
	st->stop_seg = (SHORT)c;
	if (d > 32767) {
		return false;
	}
	if (d == 0) {
		return true;
	}
	st->overlays = pj_zalloc(d * sizeof(Flx_overlay*));
	if (st->overlays == NULL) {
		return false;
	}
	st->overlays_in_table = (SHORT)d;
	for (i = 0; i < st->overlays_in_table; i++) {
		Flx_overlay** tail = &st->overlays[i];
		uint32_t n, k;

		if (!um_get32(f, &n) || n > UNDO_MAX_NODES) {
			return false;
		}
		for (k = 0; k < n; k++) {
			uint32_t size;
			Flx_overlay* o;

			if (!um_get32(f, &size) || size < POSTOSET(Flx_overlay, cpos) ||
				size > (uint32_t)UNDO_MAX_OVERLAY_SIZE) {
				return false;
			}
			o = pj_malloc(size);
			if (o == NULL) {
				return false;
			}
			if (fread(o, 1, size, f) != size) {
				pj_free(o);
				return false;
			}
			o->next = NULL;
			if ((o->flags & FOVL_FLIF) &&
				(size < OFFSET(Flx_overlay, overlay) + sizeof(Fli_frame) ||
				 size != um_overlay_size(o))) {
				pj_free(o);
				return false;
			}
			*tail = o;
			tail = &o->next;
		}
	}
	return true;
}

static bool um_put_node(FILE* f, const UndoNode* n)
{
	return um_put32(f, (uint32_t)n->type) && um_put32(f, (uint32_t)(uint16_t)n->start_frame) &&
		   um_put32(f, (uint32_t)(uint16_t)n->end_frame) && um_put32(f, n->aux) &&
		   um_put32(f, (uint32_t)n->speed) && um_put_name(f, n->filename) &&
		   um_put_name(f, n->cel_flc) && um_put_name(f, n->cel_file) &&
		   um_put_name(f, n->cel_rast) && um_put_cel_src(f, &n->cel_src) &&
		   um_put_name(f, n->alt_file) && um_put_name(f, n->mask_file) &&
		   um_put32(f, ((uint32_t)n->make_mask << 8) | n->use_mask) &&
		   fwrite(&n->cel_pos, 1, sizeof(n->cel_pos), f) == sizeof(n->cel_pos) &&
		   um_put32(f, (uint32_t)(uint16_t)n->cel_frame) &&
		   um_put32(f, n->flic != NULL) && (n->flic == NULL || um_put_flic_state(f, n->flic));
}

/* Every file a node names has to exist. */
static bool um_node_files_exist(const UndoNode* n)
{
	const char* names[6];
	struct stat sb;
	int i;

	names[0] = n->filename;
	names[1] = n->cel_flc;
	names[2] = n->alt_file;
	names[3] = n->mask_file;
	names[4] = n->cel_file;
	names[5] = n->cel_rast;
	for (i = 0; i < 6; i++) {
		if (names[i][0] != '\0' && stat(undo_get_full_path(names[i]), &sb) != 0) {
			return false;
		}
	}
	return true;
}

static bool um_node_is_sane(const UndoNode* n)
{
	switch (n->type) {
		case UNDO_DRAW:
		case UNDO_FRAME:
		case UNDO_COMPOSITE:
			return n->filename[0] != '\0';
		case UNDO_TIME_SEGMENT:
			return n->filename[0] != '\0' && n->flic != NULL;
		case UNDO_SPEED:
		case UNDO_CEL:
		case UNDO_CELPOS:
		case UNDO_ALT:
		case UNDO_MASK:
			return true;
		default:
			return false;
	}
}

static UndoNode* um_get_node(FILE* f)
{
	UndoNode* n = calloc(1, sizeof(UndoNode));
	uint32_t type, sf, ef, aux, speed, hasflic, maskflags, celframe;

	if (n == NULL) {
		return NULL;
	}
	if (!um_get32(f, &type) || !um_get32(f, &sf) || !um_get32(f, &ef) || !um_get32(f, &aux) ||
		!um_get32(f, &speed) || !um_get_name(f, n->filename) || !um_get_name(f, n->cel_flc) ||
		!um_get_name(f, n->cel_file) || !um_get_name(f, n->cel_rast) ||
		!um_get_cel_src(f, &n->cel_src) || !um_get_name(f, n->alt_file) ||
		!um_get_name(f, n->mask_file) || !um_get32(f, &maskflags) ||
		fread(&n->cel_pos, 1, sizeof(n->cel_pos), f) != sizeof(n->cel_pos) ||
		!um_get32(f, &celframe) ||
		!um_get32(f, &hasflic) || hasflic > 1 || type > (uint32_t)UNDO_MASK) {
		goto bad;
	}
	n->make_mask = (char)((maskflags >> 8) & 0xff);
	n->use_mask = (char)(maskflags & 0xff);
	n->type = (UndoType)type;
	n->start_frame = (SHORT)sf;
	n->end_frame = (SHORT)ef;
	n->aux = aux & (UNDO_AUX_ALT | UNDO_AUX_MASK | UNDO_AUX_CELPOS | UNDO_AUX_CEL | UNDO_AUX_CELFRAME);
	n->cel_frame = (SHORT)celframe;
	n->speed = (LONG)(int32_t)speed;
	if (hasflic && !um_get_flic_state(f, &n->flic)) {
		goto bad;
	}
	if (!um_node_is_sane(n) || !um_node_files_exist(n)) {
		goto bad;
	}
	return n;
bad:
	/* Not undo_free_node(): the caller wipes the directory. */
	undo_free_flic_state(n->flic);
	free(n);
	return NULL;
}

/* Remove every file in the undo directory except those the two stacks
 * reference (stacks may be NULL).  Unreferenced files are orphans of a crash
 * or an older build. */
typedef struct {
	char** names;
	size_t count;
	size_t cap;
} UmNameList;

static bool um_collect_name(const char* name, void* data)
{
	UmNameList* l = data;

	if (l->count == l->cap) {
		size_t ncap = l->cap ? l->cap * 2 : 64;
		char** nn = realloc(l->names, ncap * sizeof(char*));

		if (nn == NULL) {
			return false;
		}
		l->names = nn;
		l->cap = ncap;
	}
	l->names[l->count] = strdup(name);
	if (l->names[l->count] != NULL) {
		l->count++;
	}
	return true;
}

static void um_sweep_dir(const UndoNode* undo_list, const UndoNode* redo_list)
{
	UmNameList list = {NULL, 0, 0};
	char** names;
	size_t count, i;

	if (pj_dir_each(undo_system.undo_dir, um_collect_name, &list) < Success) {
		return;
	}
	names = list.names;
	count = list.count;

	for (i = 0; i < count; i++) {
		bool keep = false;
		int s;

		for (s = 0; s < 2 && !keep; s++) {
			const UndoNode* n;

			for (n = (s == 0 ? undo_list : redo_list); n != NULL && !keep; n = n->next) {
				keep = strcmp(names[i], n->filename) == 0 || strcmp(names[i], n->cel_flc) == 0 ||
					   strcmp(names[i], n->alt_file) == 0 || strcmp(names[i], n->mask_file) == 0 ||
					   strcmp(names[i], n->cel_file) == 0 || strcmp(names[i], n->cel_rast) == 0;
			}
		}
		if (!keep) {
			pj_delete(undo_get_full_path(names[i]));
		}
		free(names[i]);
	}
	free(names);
}

/* Write both stacks to the manifest, stamped with the temp flic's update
 * time.  Call after the temp flic header has been flushed. */
Errcode undo_save_manifest(void)
{
	FILE* f;
	char tmp[PATH_MAX];
	char final[PATH_MAX];
	const UndoNode* n;
	bool ok;

	if (undo_system.undo_dir[0] == '\0') {
		return Err_undo_init;
	}
	undo_drop_parked_redo(); /* its files are not listed: make the loss final */
	snprintf(tmp, sizeof(tmp), "%s", undo_get_full_path(UNDO_MANIFEST_TMP));
	snprintf(final, sizeof(final), "%s", undo_get_full_path(UNDO_MANIFEST));
	f = fopen(tmp, "wb");
	if (f == NULL) {
		return Err_undo_save_state;
	}
	ok = um_put32(f, UNDO_MANIFEST_MAGIC) && um_put32(f, UNDO_MANIFEST_VERSION) && um_put_abi(f) &&
		 um_put32(f, (uint32_t)flix.hdr.id.update_time) &&
		 um_put32(f, (uint32_t)undo_system.undo_count) &&
		 um_put32(f, (uint32_t)undo_system.redo_count);
	for (n = undo_system.undo_head; ok && n != NULL; n = n->next) {
		ok = um_put_node(f, n);
	}
	for (n = undo_system.redo_head; ok && n != NULL; n = n->next) {
		ok = um_put_node(f, n);
	}
	ok = ok && um_put32(f, UNDO_MANIFEST_END);
	if (fclose(f) != 0) {
		ok = false;
	}
	if (!ok || pj_rename_replace(tmp, final) < Success) {
		pj_delete(tmp);
		return Err_undo_save_state;
	}
	return Success;
}

/* Read one stack of 'count' nodes (most recent first). */
static bool um_get_stack(FILE* f, uint32_t count, UndoNode** head)
{
	UndoNode** tail = head;
	uint32_t i;

	for (i = 0; i < count; i++) {
		UndoNode* n = um_get_node(f);

		if (n == NULL) {
			return false;
		}
		*tail = n;
		tail = &n->next;
	}
	return true;
}

/* Frame count and index size of a Flic snapshot file. */
static bool um_snapshot_size(const char* name, LONG* frames, LONG* in_table)
{
	FILE* f = fopen(undo_get_full_path(name), "rb");
	Flx_head hdr;
	bool ok;

	if (f == NULL) {
		return false;
	}
	ok = fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr);
	fclose(f);
	if (!ok || hdr.frame_count == 0 || hdr.frames_in_table < (LONG)hdr.frame_count) {
		return false;
	}
	*frames = hdr.frame_count;
	*in_table = hdr.frames_in_table;
	return true;
}

static bool undo_type_saves_frame(const UndoType type);

/* Do a stack's frame numbers fit the flic they were recorded against?  From
 * the top that is the open temp flic; beyond a Flic entry it is the flic
 * that entry's snapshot holds.  A Flic entry's frame index must be in its
 * snapshot, and its overlay table (one list per index slot) the size of the
 * snapshot's index. */
static bool um_stack_fits(const UndoNode* n)
{
	LONG frames = flix.hdr.frame_count;

	for (; n != NULL; n = n->next) {
		if (n->type == UNDO_TIME_SEGMENT) {
			LONG in_table;
			const struct UndoFlicState* st = n->flic;

			if (!um_snapshot_size(n->filename, &frames, &in_table) || st->frame_ix < 0 ||
				st->frame_ix >= frames ||
				(st->overlays != NULL && st->overlays_in_table != in_table)) {
				return false;
			}
		} else if (undo_type_saves_frame(n->type) && n->type != UNDO_SPEED) {
			if (n->start_frame < 0 || n->start_frame >= frames || n->end_frame < n->start_frame ||
				n->end_frame >= frames) {
				return false;
			}
		}
	}
	return true;
}

static bool um_load_manifest(void)
{
	FILE* f = fopen(undo_get_full_path(UNDO_MANIFEST), "rb");
	uint32_t magic, version, stamp, nundo, nredo, end;
	bool ok;

	if (f == NULL) {
		return false;
	}
	ok = um_get32(f, &magic) && magic == UNDO_MANIFEST_MAGIC && um_get32(f, &version) &&
		 version == UNDO_MANIFEST_VERSION && um_abi_matches(f) && um_get32(f, &stamp) &&
		 stamp == (uint32_t)flix.hdr.id.update_time && um_get32(f, &nundo) &&
		 um_get32(f, &nredo) && nundo <= UNDO_MAX_NODES && nredo <= UNDO_MAX_NODES &&
		 um_get_stack(f, nundo, &undo_system.undo_head);
	if (ok) {
		undo_system.undo_count = nundo;
	}
	ok = ok && um_get_stack(f, nredo, &undo_system.redo_head);
	if (ok) {
		undo_system.redo_count = nredo;
	}
	/* The end marker must be the last thing in the file. */
	ok = ok && um_get32(f, &end) && end == UNDO_MANIFEST_END && fgetc(f) == EOF;
	fclose(f);
	return ok && um_stack_fits(undo_system.undo_head) && um_stack_fits(undo_system.redo_head);
}

/* Free partly read stacks without touching the files. */
static void um_drop_memory(void)
{
	UndoNode* n;

	while ((n = undo_system.undo_head) != NULL) {
		undo_system.undo_head = n->next;
		undo_free_flic_state(n->flic);
		free(n);
	}
	while ((n = undo_system.redo_head) != NULL) {
		undo_system.redo_head = n->next;
		undo_free_flic_state(n->flic);
		free(n);
	}
	undo_system.undo_count = undo_system.redo_count = 0;
}

/* At startup: adopt the persisted history if it is still valid for the open
 * temp flic, else wipe the directory.  Either way, drop orphans. */
static void undo_restore_or_discard(void)
{
	if (!um_load_manifest()) {
		um_drop_memory();
		um_sweep_dir(NULL, NULL);
		return;
	}
	/* The manifest is only good for the state it was written in. */
	pj_delete(undo_get_full_path(UNDO_MANIFEST));
	um_sweep_dir(undo_system.undo_head, undo_system.redo_head);
}

/* Let go of the in-memory history but leave the files and manifest on disk
 * (what Exit does after undo_save_manifest). */
void undo_suspend(void)
{
	undo_session_node = NULL;
	undo_drop_parked_redo();
	um_drop_memory();
	undo_clear_undo_cell();
	memset(&undo_system, 0, sizeof(UndoSystem));
}

Errcode undo_init(void)
{
	if (undo_system.undo_dir[0] != '\0') {
		undo_clear_all();
	}
	undo_clear_undo_cell();
	memset(&undo_system, 0, sizeof(UndoSystem));

	snprintf(undo_system.undo_dir, PATH_MAX, "%s/undo", vconfg.temp_path);

	if (!pj_folder_exists(undo_system.undo_dir)) {
		if (pj_make_dir(undo_system.undo_dir) < Success) {
			undo_system.undo_dir[0] = '\0';
			return Err_undo_create_dir;
		}
	}
	undo_restore_or_discard();
	undo_seed_names();
	return Success;
}

static int undo_run_depth;
static bool undo_run_barrier;

void undo_clear_all(void)
{
	undo_session_node = NULL;
	undo_drop_parked_redo();
	undo_clear_redo_stack();
	undo_clear_undo_stack();
	if (undo_run_depth > 0) {
		undo_run_barrier = true;
	}
}

void undo_exit(bool keep_history)
{
	if (undo_system.undo_dir[0] == '\0') {
		return;
	}
	if (keep_history && undo_save_manifest() >= Success) {
		undo_suspend();
		return;
	}
	undo_clear_all();
	um_sweep_dir(NULL, NULL); /* manifest and anything else left over */
	undo_clear_undo_cell();
}

void undo_cleanup(void)
{
	undo_clear_all();
	undo_clear_undo_cell();
}

bool undo_available(void)
{
	return undo_system.undo_head != NULL;
}

bool redo_available(void)
{
	return undo_system.redo_head != NULL;
}

uint64_t undo_stack_count(void)
{
	return undo_system.undo_count;
}

uint64_t redo_stack_count(void)
{
	return undo_system.redo_count;
}

/* Restore the saved cel and palette into the frame the node belongs to.  The
 * caller must already be on that frame. */
static Errcode undo_restore_from_cel(const UndoNode* node)
{
	Errcode err;

	err = alloc_pencel(&undo_system.undo_cel);
	if (err < Success) {
		return err;
	}

	err = load_pic(undo_get_full_path(node->filename), undo_system.undo_cel, 0, true);
	if (err < Success) {
		undo_clear_undo_cell();
		return err;
	}

	flx_clear_olays(); /* matched by the flx_draw_olays() below */
	pj_blitrect(undo_system.undo_cel, 0, 0, vb.pencel, 0, 0, vb.pencel->width, vb.pencel->height);

	if (!cmaps_same(undo_system.undo_cel->cmap, vb.pencel->cmap)) {
		pj_cmap_copy(undo_system.undo_cel->cmap, vb.pencel->cmap);
		see_cmap();
		do_color_redraw(NEW_CMAP);
	}

	undo_clear_undo_cell();

	zoom_it();
	dirties();
	flx_draw_olays();

	/* Inks, fill seeds and refit_vf read undof as the "before" state. */
	save_undo();
	return Success;
}

/* Put 'staged' in place of the (closed) temp flic and open it, all or
 * nothing: the live file is moved aside first and put back if anything
 * fails, so a failure leaves the temp flic as it was (closed) and 'staged'
 * deleted.  A rename that fails (the file held by another program) gives
 * Err_in_use: nothing was lost, and trying again may work. */
static Errcode undo_swap_in_flic(const char* staged)
{
	char live[PATH_MAX];
	char aside[PATH_MAX];
	Errcode err;

	pj_real_path(tflxname, live, sizeof(live));
	snprintf(aside, sizeof(aside), "%s", undo_get_full_path("restore.old"));
	pj_delete(aside);
	if (pj_rename(live, aside) < Success) {
		pj_delete(staged);
		return Err_in_use;
	}
	if (pj_rename(staged, live) < Success) {
		pj_delete(staged);
		pj_rename(aside, live);
		return Err_in_use;
	}
	err = otempflx_keep_settings(); /* tool settings are not undo state */
	if (err < Success) {
		close_temp_flx();
		pj_delete(live);
		pj_rename(aside, live);
		return err;
	}
	pj_delete(aside);
	return Success;
}

/* Replace the temp flic with the snapshot and put back the recorded state.
 * The caller has already taken the opposite-stack snapshot. */
static Errcode undo_restore_flic(const UndoNode* node)
{
	Errcode err;
	bool ok;
	const struct UndoFlicState* st = node->flic;
	char staged[PATH_MAX];
	Flx_overlay** olays;
	bool olays_cleared = false;

	if (st == NULL) {
		return Err_undo_load_state;
	}
	olays = undo_clone_overlays(st->overlays, st->overlays_in_table, &ok);
	if (!ok) {
		return Err_no_memory;
	}

	/* Stage a copy so the snapshot survives a failure part way through. */
	snprintf(staged, sizeof(staged), "%s", undo_get_full_path("restore.tmp"));
	err = pj_clonefile(undo_get_full_path(node->filename), staged);
	if (err < Success) {
		pj_delete(staged);
		goto fail;
	}

	flx_clear_olays();
	olays_cleared = true;
	dirty_frame = 0;
	close_temp_flx();
	err = undo_swap_in_flic(staged);
	if (err < Success) {
		otempflx_keep_settings(); /* the live flic is still in place */
		goto fail;
	}

	vs.bframe_ix = 0; /* back frame cache no longer matches the file */
	vs.frame_ix = st->frame_ix;
	vs.start_seg = st->start_seg;
	vs.stop_seg = st->stop_seg;
	free_flx_overlays(&flix);
	flix.overlays = olays;
	flix.overlays_in_table = olays ? st->overlays_in_table : 0;

	fli_abs_tseek(undof, vs.frame_ix);
	zoom_unundo();
	see_cmap();
	flx_draw_olays();
	flush_tflx();
	return Success;

fail:
	if (olays_cleared) {
		flx_draw_olays();
	}
	{
		Flxfile tmp;
		memset(&tmp, 0, sizeof(tmp));
		tmp.overlays = olays;
		tmp.overlays_in_table = st->overlays_in_table;
		free_flx_overlays(&tmp);
	}
	return err;
}
static Errcode undo_restore_cel(const UndoNode* node);
static Errcode undo_restore_celpos(const UndoNode* node);
static Errcode undo_restore_node_main(const UndoNode* node);

static Errcode undo_restore_aux(const UndoNode* node);

static Errcode undo_restore_node_parts(const UndoNode* node)
{
	Errcode err;

	err = undo_restore_node_main(node);
	if (err >= Success) {
		err = undo_restore_aux(node);
	}
	return err;
}

/* Restore a node's recorded state, all or nothing.  'rollback' is the
 * snapshot of the state being left, taken by the caller just before.  Every
 * file the node names must exist before anything is touched; if a part still
 * fails after others were applied (a damaged file), the rollback snapshot is
 * put back so the failure leaves the state as it was. */
static Errcode undo_restore_node(const UndoNode* node, const UndoNode* rollback)
{
	Errcode err;

	if (!um_node_files_exist(node)) {
		return Err_undo_load_state;
	}
	err = undo_restore_node_parts(node);
	if (err < Success && rollback != NULL) {
		undo_restore_node_parts(rollback);
	}
	if (err >= Success) {
		/* the restored state is not the saved file (a Flic restore after
		 * New would otherwise read as clean) */
		dirty_file = 1;
	}
	return err;
}

static Errcode undo_restore_node_main(const UndoNode* node)
{
	switch (node->type) {
		case UNDO_SPEED:
			flix.hdr.speed = node->speed;
			flush_tflx();
			return Success;
		case UNDO_TIME_SEGMENT:
			return undo_restore_flic(node);
		case UNDO_DRAW:
		case UNDO_FRAME:
		case UNDO_RCEL:
		case UNDO_COMPOSITE:
			return undo_restore_from_cel(node);
		case UNDO_PALETTE:
		case UNDO_POSITION:
			return Success;
		case UNDO_CEL:
			return undo_restore_cel(node);
		case UNDO_CELPOS:
			return undo_restore_celpos(node);
		case UNDO_ALT:
		case UNDO_MASK:
			return Success; /* only the aux objects */
		default:
			return Err_undo_invalid_type;
	}
}

/* Persist the current vb.pencel to the undo directory. */
static UndoNode* undo_save_frame(const UndoType type, const char* file_name)
{
	Errcode result = save_pic(undo_get_full_path(file_name), vb.pencel, 0, true);

	if (result < Success) {
		return NULL;
	}
	return undo_create_node(type, file_name);
}

/* Attach the in-memory flic state to a freshly created flic node. */
static UndoNode* undo_flic_node(const UndoType type, const char* file_name)
{
	UndoNode* node = undo_create_node(type, file_name);

	if (node != NULL) {
		node->flic = undo_capture_flic_state();
		if (node->flic == NULL) {
			free(node);
			return NULL;
		}
	}
	return node;
}

/* Copy the temp flic into the undo directory.  The bytes are copied because
 * the live file reuses records that are no longer in its index. */
static uint64_t undo_flic_snapshots;

uint64_t undo_flic_snapshot_count(void)
{
	return undo_flic_snapshots;
}

static UndoNode* undo_save_flic(const UndoType type, const char* file_name)
{
	UndoNode* node;
	Errcode left;

	/* Writing out a dirty frame leaves another frame in undof; put the
	 * current one back, as a Frame push would have it. */
	left = scrub_cur_frame();
	if (left > 0 && left - 1 != vs.frame_ix) {
		save_undo();
	}
	flush_tflx();
	/* flush_tflx leaves the index in the stdio buffer; the copy reads the
	 * file by name, so write the buffer out first. */
	if (flix.xf != NULL) {
		xfflush(flix.xf);
	}
	if (pj_clonefile(tflxname, undo_get_full_path(file_name)) < Success) {
		pj_delete(undo_get_full_path(file_name)); /* no partial snapshot */
		return NULL;
	}
	undo_flic_snapshots++;
	node = undo_flic_node(type, file_name);
	if (node == NULL) {
		pj_delete(undo_get_full_path(file_name));
	}
	return node;
}

static bool undo_type_saves_frame(const UndoType type)
{
	return type == UNDO_DRAW || type == UNDO_FRAME || type == UNDO_COMPOSITE ||
		   type == UNDO_TIME_SEGMENT || type == UNDO_SPEED;
}

/* Types that are not tied to a frame. */
static bool undo_type_is_global(const UndoType type)
{
	return type == UNDO_CEL || type == UNDO_CELPOS || type == UNDO_ALT || type == UNDO_MASK;
}

/* Does Undo/Redo of this type go to the entry's frame first?  Not for
 * objects that are not tied to a frame, nor for whole-flic entries (they
 * record the frame themselves), nor for Speed (the frame stays put). */
static bool undo_type_seeks(const UndoType type)
{
	return !undo_type_is_global(type) && type != UNDO_TIME_SEGMENT && type != UNDO_SPEED;
}

static bool undo_type_is_cel(const UndoType type)
{
	return type == UNDO_CEL || type == UNDO_CELPOS;
}

/* True when the cel's image lives in the cel temp file (as opposed to being
 * read in place from the file the user loaded). */
static bool cel_image_is_temp(void)
{
	char path[PATH_MAX * 2];
	char temp[PATH_MAX * 2];

	if (thecel->cpath == NULL) {
		return false;
	}
	/* cel_fli_name is "=:THECEL.FLC" and the path record may hold either
	 * that or the resolved form, so compare whole resolved paths: a user's
	 * file that only ends in "thecel.flc" is not the temp image. */
	return strcasecmp(pj_real_path(thecel->cpath->path, path, sizeof(path)),
					  pj_real_path(cel_fli_name, temp, sizeof(temp))) == 0;
}

static UndoNode* undo_new_cel_node(const UndoType type, const char* kind)
{
	char name[64];
	UndoNode* node;

	undo_make_name(name, sizeof(name), type == UNDO_CEL ? "cel" : "celpos", kind, "tmp");
	node = undo_create_node(type, name);
	if (node && type == UNDO_CELPOS) {
		node->filename[0] = '\0'; /* the position is held inline */
	}
	return node;
}

/* What the cel is, live:
 *  - THECEL.TMP (thecel->tpath): Celdata (position, current frame and its
 *    file offset) plus the path of the image flic.  Animator rewrites it
 *    with save_fcel_temp() when it needs the file current, so the in-memory
 *    Celdata is the truth.
 *  - The image flic: THECEL.FLC for cels made by Get/Clip/Lasso or a
 *    picture load (cel_image_is_temp()), else the user's own file a cel was
 *    loaded from, read in place.  It holds every frame of an animated cel.
 *    Either way the snapshot holds a copy, and the restore puts the copy at
 *    THECEL.FLC, so later Cel Saves of the user's file cannot break it.  A
 *    cel copied from the user's file is then pointed back at that file if
 *    it is still unchanged (undo_relink_cel).
 *  - thecel->rc: the current frame as shown.  Seeking re-reads it from the
 *    image flic, but nothing writes it back, so a Poco script drawing
 *    through GetCelScreen() changes only this copy.
 * The snapshot takes all three without touching the live files (or the user's
 * file): the Celdata is written straight into the undo directory, the image flic is
 * copied byte for byte, and the raster is saved as a pic that the restore
 * puts back over the frame it reloads. */

/* Write thecel's Celdata and path record to 'path' (THECEL.TMP format).  The
 * record always names the temp image flic (cel_fli_name), whose copy the
 * restore puts there, never the user's file: 'copy' is the byte copy of the
 * image flic held in the undo directory, whose header id the record carries. */
static Errcode undo_write_cel_info(const char* path, const char* copy)
{
	char* live = thecel->tpath;
	Flipath* live_path = thecel->cpath;
	Flipath* rec = NULL;
	Fli_id live_id = thecel->flif.hdr.id;
	char* tmp = clone_string((char*)path);
	Errcode err = Success;

	if (tmp == NULL) {
		return Err_no_memory;
	}
	if (!cel_image_is_temp()) {
		Flifile cf;

		clear_struct(&cf);
		err = pj_fli_open((char*)copy, &cf, XREADONLY);
		if (err >= Success) {
			err = alloc_flipath(cel_fli_name, &cf, &rec);
			thecel->flif.hdr.id = cf.hdr.id;
			pj_fli_close(&cf);
		}
		if (err >= Success) {
			thecel->cpath = rec;
		}
	}
	if (err >= Success) {
		thecel->tpath = tmp;
		err = save_fcel_temp(thecel);
	}
	thecel->tpath = live;
	thecel->cpath = live_path;
	thecel->flif.hdr.id = live_id;
	free_flipath(&rec);
	pj_free(tmp);
	return err;
}

#if defined(__APPLE__)
#define UNDO_MTIME_NS(sb) ((sb).st_mtimespec.tv_nsec)
#elif defined(_WIN32)
#define UNDO_MTIME_NS(sb) 0
#else
#define UNDO_MTIME_NS(sb) ((sb).st_mtim.tv_nsec)
#endif

/* Fill in size and modification time of c->path; false if it is gone. */
static bool undo_cel_source_stat(UndoCelSource* c)
{
	struct stat sb;

	if (stat(c->path, &sb) != 0) {
		return false;
	}
	c->size = (int64_t)sb.st_size;
	c->mtime_s = (int64_t)sb.st_mtime;
	c->mtime_ns = (int32_t)UNDO_MTIME_NS(sb);
	return true;
}

/* Where the live cel's image flic is, and what it is now.  Returns false if
 * the file is gone (size and time are then 0). */
static bool undo_cel_source_now(UndoCelSource* c)
{
	char real[PATH_MAX * 2];
	const bool temp = cel_image_is_temp();

	memset(c, 0, sizeof(*c));
	snprintf(c->path, sizeof(c->path), "%s",
			 pj_real_path(temp ? cel_fli_name : thecel->cpath->path, real, sizeof(real)));
	c->id = thecel->cpath->fid;
	c->user = !temp;
	return undo_cel_source_stat(c);
}

/* pa and pb point at Fli_ids, perhaps inside a packed flic header (not
 * aligned): they are copied out before they are read. */
static bool undo_fli_id_equal(const void* pa, const void* pb)
{
	Fli_id a, b;

	memcpy(&a, pa, sizeof(a));
	memcpy(&b, pb, sizeof(b));
	return a.create_time == b.create_time && a.create_user == b.create_user &&
		   a.update_time == b.update_time && a.update_user == b.update_user;
}

/* Is 'saved' (what a copy was taken from) the same image as 'now'?  When the
 * file is gone (exists false) the id is all there is to go on, and the copy
 * is then the only image left. */
static bool undo_cel_source_same(const UndoCelSource* saved, const UndoCelSource* now, bool exists)
{
	if (saved->path[0] == '\0' || strcmp(saved->path, now->path) != 0 ||
		!undo_fli_id_equal(&saved->id, &now->id)) {
		return false;
	}
	return !exists || (saved->size == now->size && saved->mtime_s == now->mtime_s &&
					   saved->mtime_ns == now->mtime_ns);
}

/* Do the two files hold the same bytes? */
static bool undo_files_identical(const char* a, const char* b)
{
	char ba[16384];
	char bb[16384];
	FILE* fa = fopen(a, "rb");
	FILE* fb = fopen(b, "rb");
	bool same = fa != NULL && fb != NULL;

	while (same) {
		size_t na = fread(ba, 1, sizeof(ba), fa);
		size_t nb = fread(bb, 1, sizeof(bb), fb);

		if (na != nb || memcmp(ba, bb, na) != 0 || ferror(fa) || ferror(fb)) {
			same = false;
		} else if (na < sizeof(ba)) {
			break;
		}
	}
	if (fa != NULL) {
		fclose(fa);
	}
	if (fb != NULL) {
		fclose(fb);
	}
	return same;
}

/* The entry being undone or redone: off its stack while the snapshot for
 * the opposite stack is taken, but its cel copy can still be shared. */
static const UndoNode* undo_node_in_flight;

/* Does entry n hold a copy of the image 'now' describes?  Path, id, size and
 * time can all match for different images (coarse or missing sub-second
 * times), so while the file exists its bytes must match the copy too. */
static bool undo_holds_cel_copy(const UndoNode* n, const UndoCelSource* now, bool exists)
{
	return n->cel_flc[0] != '\0' && undo_cel_source_same(&n->cel_src, now, exists) &&
		   (!exists || undo_files_identical(now->path, undo_get_full_path(n->cel_flc)));
}

/* An existing saved copy of the image 'now' describes, or NULL. */
static const UndoNode* undo_find_cel_copy(const UndoCelSource* now, bool exists)
{
	const UndoNode* n;
	int s;

	if (undo_node_in_flight != NULL && undo_holds_cel_copy(undo_node_in_flight, now, exists)) {
		return undo_node_in_flight;
	}
	for (s = 0; s < 2; s++) {
		for (n = s == 0 ? undo_system.undo_head : undo_system.redo_head; n != NULL; n = n->next) {
			if (undo_holds_cel_copy(n, now, exists)) {
				return n;
			}
		}
	}
	return NULL;
}

/* Copy the current cel into the undo directory.  tmp_name is a bare file
 * name ending ".tmp"; flc_name and rast_name (size bytes each) receive the
 * image flic's and the raster's names, or "", and *src what the image was
 * copied from.  The image flic is always held in the undo directory, whether
 * it is THECEL.FLC or the user's file the cel was loaded from: the user's
 * file can be rewritten by Cel Save (new Fli_id) or deleted, and the
 * snapshot must not depend on it.  Snapshot files are never written in
 * place, so when a new entry's image is one another entry already holds
 * (same file, id, size, time and bytes) the copy is shared through a hard link
 * instead of made again; so is the copy of a user's file deleted since that
 * copy was taken.  Otherwise the copy is a clone where the filesystem
 * allows.  On failure
 * nothing is left in the directory and both names are "". */
static Errcode undo_copy_cel_out(const char* tmp_name, char* flc_name, char* rast_name, size_t size,
								 UndoCelSource* src)
{
	char tmp_path[PATH_MAX];
	char flc_path[PATH_MAX];
	char shared_path[PATH_MAX];
	int base = (int)strlen(tmp_name) - 4;
	const UndoNode* shared;
	bool exists;
	Errcode err;

	flc_name[0] = '\0';
	rast_name[0] = '\0';
	memset(src, 0, sizeof(*src));
	snprintf(tmp_path, sizeof(tmp_path), "%s", undo_get_full_path(tmp_name));
	snprintf(flc_name, size, "%.*s.flc", base, tmp_name);
	snprintf(flc_path, sizeof(flc_path), "%s", undo_get_full_path(flc_name));
	if (thecel->cpath == NULL || thecel->cpath->path[0] == '\0') {
		err = Err_bad_input;
	} else {
		UndoCelSource now;

		exists = undo_cel_source_now(&now);
		/* The snapshot an undo or redo takes of the current state is what
		 * a failed restore rolls back to, so it must not share a file with
		 * the entries; it shares only when the live image is gone and an
		 * existing copy is all there is. */
		shared = exists && undo_node_in_flight != NULL ? NULL : undo_find_cel_copy(&now, exists);
		if (shared != NULL) {
			snprintf(shared_path, sizeof(shared_path), "%s", undo_get_full_path(shared->cel_flc));
			err = pj_linkfile(shared_path, flc_path);
			*src = shared->cel_src;
		} else if (exists) {
			err = pj_clonefile(now.path, flc_path);
			*src = now;
		} else {
			err = Err_no_file;
		}
	}
	if (err >= Success) {
		err = undo_write_cel_info(tmp_path, flc_path);
	}
	if (err >= Success && thecel->rc != NULL) {
		snprintf(rast_name, size, "%.*s.pic", base, tmp_name);
		err = save_pic(undo_get_full_path(rast_name), thecel->rc, 0, true);
	}
	if (err < Success) {
		pj_delete(tmp_path);
		pj_delete(flc_path);
		flc_name[0] = '\0';
		memset(src, 0, sizeof(*src));
		if (rast_name[0] != '\0') {
			pj_delete(undo_get_full_path(rast_name));
			rast_name[0] = '\0';
		}
	}
	return err;
}

/* Snapshot the current cel (files and all), or record that there is none. */
static UndoNode* undo_save_cel(const char* kind)
{
	UndoNode* node = undo_new_cel_node(UNDO_CEL, kind);
	Errcode err;

	if (node == NULL) {
		return NULL;
	}
	if (thecel == NULL) {
		node->filename[0] = '\0';
		return node;
	}

	err = undo_copy_cel_out(node->filename, node->cel_flc, node->cel_rast, sizeof(node->cel_flc),
							&node->cel_src);
	if (err < Success) {
		node->filename[0] = '\0';
		undo_free_node(node);
		return NULL;
	}
	return node;
}

/* Where the live cel files wait while a restore is in progress. */
static char cel_name_held[] = "=:THECEL.UHT";
static char cel_fli_name_held[] = "=:THECEL.UHF";

/* Move a live cel file aside; *held says whether there was one. */
static Errcode undo_hold_cel_file(char* live, char* held_name, bool* held)
{
	*held = false;
	pj_delete(held_name);
	if (!pj_exists(live)) {
		return Success;
	}
	if (pj_rename(live, held_name) < Success) {
		return Err_undo_load_state;
	}
	*held = true;
	return Success;
}

static void undo_unhold_cel_file(char* live, char* held_name, bool held)
{
	if (held) {
		pj_delete(live);
		pj_rename(held_name, live);
	}
}

/* A restored cel reads its image from THECEL.FLC.  If the image was copied
 * from the user's own file and that file is still exactly what was copied
 * (same header id, size and modification time), point the cel back at it,
 * as it was before, so Cel Save and the file prompt still know the file.
 * Best effort: on any failure the cel keeps the THECEL.FLC copy. */
static void undo_relink_cel(const UndoCelSource* src)
{
	UndoCelSource now;
	Flifile cf;
	Flipath* rec = NULL;
	Flipath* temp_path;
	Fli_id temp_id;

	if (thecel == NULL || !src->user || src->path[0] == '\0' || thecel->cpath == NULL) {
		return;
	}
	now = *src;
	if (!undo_cel_source_stat(&now) || now.size != src->size || now.mtime_s != src->mtime_s ||
		now.mtime_ns != src->mtime_ns) {
		return;
	}
	clear_struct(&cf);
	if (pj_fli_open(now.path, &cf, XREADONLY) < Success) {
		return;
	}
	if (undo_fli_id_equal(&cf.hdr.id, &src->id) && cf.hdr.width == thecel->rc->width &&
		cf.hdr.height == thecel->rc->height && alloc_flipath(now.path, &cf, &rec) >= Success) {
		pj_fli_close(&thecel->flif);
		temp_path = thecel->cpath;
		temp_id = thecel->flif.hdr.id;
		thecel->cpath = rec;
		thecel->flif.hdr.id = cf.hdr.id;
		if (save_fcel_temp(thecel) >= Success) {
			free_flipath(&temp_path);
			pj_delete(cel_fli_name);
		} else {
			/* save_fcel_temp deleted THECEL.TMP; put the old record back */
			thecel->cpath = temp_path;
			thecel->flif.hdr.id = temp_id;
			free_flipath(&rec);
			save_fcel_temp(thecel);
		}
	}
	pj_fli_close(&cf);
}

/* Replace the cel with the saved copy (tmp "" = no cel).  The current cel
 * and its files are set aside, not freed, until the saved one has loaded;
 * if anything fails they are put back as they were. */
static Errcode undo_restore_cel_files(const char* tmp, const char* flc, const char* rast,
									  const UndoCelSource* src)
{
	Flicel* old;
	bool held_tmp, held_flc;
	Errcode err;

	flx_clear_olays();
	if (tmp[0] == '\0') {
		/* Not noask_delete_the_cel(): that would push a new undo step. */
		free_the_cel();
		pj_delete(cel_name);
		pj_delete(cel_fli_name);
		set_trd_maxmem();
		flx_draw_olays();
		return Success;
	}

	old = thecel;
	if (old != NULL) {
		pj_fli_close(&old->flif); /* reopened on demand */
	}
	err = undo_hold_cel_file(cel_name, cel_name_held, &held_tmp);
	if (err >= Success) {
		err = undo_hold_cel_file(cel_fli_name, cel_fli_name_held, &held_flc);
		if (err < Success) {
			undo_unhold_cel_file(cel_name, cel_name_held, held_tmp);
		}
	}
	if (err < Success) {
		flx_draw_olays();
		return err;
	}

	thecel = NULL;
	err = pj_copyfile(undo_get_full_path(tmp), cel_name);
	if (err >= Success && flc[0] != '\0') {
		/* a clone or copy, never a link: THECEL.FLC is written in place */
		err = pj_clonefile(undo_get_full_path(flc), cel_fli_name);
	}
	if (err >= Success) {
		err = load_temp_fcel(cel_name, &thecel);
	}
	if (err >= Success && rast[0] != '\0') {
		/* the frame as it was shown, which the image file may not hold */
		err = load_pic(undo_get_full_path(rast), thecel->rc, 0, true);
	}

	if (err < Success) {
		free_the_cel();
		pj_delete(cel_name);
		pj_delete(cel_fli_name);
		undo_unhold_cel_file(cel_name, cel_name_held, held_tmp);
		undo_unhold_cel_file(cel_fli_name, cel_fli_name_held, held_flc);
		thecel = old;
	} else {
		free_fcel(&old);
		pj_delete(cel_name_held);
		pj_delete(cel_fli_name_held);
		undo_relink_cel(src);
	}
	flx_draw_olays();
	return err;
}

static Errcode undo_restore_cel(const UndoNode* node)
{
	return undo_restore_cel_files(node->filename, node->cel_flc, node->cel_rast, &node->cel_src);
}

static Errcode undo_restore_celpos(const UndoNode* node)
{
	if (thecel == NULL) {
		return Err_bad_input;
	}
	flx_clear_olays();
	put_fcelpos(thecel, &node->cel_pos);
	refresh_flicel_pos(thecel);
	flx_draw_olays();
	return Success;
}

static int undo_modal_depth;

void undo_modal_enter(void)
{
	undo_modal_depth++;
}

void undo_modal_leave(void)
{
	if (undo_modal_depth > 0) {
		undo_modal_depth--;
	}
}

/* The cel menu (cmcb) and the tween, optics and text editors keep their own
 * modal undo; the global stack is off while any of them is open. */
bool undo_global_suspended(void)
{
	return cmcb != NULL || undo_modal_depth > 0;
}

static int undo_commit_depth;

void undo_commit_enter(void)
{
	undo_commit_depth++;
}

void undo_commit_leave(void)
{
	if (undo_commit_depth > 0) {
		undo_commit_depth--;
	}
}

static Errcode push_cel_to_stack(const UndoType type, bool to_redo, const Fcelpos* pos)
{
	UndoNode* node;
	const char* kind = to_redo ? "redo" : "undo";

	if (undo_system.undo_dir[0] == '\0') {
		return Err_undo_init;
	}
	if (type == UNDO_CEL) {
		node = undo_save_cel(kind);
	} else {
		node = undo_new_cel_node(type, kind);
		if (node != NULL) {
			if (pos != NULL) {
				node->cel_pos = *pos;
			} else if (thecel != NULL) {
				get_fcelpos(thecel, &node->cel_pos);
			} else {
				undo_free_node(node);
				return Err_bad_input;
			}
		}
	}
	if (node == NULL) {
		return Err_undo_save_state;
	}
	if (to_redo) {
		redo_push_node(node);
	} else {
		undo_push_node(node);
	}
	return Success;
}

static void undo_aux_name(char* buf, size_t size, const char* what, const char* kind)
{
	undo_make_name(buf, size, what, kind, "tmp");
}

/* Cel position to record for UNDO_AUX_CELPOS instead of the current one. */
static const Fcelpos* undo_celpos_override;

/* undo_cel_before_enter: the cel as it was before the operation running now. */
static int undo_cel_before_depth;
static Fcelpos undo_cel_before_pos;
static SHORT undo_cel_before_frame;

void undo_cel_before_enter(const Fcelpos* pos, SHORT frame)
{
	if (undo_cel_before_depth++ == 0) {
		undo_cel_before_pos = *pos;
		undo_cel_before_frame = frame;
	}
}

void undo_cel_before_leave(void)
{
	if (undo_cel_before_depth > 0) {
		undo_cel_before_depth--;
	}
}

/* An undo entry made inside undo_cel_before_enter/leave also takes the cel
 * back to where it was and to the frame it showed. */
static void undo_capture_cel_before(UndoNode* node)
{
	if (undo_cel_before_depth > 0 && thecel != NULL) {
		node->aux |= UNDO_AUX_CELPOS | UNDO_AUX_CELFRAME;
		node->cel_pos = undo_cel_before_pos;
		node->cel_frame = undo_cel_before_frame;
	}
}

/* Snapshot the swap screen and/or mask into the node ("" file = absent). */
static Errcode undo_capture_aux(UndoNode* node, unsigned aux, const char* kind)
{
	Errcode err;

	if (aux & UNDO_AUX_CEL) {
		node->aux |= UNDO_AUX_CEL;
		if (thecel != NULL) {
			undo_aux_name(node->cel_file, sizeof(node->cel_file), "acel", kind);
			err = undo_copy_cel_out(node->cel_file, node->cel_flc, node->cel_rast, sizeof(node->cel_flc),
									&node->cel_src);
			if (err < Success) {
				node->cel_file[0] = '\0';
				return err;
			}
		}
	}
	if (aux & UNDO_AUX_CELPOS) {
		/* Only a position that was really recorded; zeros would move a
		 * cel made later to the corner. */
		if (undo_celpos_override != NULL) {
			node->aux |= UNDO_AUX_CELPOS;
			node->cel_pos = *undo_celpos_override;
		} else if (thecel != NULL) {
			node->aux |= UNDO_AUX_CELPOS;
			get_fcelpos(thecel, &node->cel_pos);
		}
	}
	if ((aux & UNDO_AUX_CELFRAME) && thecel != NULL) {
		node->aux |= UNDO_AUX_CELFRAME;
		node->cel_frame = thecel->cd.cur_frame;
	}

	if (aux & UNDO_AUX_ALT) {
		node->aux |= UNDO_AUX_ALT;
		if (vl.alt_cel != NULL) {
			undo_aux_name(node->alt_file, sizeof(node->alt_file), "alt", kind);
			err = save_pic(undo_get_full_path(node->alt_file), vl.alt_cel, 0, true);
			if (err < Success) {
				node->alt_file[0] = '\0';
				return err;
			}
		}
	}
	if (aux & UNDO_AUX_MASK) {
		node->aux |= UNDO_AUX_MASK;
		node->make_mask = vs.make_mask;
		node->use_mask = vs.use_mask;
		if (mask_rast != NULL) {
			undo_aux_name(node->mask_file, sizeof(node->mask_file), "mask", kind);
			err = save_the_mask(undo_get_full_path(node->mask_file));
			if (err < Success) {
				node->mask_file[0] = '\0';
				return err;
			}
		} else if (mask_is_present()) {
			/* push_most has swapped the mask out to disk for the operation;
			 * the copy there is the mask as it was. */
			undo_aux_name(node->mask_file, sizeof(node->mask_file), "mask", kind);
			err = pj_copyfile(mask_name, undo_get_full_path(node->mask_file));
			if (err < Success) {
				node->mask_file[0] = '\0';
				return err;
			}
		}
	}
	return Success;
}

/* Put back the swap screen / mask the node carries.  Calls the primitives
 * directly: the user-level routines would push new undo steps. */
static Errcode undo_restore_aux(const UndoNode* node)
{
	Errcode err = Success;

	if (node->aux & UNDO_AUX_CEL) {
		err = undo_restore_cel_files(node->cel_file, node->cel_flc, node->cel_rast, &node->cel_src);
		if (err < Success) {
			return err;
		}
	}
	if ((node->aux & (UNDO_AUX_CELPOS | UNDO_AUX_CELFRAME)) && thecel != NULL) {
		flx_clear_olays();
		if (node->aux & UNDO_AUX_CELFRAME) {
			err = seek_fcel_frame(thecel, node->cel_frame);
		}
		if (node->aux & UNDO_AUX_CELPOS) {
			put_fcelpos(thecel, &node->cel_pos);
			refresh_flicel_pos(thecel);
		}
		flx_draw_olays();
		if (err < Success) {
			return err;
		}
	}
	if (node->aux & UNDO_AUX_ALT) {
		pj_rcel_free(vl.alt_cel);
		vl.alt_cel = NULL;
		pj_delete(alt_name);
		if (node->alt_file[0] != '\0') {
			err = alloc_pencel(&vl.alt_cel);
			if (err >= Success) {
				err = load_pic(undo_get_full_path(node->alt_file), vl.alt_cel, 0, true);
			}
			if (err < Success) {
				pj_rcel_free(vl.alt_cel);
				vl.alt_cel = NULL;
				return err;
			}
		}
		set_trd_maxmem();
	}
	if (node->aux & UNDO_AUX_MASK) {
		if (node->mask_file[0] != '\0') {
			err = load_the_mask(undo_get_full_path(node->mask_file));
			if (err < Success) {
				free_the_mask();
				return err;
			}
		} else {
			free_the_mask();
		}
		vs.make_mask = node->make_mask;
		vs.use_mask = node->use_mask;
		set_trd_maxmem();
	}
	return err;
}

/* Snapshot the current frame onto one of the stacks without clearing redo.
 * 'aux' adds swap screen / mask snapshots to the node. */
static Errcode push_to_stack_aux(const UndoType type, bool to_redo, unsigned aux)
{
	UndoNode* node;
	const char* kind = to_redo ? "redo" : "undo";

	if (undo_system.undo_dir[0] == '\0') {
		return Err_undo_init;
	}
	if (undo_type_is_cel(type)) {
		return push_cel_to_stack(type, to_redo, NULL);
	}
	if (type == UNDO_ALT || type == UNDO_MASK) {
		node = undo_create_node(type, "");
		if (node == NULL) {
			return Err_undo_no_node;
		}
		if (undo_capture_aux(node, type == UNDO_ALT ? UNDO_AUX_ALT : UNDO_AUX_MASK, kind) < Success) {
			undo_free_node(node);
			return Err_undo_save_state;
		}
		if (to_redo) {
			redo_push_node(node);
		} else {
			undo_push_node(node);
		}
		return Success;
	}

	switch (type) {
		case UNDO_DRAW:
		case UNDO_FRAME:
		case UNDO_COMPOSITE:
		case UNDO_TIME_SEGMENT:
		case UNDO_SPEED:
			break;
		case UNDO_RCEL:
		case UNDO_PALETTE:
		case UNDO_POSITION:
			return Success; /* not implemented yet */
		default:
			return Err_undo_invalid_type;
	}

	if (type == UNDO_SPEED) {
		node = undo_create_node(type, "");
		if (!node) {
			return Err_undo_no_node;
		}
		node->speed = flix.hdr.speed;
	} else if (type == UNDO_TIME_SEGMENT) {
		node = undo_save_flic(type, undo_generate_filename(type, to_redo ? "redo" : "undo"));
	} else {
		node = undo_save_frame(type, undo_generate_filename(type, to_redo ? "redo" : "undo"));
	}
	if (!node) {
		return Err_undo_save_state;
	}
	if (aux != 0 && undo_capture_aux(node, aux, kind) < Success) {
		undo_free_node(node);
		return Err_undo_save_state;
	}
	if (!to_redo) {
		undo_capture_cel_before(node);
	}
	if (to_redo) {
		redo_push_node(node);
	} else {
		undo_push_node(node);
	}
	return Success;
}

static Errcode push_to_stack(const UndoType type, bool to_redo)
{
	unsigned aux = 0;

	/* While making a mask, a drawing step also keeps the mask. */
	if (undo_type_saves_frame(type) && vs.make_mask) {
		aux |= UNDO_AUX_MASK;
	}
	return push_to_stack_aux(type, to_redo, aux);
}

/* Is a push of this type dropped right now?  A Poco run drops everything (the
 * run is one entry made before it).  A modal editor with its own undo drops
 * frame and object entries, but not the whole-flic ones: those come from
 * commits (render, time menu) the editor cannot undo.  undo_commit_enter
 * lifts the suspension for a single-frame render. */
static bool undo_push_blocked(UndoType type)
{
	if (undo_run_depth > 0 || undo_session_node != NULL) {
		return true; /* the run's or the editor session's entry covers it */
	}
	if (!undo_global_suspended() || undo_commit_depth > 0) {
		return false;
	}
	return type != UNDO_TIME_SEGMENT && type != UNDO_SPEED;
}

void undo_run_enter(void)
{
	if (undo_run_depth++ == 0) {
		undo_run_barrier = false;
	}
}

bool undo_run_take_barrier(void)
{
	bool hit = undo_run_barrier;

	undo_run_barrier = false;
	return hit;
}

void undo_run_leave(void)
{
	if (undo_run_depth > 0) {
		undo_run_depth--;
	}
}

/* ---- Modal editor sessions ----
 *
 * A visit to the Anim Cel menu, Tween or Optics is one undo step.  On entry
 * the whole scene is snapshotted (temp flic, cel, mask, swap screen; the
 * cmap travels with the frames) as an ordinary Flic entry, and Redo is
 * parked.  Inside, every push is dropped (the editors keep their own local
 * undo).  On leaving, the entry stays if anything changed, which makes the
 * loss of Redo final; otherwise it is popped and Redo comes back.
 *
 * "Changed" compares content, not file layout: a hash of every frame's
 * record in the temp flic, frame count and speed; the current frame as
 * shown, if it has not been written back; and the cel, mask and swap screen
 * snapshotted again and compared with the entry's copies byte for byte. */

#define UNDO_SESSION_AUX (UNDO_AUX_ALT | UNDO_AUX_MASK | UNDO_AUX_CEL)

typedef struct UndoSceneSig {
	uint64_t frames; /* hash of the frame records, count and speed */
	uint64_t pencel; /* hash of the current frame's pixels and cmap */
	int frame_ix;
	bool ok;
} UndoSceneSig;

static UndoSceneSig undo_session_sig;

static uint64_t undo_hash(uint64_t h, const void* data, size_t size)
{
	const unsigned char* p = data;
	size_t i;

	for (i = 0; i < size; i++) {
		h = (h ^ p[i]) * 1099511628211ULL;
	}
	return h;
}

static bool undo_scene_sig(UndoSceneSig* sig)
{
	uint64_t h = 1469598103934665603ULL;
	Pixel* line;
	void* buf = NULL;
	long bufsize = 0;
	int i, y;

	memset(sig, 0, sizeof(*sig));
	if (flix.xf == NULL || flix.idx == NULL || vb.pencel == NULL) {
		return false;
	}
	h = undo_hash(h, &flix.hdr.frame_count, sizeof(flix.hdr.frame_count));
	h = undo_hash(h, &flix.hdr.speed, sizeof(flix.hdr.speed));
	for (i = 0; i < flix.hdr.frame_count && i < flix.hdr.frames_in_table; i++) {
		const Flx* f = &flix.idx[i];

		h = undo_hash(h, &f->fsize, sizeof(f->fsize));
		if (f->fsize <= 0) {
			continue;
		}
		if (f->fsize > bufsize) {
			free(buf);
			bufsize = f->fsize;
			buf = malloc(bufsize);
			if (buf == NULL) {
				return false;
			}
		}
		if (xffreadoset(flix.xf, buf, f->foff, f->fsize) < Success) {
			free(buf);
			return false;
		}
		h = undo_hash(h, buf, f->fsize);
	}
	free(buf);
	sig->frames = h;

	line = malloc(vb.pencel->width * sizeof(Pixel));
	if (line == NULL) {
		return false;
	}
	h = 1469598103934665603ULL;
	for (y = 0; y < vb.pencel->height; y++) {
		pj_get_hseg(vb.pencel, line, 0, y, vb.pencel->width);
		h = undo_hash(h, line, vb.pencel->width * sizeof(Pixel));
	}
	free(line);
	h = undo_hash(h, vb.pencel->cmap->ctab, COLORS * sizeof(Rgb3));
	sig->pencel = h;
	sig->frame_ix = vs.frame_ix;
	sig->ok = true;
	return true;
}

/* Is byte 'pos' of a flic one of its header's create or update times? */
static bool undo_is_fli_time(long pos)
{
	const long ct = (long)offsetof(Fli_head, id.create_time);
	const long ut = (long)offsetof(Fli_head, id.update_time);

	return (pos >= ct && pos < ct + (long)sizeof(LONG)) ||
		   (pos >= ut && pos < ut + (long)sizeof(LONG));
}

/* Are two files (names in the undo directory, "" for none) the same?  With
 * 'untimed' they are flics (cel records written by save_fcel_temp) whose
 * header create and update times are left out: those say when the record was
 * written, not what it holds, so two captures of an unchanged cel taken in
 * different seconds are the same. */
static bool undo_same_file_as(const char* a, const char* b, bool untimed)
{
	char pa[PATH_MAX];
	FILE* fa;
	FILE* fb;
	bool same = true;
	long pos = 0;
	int ca, cb;

	if (a[0] == '\0' || b[0] == '\0') {
		return a[0] == b[0];
	}
	if (strcmp(a, b) == 0) {
		return true;
	}
	snprintf(pa, sizeof(pa), "%s", undo_get_full_path(a));
	fa = fopen(pa, "rb");
	fb = fopen(undo_get_full_path(b), "rb");
	if (fa == NULL || fb == NULL) {
		same = false;
	} else {
		do {
			ca = getc(fa);
			cb = getc(fb);
			if (ca != cb && (!untimed || ca == EOF || cb == EOF || !undo_is_fli_time(pos))) {
				same = false;
				break;
			}
			pos++;
		} while (ca != EOF);
		if (ferror(fa) || ferror(fb)) {
			same = false;
		}
	}
	if (fa != NULL) {
		fclose(fa);
	}
	if (fb != NULL) {
		fclose(fb);
	}
	return same;
}

static bool undo_same_file(const char* a, const char* b)
{
	return undo_same_file_as(a, b, false);
}

/* The image flic copy (cel_flc) is compared whole: its header id is the
 * image's own identity, which undo_relink_cel matches against the user's
 * file, and it changes only when the image is written. */
/* Is the scene different from what the session entry holds? */
static bool undo_session_changed(const UndoNode* node)
{
	UndoSceneSig now;
	UndoNode* after;
	bool changed;

	flx_clear_olays();
	if (!undo_scene_sig(&now) || !undo_session_sig.ok || now.frames != undo_session_sig.frames) {
		flx_draw_olays();
		return true;
	}
	/* The frame on screen: it is in the flic unless it is dirty. */
	if (dirty_frame &&
		(now.frame_ix != undo_session_sig.frame_ix || now.pencel != undo_session_sig.pencel)) {
		flx_draw_olays();
		return true;
	}
	flx_draw_olays();

	after = undo_create_node(UNDO_TIME_SEGMENT, "");
	if (after == NULL) {
		return true;
	}
	if (undo_capture_aux(after, UNDO_SESSION_AUX, "sess") < Success) {
		undo_free_node(after);
		return true;
	}
	changed = after->make_mask != node->make_mask || after->use_mask != node->use_mask ||
			  !undo_same_file(after->mask_file, node->mask_file) ||
			  !undo_same_file(after->alt_file, node->alt_file) ||
			  !undo_same_file_as(after->cel_file, node->cel_file, true) ||
			  !undo_same_file(after->cel_flc, node->cel_flc) ||
			  !undo_same_file(after->cel_rast, node->cel_rast);
	undo_free_node(after); /* a shared cel copy is a hard link: the node keeps its own */
	return changed;
}

void undo_session_begin(void)
{
	if (undo_session_depth++ == 0) {
		undo_session_node = NULL;
		if (undo_system.undo_dir[0] != '\0' && undo_run_depth == 0 && !undo_global_suspended()) {
			flx_clear_olays();
			save_undo();
			if (push_to_stack_aux(UNDO_TIME_SEGMENT, false, UNDO_SESSION_AUX) >= Success) {
				undo_session_node = undo_system.undo_head;
				undo_park_redo(undo_system.undo_head->next);
				if (!undo_scene_sig(&undo_session_sig)) {
					undo_session_sig.ok = false;
				}
			}
			flx_draw_olays();
		}
	}
	undo_modal_enter();
}

void undo_session_end(void)
{
	const UndoNode* node;

	undo_modal_leave();
	if (undo_session_depth == 0 || --undo_session_depth > 0) {
		return;
	}
	node = undo_session_node;
	undo_session_node = NULL;
	if (node == NULL || node != undo_system.undo_head) {
		return; /* no entry, or a barrier took it */
	}
	if (!undo_session_changed(node)) {
		undo_pop(); /* nothing to undo: Redo comes back */
	}
	undo_redo_redraw_buttons();
}

static Errcode undo_push_aux_inner(const UndoType type, unsigned aux);
static Errcode undo_push_aux_noclear(const UndoType type, unsigned aux, bool clear_redo);

static Errcode undo_push_aux(const UndoType type, unsigned aux)
{
	Errcode err = undo_push_aux_inner(type, aux);

	undo_redo_redraw_buttons();
	return err;
}

static Errcode undo_push_aux_inner(const UndoType type, unsigned aux)
{
	return undo_push_aux_noclear(type, aux, true);
}

static Errcode undo_push_aux_noclear(const UndoType type, unsigned aux, bool clear_redo)
{
	Errcode err;

	if (undo_push_blocked(type)) {
		return UNDO_PUSH_SKIPPED;
	}
	if (aux == 0) {
		err = push_to_stack(type, false);
	} else {
		err = push_to_stack_aux(type, false, aux);
	}

	/* A new user operation invalidates anything that could be redone
	 * (parked until the entry is known to stay). */
	if (clear_redo && err >= Success && (undo_type_saves_frame(type) || undo_type_is_global(type))) {
		undo_park_redo(undo_system.undo_head->next);
	}
	return err;
}

Errcode undo_push(const UndoType type)
{
	return undo_push_aux(type, 0);
}

Errcode undo_push_keep_redo(const UndoType type)
{
	Errcode err = undo_push_aux_noclear(type, 0, false);

	undo_redo_redraw_buttons();
	return err;
}

void undo_discard_redo(void)
{
	undo_clear_redo_stack();
	undo_redo_redraw_buttons();
}

Errcode undo_refuse_failed_push(Errcode push_result)
{
	if (push_result >= Success || push_result == Err_undo_init) {
		return Success;
	}
	errline(push_result, "%s", "Can't do that: the current state could not be saved for Undo.");
	return Err_reported;
}

Errcode undo_begin_aux(const UndoType type, unsigned aux)
{
	save_undo();
	return undo_push_aux(type, aux);
}

Errcode undo_push_cel_position(const Fcelpos* before)
{
	Errcode err;

	if (undo_push_blocked(UNDO_CELPOS)) {
		return UNDO_PUSH_SKIPPED;
	}
	err = push_cel_to_stack(UNDO_CELPOS, false, before);
	if (err >= Success) {
		undo_park_redo(undo_system.undo_head->next);
	}
	undo_redo_redraw_buttons();
	return err;
}

Errcode undo_begin_frame_celpos(const Fcelpos* before)
{
	Errcode err;

	save_undo();
	undo_celpos_override = before;
	err = undo_push_aux(UNDO_FRAME, UNDO_AUX_CELPOS);
	undo_celpos_override = NULL;
	return err;
}

Errcode undo_begin(const UndoType type)
{
	save_undo();
	return undo_push(type);
}

/* What undo_adopt_begin recorded for the next adopt push. */
static UndoNode undo_adopt_aux;
static bool undo_adopt_aux_taken;

void undo_adopt_cancel(void)
{
	if (undo_adopt_aux_taken && undo_adopt_aux.mask_file[0] != '\0') {
		pj_delete(undo_get_full_path(undo_adopt_aux.mask_file));
	}
	memset(&undo_adopt_aux, 0, sizeof(undo_adopt_aux));
	undo_adopt_aux_taken = false;
}

Errcode undo_adopt_begin(void)
{
	Errcode err;

	undo_adopt_cancel();
	if (undo_system.undo_dir[0] == '\0' || undo_push_blocked(UNDO_TIME_SEGMENT) || !vs.make_mask) {
		return Success;
	}
	err = undo_capture_aux(&undo_adopt_aux, UNDO_AUX_MASK, "undo");
	if (err < Success) {
		undo_adopt_cancel();
		return err;
	}
	undo_adopt_aux_taken = true;
	return Success;
}

static Errcode undo_push_flic_adopt_inner(const char* old_file);

Errcode undo_push_flic_adopt(const char* old_file)
{
	Errcode err = undo_push_flic_adopt_inner(old_file);

	undo_redo_redraw_buttons();
	return err;
}

static Errcode undo_push_flic_adopt_inner(const char* old_file)
{
	const char* name;
	char real[PATH_MAX];
	UndoNode* node;

	if (undo_system.undo_dir[0] == '\0') {
		undo_adopt_cancel();
		return Err_undo_init;
	}
	if (undo_push_blocked(UNDO_TIME_SEGMENT)) {
		undo_adopt_cancel();
		pj_delete(old_file);
		return UNDO_PUSH_SKIPPED;
	}
	old_file = pj_real_path(old_file, real, sizeof(real));
	name = undo_generate_filename(UNDO_TIME_SEGMENT, "undo");
	if (pj_rename(old_file, undo_get_full_path(name)) < Success) {
		/* e.g. different volume */
		if (pj_copyfile(old_file, undo_get_full_path(name)) < Success) {
			pj_delete(undo_get_full_path(name));
			undo_adopt_cancel();
			return Err_undo_save_state;
		}
		pj_delete(old_file);
	}
	node = undo_flic_node(UNDO_TIME_SEGMENT, name);
	if (node == NULL) {
		pj_delete(undo_get_full_path(name));
		undo_adopt_cancel();
		return Err_undo_save_state;
	}
	undo_capture_cel_before(node);
	if (undo_adopt_aux_taken) {
		/* The mask as it was before the operation; the node owns the file. */
		node->aux |= UNDO_AUX_MASK;
		node->make_mask = undo_adopt_aux.make_mask;
		node->use_mask = undo_adopt_aux.use_mask;
		memcpy(node->mask_file, undo_adopt_aux.mask_file, sizeof(node->mask_file));
		undo_adopt_aux.mask_file[0] = '\0';
	}
	undo_adopt_cancel();
	undo_push_node(node);
	undo_park_redo(node->next);
	return Success;
}

Errcode redo_push(const UndoType type)
{
	return push_to_stack(type, true);
}

void undo_pop(void)
{
	UndoNode* node = undo_system.undo_head;

	if (node == NULL) {
		return;
	}
	undo_system.undo_head = node->next;
	if (undo_system.undo_count > 0) {
		undo_system.undo_count--;
	}
	undo_free_node(node);
	undo_unpark_redo();
}

void redo_pop(void)
{
	UndoNode* node = undo_system.redo_head;

	if (node == NULL) {
		return;
	}
	undo_system.redo_head = node->next;
	if (undo_system.redo_count > 0) {
		undo_system.redo_count--;
	}
	undo_free_node(node);
}

/* A Flic entry at the top of one stack was dropped.  The frame entries
 * under it, down to the next Flic entry, were recorded against the flic as
 * that step found it (undo) or left it (redo): frame numbers and frame count
 * may no longer match, so they would land on the wrong frames.  Drop them.
 * Entries not tied to a frame (cel, swap screen, mask, speed) and older Flic
 * entries, which restore the whole flic, stay.  True if any was dropped. */
static bool undo_drop_frame_entries_past(bool from_redo)
{
	UndoNode** link = from_redo ? &undo_system.redo_head : &undo_system.undo_head;
	uint64_t* count = from_redo ? &undo_system.redo_count : &undo_system.undo_count;
	bool dropped = false;

	while (*link != NULL && (*link)->type != UNDO_TIME_SEGMENT) {
		UndoNode* n = *link;

		if (undo_type_is_global(n->type) || n->type == UNDO_SPEED) {
			link = &n->next;
			continue;
		}
		*link = n->next;
		if (*count > 0) {
			(*count)--;
		}
		undo_free_node(n);
		dropped = true;
	}
	return dropped;
}

/* An entry could not be restored.  The restore has already put the state
 * back as it was (undo_restore_node) and the snapshot taken for the opposite
 * stack is gone, so the state, the other stack and every older entry are
 * untouched.  The entry itself is dropped and the error reported once, so a
 * damaged entry cannot block the history under it (it could never be
 * restored, and undo would fail on it forever).  Running out of memory and
 * a file held by another program (Err_in_use) are transient, so that entry
 * is kept for another try.  A dropped Flic entry also takes the frame
 * entries beyond it (undo_drop_frame_entries_past).  'node' is already
 * unlinked from its stack. */
static Errcode undo_entry_failed(UndoNode* node, Errcode err, bool from_redo)
{
	const bool keep = err == Err_no_memory || err == Err_in_use;
	bool dropped_more = false;

	if (!keep && node->type == UNDO_TIME_SEGMENT) {
		dropped_more = undo_drop_frame_entries_past(from_redo);
	}
	if (keep) {
		if (from_redo) {
			node->next = undo_system.redo_head;
			undo_system.redo_head = node;
			undo_system.redo_count++;
		} else {
			node->next = undo_system.undo_head;
			undo_system.undo_head = node;
			undo_system.undo_count++;
		}
	} else {
		undo_free_node(node);
	}
	if (keep) {
		errline(err, "%s", from_redo ? "Can't redo right now; the step was kept, try again."
									 : "Can't undo right now; the step was kept, try again.");
	} else if (dropped_more) {
		errline(err, "%s", from_redo ? "Can't redo: the saved state could not be restored; the step and the frame steps after it were dropped."
									 : "Can't undo: the saved state could not be restored; the step and the frame steps before it were dropped.");
	} else if (err != Err_invalid_id) { /* load_temp_fcel already told the user */
		errline(err, "%s", from_redo ? "Can't redo: the saved state could not be restored; the step was dropped."
									 : "Can't undo: the saved state could not be restored; the step was dropped.");
	}
	return err;
}

/* The current state could not be saved for the opposite stack, so nothing
 * was changed.  The entry is fine and goes back where it was. */
static Errcode undo_capture_failed(UndoNode* node, Errcode err, bool from_redo)
{
	if (from_redo) {
		node->next = undo_system.redo_head;
		undo_system.redo_head = node;
		undo_system.redo_count++;
	} else {
		node->next = undo_system.undo_head;
		undo_system.undo_head = node;
		undo_system.undo_count++;
	}
	errline(err, "%s", from_redo ? "Can't redo: the current state could not be saved for Undo."
								 : "Can't undo: the current state could not be saved for Redo.");
	return err;
}

static Errcode undo_perform_inner(void);

Errcode undo_perform(void)
{
	Errcode err = undo_perform_inner();

	undo_redo_redraw_buttons();
	return err;
}

/* Inside a modal editor (Optics, Tween, the cel menu, the text editor) the
 * global history is off for Undo and Redo as well as for pushes, however
 * they are reached (ink or options panel, keys).  A commit bracket does not
 * lift this: it exists for pushes only. */
static bool undo_perform_blocked(void)
{
	return undo_global_suspended();
}

static Errcode undo_perform_inner(void)
{
	UndoNode* node;
	Errcode err;

	if (undo_perform_blocked()) {
		return Err_undo_no_operation;
	}
	if (!undo_available()) {
		return Err_undo_no_operation;
	}
	undo_drop_parked_redo(); /* an aborted operation can no longer get it back */

	node = undo_system.undo_head;
	undo_system.undo_head = node->next;
	undo_system.undo_count--;

	/* Go to the entry's frame first (this writes back the frame we leave), so
	 * the redo snapshot and the restore both act on the right frame.  A whole
	 * flic snapshot records and restores the frame index itself, so the
	 * opposite entry must see the frame we are on now. */
	if (undo_type_seeks(node->type)) {
		flx_seek_frame(node->start_frame);
	}

	undo_node_in_flight = node;
	err = push_to_stack_aux(node->type, true, node->aux);
	undo_node_in_flight = NULL;
	if (err < Success) {
		return undo_capture_failed(node, err, false);
	}
	err = undo_restore_node(node, undo_system.redo_head);
	if (err < Success) {
		redo_pop();
		return undo_entry_failed(node, err, false);
	}
	undo_free_node(node);
	return Success;
}

static Errcode redo_perform_inner(void);

Errcode redo_perform(void)
{
	Errcode err = redo_perform_inner();

	undo_redo_redraw_buttons();
	return err;
}

static Errcode redo_perform_inner(void)
{
	UndoNode* node;
	Errcode err;

	if (undo_perform_blocked()) {
		return Err_undo_no_operation;
	}
	if (!redo_available()) {
		return Err_undo_no_operation;
	}
	undo_drop_parked_redo(); /* an aborted operation can no longer get it back */

	node = undo_system.redo_head;
	undo_system.redo_head = node->next;
	undo_system.redo_count--;

	if (undo_type_seeks(node->type)) {
		flx_seek_frame(node->start_frame);
	}

	/* Push directly so the remaining redo history is kept. */
	undo_node_in_flight = node;
	err = push_to_stack_aux(node->type, false, node->aux);
	undo_node_in_flight = NULL;
	if (err < Success) {
		return undo_capture_failed(node, err, true);
	}
	err = undo_restore_node(node, undo_system.undo_head);
	if (err < Success) {
		undo_pop();
		return undo_entry_failed(node, err, true);
	}
	undo_free_node(node);
	return Success;
}
