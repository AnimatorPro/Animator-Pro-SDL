/* op_export.c - objpaint.poe: where export writes each texture, and the MTL
 * rewritten to name what it wrote.
 *
 * The textures are written by the host's picture drivers, from the frames;
 * the script records each file written with op_model_set_export_path and
 * then has the MTLs rewritten.  An MTL is rewritten from its bytes on disk:
 * the loader kept each map statement's file-name token as written and its
 * byte range (op_mtl.c), so only those tokens change and every other byte is
 * copied through.  Everything is planned, and every MTL built in memory,
 * before the first file is written. */
#include "op_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "op_file.h"

/*----------------------------------------------------------------------------
 * Names
 *--------------------------------------------------------------------------*/

static int lower_ascii(int c)
{
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static bool eq_ci(const char* a, const char* b)
{
	while (*a != '\0' && *b != '\0') {
		if (lower_ascii((unsigned char)*a) != lower_ascii((unsigned char)*b)) {
			return false;
		}
		a++;
		b++;
	}
	return *a == *b;
}

/* Two paths name the same file, ignoring ASCII case: export never lets two
 * targets differ only in case, which some file systems cannot hold apart. */
static bool path_eq_ci(const char* a, const char* b)
{
	char* na;
	char* nb;
	bool eq = false;

	if (a == NULL || b == NULL) {
		return false;
	}
	na = op_path_normalize(a);
	nb = op_path_normalize(b);
	if (na != NULL && nb != NULL) {
		eq = eq_ci(na, nb);
	}
	free(na);
	free(nb);
	return eq;
}

/* malloc'd concatenation of up to four strings (NULLs skipped). */
static char* cat4(const char* a, const char* b, const char* c, const char* d)
{
	const char* parts[4];
	size_t len = 0, o = 0;
	char* s;
	int i;

	parts[0] = a;
	parts[1] = b;
	parts[2] = c;
	parts[3] = d;
	for (i = 0; i < 4; i++) {
		len += parts[i] != NULL ? strlen(parts[i]) : 0;
	}
	s = (char*)malloc(len + 1);
	if (s == NULL) {
		return NULL;
	}
	for (i = 0; i < 4; i++) {
		if (parts[i] != NULL) {
			size_t n = strlen(parts[i]);

			memcpy(s + o, parts[i], n);
			o += n;
		}
	}
	s[o] = '\0';
	return s;
}

/* malloc'd file name of path without its extension ("" for none). */
static char* stem_of(const char* path)
{
	const char* base = op_path_base(path != NULL ? path : "");
	const char* dot = strrchr(base, '.');
	size_t n = dot != NULL && dot != base ? (size_t)(dot - base) : strlen(base);
	char* s = (char*)malloc(n + 1);

	if (s != NULL) {
		memcpy(s, base, n);
		s[n] = '\0';
	}
	return s;
}

/* The host has a picture writer for this extension (with its dot). */
static bool writable_ext(const char* ext)
{
	return eq_ci(ext, ".png") || eq_ci(ext, ".pcx") || eq_ci(ext, ".bmp") || eq_ci(ext, ".gif");
}

/* What one texture would be called before collisions are settled. */
typedef struct {
	char* dir;       /* where it goes */
	char* stem;      /* file name without extension */
	const char* ext; /* points into the source path or at ".png" */
	char* first;     /* dir/stem+ext */
	bool keeps_name; /* same file name as its source */
	char* target;    /* settled */
} ExportName;

static void free_names(ExportName* names, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		free(names[i].dir);
		free(names[i].stem);
		free(names[i].first);
		free(names[i].target);
	}
	free(names);
}

static Errcode first_name(const OpModel* m, int ix, const char* dir, ExportName* out)
{
	const OpTexture* tex = &m->textures[ix];
	const char* src = tex->path;
	char* base_name;

	memset(out, 0, sizeof(*out));
	out->ext = ".png";
	if (src == NULL) {
		/* blank: named after the OBJ, beside it */
		const char* obj = m->obj_path != NULL ? m->obj_path : "";

		out->dir = op_path_dir(obj);
		out->stem = stem_of(obj);
		if (out->stem != NULL && out->stem[0] == '\0') {
			free(out->stem);
			out->stem = cat4("texture", NULL, NULL, NULL);
		}
	} else {
		const char* base = op_path_base(src);
		const char* dot = strrchr(base, '.');

		out->dir = op_path_dir(src);
		out->stem = stem_of(src);
		if (dot != NULL && dot != base && writable_ext(dot)) {
			out->ext = dot;
		}
	}
	if (out->dir == NULL || out->stem == NULL) {
		return Err_no_memory;
	}
	if (dir != NULL && dir[0] != '\0') {
		free(out->dir);
		out->dir = op_path_normalize(dir);
		if (out->dir == NULL) {
			return Err_no_memory;
		}
	}
	base_name = cat4(out->stem, out->ext, NULL, NULL);
	if (base_name == NULL) {
		return Err_no_memory;
	}
	out->first = op_path_join(out->dir, base_name);
	out->keeps_name = src != NULL && strcmp(base_name, op_path_base(src)) == 0;
	free(base_name);
	return out->first != NULL ? Success : Err_no_memory;
}

/* cand is spoken for: another texture's file, or a target already settled. */
static bool taken(const OpModel* m, const ExportName* names, int self, const char* cand)
{
	int j;

	for (j = 0; j < m->texture_count; j++) {
		if (j != self && m->textures[j].path != NULL && path_eq_ci(cand, m->textures[j].path)) {
			return true;
		}
		if (j != self && names[j].target != NULL && path_eq_ci(cand, names[j].target)) {
			return true;
		}
	}
	return false;
}

static Errcode settle(const OpModel* m, ExportName* names, int i)
{
	ExportName* n = &names[i];
	const char* src = m->textures[i].path;
	char* cand;
	long k;

	if (!taken(m, names, i, n->first)) {
		n->target = cat4(n->first, NULL, NULL, NULL);
		return n->target != NULL ? Success : Err_no_memory;
	}
	for (k = 2; k < 100000; k++) {
		char num[24];
		char* base_name;

		snprintf(num, sizeof(num), "-%ld", k);
		base_name = cat4(n->stem, num, n->ext, NULL);
		if (base_name == NULL) {
			return Err_no_memory;
		}
		cand = op_path_join(n->dir, base_name);
		free(base_name);
		if (cand == NULL) {
			return Err_no_memory;
		}
		if (!taken(m, names, i, cand) &&
			(!op_file_exists(cand) || (src != NULL && path_eq_ci(cand, src)))) {
			n->target = cand;
			return Success;
		}
		free(cand);
	}
	return Err_extant;
}

Errcode op_model_export_name(const OpModel* m, int ix, const char* dir, char** out)
{
	ExportName* names;
	Errcode err = Success;
	int i, pass;

	if (ix < 0 || ix >= m->texture_count) {
		return Err_range;
	}
	if (out == NULL) {
		return Err_bad_input;
	}
	*out = NULL;
	names = (ExportName*)calloc((size_t)m->texture_count, sizeof(ExportName));
	if (names == NULL) {
		return Err_no_memory;
	}
	for (i = 0; i < m->texture_count && err >= Success; i++) {
		err = first_name(m, i, dir, &names[i]);
	}
	/* Those that keep their file name first, then the rest, each in frame
	 * order; the answer for ix never depends on which textures are exported. */
	for (pass = 0; pass < 2 && err >= Success; pass++) {
		for (i = 0; i < m->texture_count && err >= Success; i++) {
			if (names[i].keeps_name == (pass == 0)) {
				err = settle(m, names, i);
			}
			if (i == ix && names[i].target != NULL) {
				break;
			}
		}
		if (names[ix].target != NULL) {
			break;
		}
	}
	if (err >= Success) {
		*out = names[ix].target;
		names[ix].target = NULL;
	}
	free_names(names, m->texture_count);
	return err;
}

Errcode op_model_set_export_path(OpModel* m, int ix, const char* path)
{
	char* copy;

	if (ix < 0 || ix >= m->texture_count) {
		return Err_range;
	}
	if (path == NULL) {
		return Err_bad_input;
	}
	if (path[0] == '\0') { /* forget it: nothing was written */
		free(m->textures[ix].export_path);
		m->textures[ix].export_path = NULL;
		return Success;
	}
	copy = op_path_normalize(path);
	if (copy == NULL) {
		return Err_no_memory;
	}
	free(m->textures[ix].export_path);
	m->textures[ix].export_path = copy;
	return Success;
}

/*----------------------------------------------------------------------------
 * The rewrite plan
 *--------------------------------------------------------------------------*/

/* One map token of an MTL being written. */
typedef struct {
	OpMapRef* ref;
	uint32_t at;   /* offset in the new bytes */
	uint32_t len;  /* length in the new bytes */
	char* token;   /* new token, NULL when it stays */
	char* target;  /* the file it names, for ref->resolved; NULL when it stays */
} PlanMap;

typedef struct {
	char* dest;    /* path to write */
	int mtl;       /* index in mtl_paths, -1 for a new MTL */
	char* bytes;
	size_t size;
	bool write;
	PlanMap* maps;
	int map_count;
} PlanFile;

typedef struct {
	PlanFile* files;
	int count;
	char* obj_copy; /* where the OBJ is copied, NULL if it is not */
	char* obj_bytes;
	size_t obj_size;
} Plan;

static void plan_free(Plan* p)
{
	int i, j;

	for (i = 0; i < p->count; i++) {
		PlanFile* f = &p->files[i];

		for (j = 0; j < f->map_count; j++) {
			free(f->maps[j].token);
			free(f->maps[j].target);
		}
		free(f->maps);
		free(f->dest);
		free(f->bytes);
	}
	free(p->files);
	free(p->obj_copy);
	free(p->obj_bytes);
	memset(p, 0, sizeof(*p));
}

typedef enum { DEST_IN_PLACE, DEST_DIR, DEST_FILE } DestKind;

/* The file a map statement should name now: its texture's export path, or,
 * when the MTL moves to another directory, the file it named before.  NULL
 * when the token stays as written. */
static const char* map_target(const OpModel* m, const OpMaterial* mat, int slot, bool moved)
{
	int t = mat->texture[slot];

	if (t >= 0 && t < m->texture_count && m->textures[t].export_path != NULL) {
		return m->textures[t].export_path;
	}
	if (moved) {
		return mat->map[slot].resolved;
	}
	return NULL;
}

/* malloc'd token naming target from dest_dir. */
static char* token_for(const char* dest_dir, const char* target)
{
	char* tok = op_path_relative(dest_dir, target);
	char* dotted;

	if (tok == NULL || tok[0] != '-') {
		return tok;
	}
	/* a leading '-' would read back as a map option */
	dotted = cat4("./", tok, NULL, NULL);
	free(tok);
	return dotted;
}

static int cmp_maps(const void* a, const void* b)
{
	const PlanMap* x = (const PlanMap*)a;
	const PlanMap* y = (const PlanMap*)b;

	return x->ref->at < y->ref->at ? -1 : x->ref->at > y->ref->at;
}

static Errcode append(char** buf, size_t* size, size_t* cap, const char* s, size_t n)
{
	if (*size + n + 1 > *cap) {
		size_t ncap = (*cap == 0 ? 256 : *cap * 2);
		char* nb;

		while (ncap < *size + n + 1) {
			ncap *= 2;
		}
		nb = (char*)realloc(*buf, ncap);
		if (nb == NULL) {
			return Err_no_memory;
		}
		*buf = nb;
		*cap = ncap;
	}
	memcpy(*buf + *size, s, n);
	*size += n;
	(*buf)[*size] = '\0';
	return Success;
}

/* Build MTL k's new bytes from the file on disk. */
static Errcode plan_mtl(OpModel* m, int k, const char* dest, PlanFile* f)
{
	char* data = NULL;
	size_t size = 0, cap = 0, pos = 0;
	char* dest_dir = op_path_dir(dest);
	char* src_dir = op_path_dir(m->mtl_paths[k]);
	bool moved;
	bool changed = false;
	uint32_t i;
	int s, j, n = 0;
	Errcode err;

	f->mtl = k;
	f->dest = op_path_normalize(dest);
	if (dest_dir == NULL || src_dir == NULL || f->dest == NULL) {
		free(dest_dir);
		free(src_dir);
		return Err_no_memory;
	}
	moved = !op_path_eq(dest_dir, src_dir);
	free(src_dir);
	err = op_file_read(m->mtl_paths[k], OP_MAX_MTL_BYTES, &data, &size);
	if (err < Success) {
		free(dest_dir);
		return err;
	}
	for (i = 0; i < m->material_count; i++) {
		for (s = 0; s < OP_SLOT_COUNT; s++) {
			n += m->materials[i].map[s].file != NULL && m->materials[i].map[s].mtl == k;
		}
	}
	f->maps = (PlanMap*)calloc((size_t)(n > 0 ? n : 1), sizeof(PlanMap));
	if (f->maps == NULL) {
		free(data);
		free(dest_dir);
		return Err_no_memory;
	}
	for (i = 0; i < m->material_count && err >= Success; i++) {
		OpMaterial* mat = &m->materials[i];

		for (s = 0; s < OP_SLOT_COUNT && err >= Success; s++) {
			OpMapRef* ref = &mat->map[s];
			PlanMap* pm;
			const char* target;

			if (ref->file == NULL || ref->mtl != k) {
				continue;
			}
			/* the token must still be where it was read */
			if ((size_t)ref->at + ref->len > size || ref->len != strlen(ref->file) ||
				memcmp(data + ref->at, ref->file, ref->len) != 0) {
				err = Err_data;
				break;
			}
			pm = &f->maps[f->map_count++];
			pm->ref = ref;
			target = map_target(m, mat, s, moved);
			if (target == NULL) {
				continue;
			}
			pm->token = token_for(dest_dir, target);
			pm->target = op_path_normalize(target);
			if (pm->token == NULL || pm->target == NULL) {
				err = Err_no_memory;
			} else if (strcmp(pm->token, ref->file) == 0) {
				free(pm->token);
				pm->token = NULL;
			} else {
				changed = true;
			}
		}
	}
	free(dest_dir);
	if (err < Success) {
		free(data);
		return err;
	}
	qsort(f->maps, (size_t)f->map_count, sizeof(PlanMap), cmp_maps);
	f->bytes = NULL;
	f->size = 0;
	for (j = 0; j < f->map_count && err >= Success; j++) {
		PlanMap* pm = &f->maps[j];
		const char* tok = pm->token != NULL ? pm->token : pm->ref->file;

		err = append(&f->bytes, &f->size, &cap, data + pos, pm->ref->at - pos);
		pm->at = (uint32_t)f->size;
		pm->len = (uint32_t)strlen(tok);
		if (err >= Success) {
			err = append(&f->bytes, &f->size, &cap, tok, strlen(tok));
		}
		pos = (size_t)pm->ref->at + pm->ref->len;
	}
	if (err >= Success) {
		err = append(&f->bytes, &f->size, &cap, data + pos, size - pos);
	}
	free(data);
	if (err >= Success && f->size > OP_MAX_MTL_BYTES) {
		err = Err_too_big;
	}
	f->write = changed || !op_path_eq(f->dest, m->mtl_paths[k]);
	return err;
}

/* A new MTL for a model that had none: newmtl and map_Kd per material. */
static Errcode plan_new_mtl(OpModel* m, const char* dest, PlanFile* f)
{
	char* dest_dir = op_path_dir(dest);
	size_t cap = 0;
	uint32_t i;
	Errcode err = Success;

	f->mtl = -1;
	f->write = true;
	f->dest = op_path_normalize(dest);
	f->maps = (PlanMap*)calloc((size_t)(m->material_count > 0 ? m->material_count : 1),
							   sizeof(PlanMap));
	if (dest_dir == NULL || f->dest == NULL || f->maps == NULL) {
		free(dest_dir);
		return Err_no_memory;
	}
	err = append(&f->bytes, &f->size, &cap, "", 0);
	for (i = 0; i < m->material_count && err >= Success; i++) {
		OpMaterial* mat = &m->materials[i];
		int t = mat->texture[OP_SLOT_KD];
		const char* target = NULL;

		err = append(&f->bytes, &f->size, &cap, "newmtl ", 7);
		if (err >= Success) {
			err = append(&f->bytes, &f->size, &cap, mat->name, strlen(mat->name));
		}
		if (err >= Success) {
			err = append(&f->bytes, &f->size, &cap, "\n", 1);
		}
		if (t >= 0 && t < m->texture_count) {
			target = m->textures[t].export_path != NULL ? m->textures[t].export_path
														: m->textures[t].path;
		}
		if (target != NULL && err >= Success) {
			PlanMap* pm = &f->maps[f->map_count++];

			pm->ref = &mat->map[OP_SLOT_KD];
			pm->token = token_for(dest_dir, target);
			pm->target = op_path_normalize(target);
			if (pm->token == NULL || pm->target == NULL) {
				err = Err_no_memory;
				break;
			}
			err = append(&f->bytes, &f->size, &cap, "map_Kd ", 7);
			pm->at = (uint32_t)f->size;
			pm->len = (uint32_t)strlen(pm->token);
			if (err >= Success) {
				err = append(&f->bytes, &f->size, &cap, pm->token, pm->len);
			}
			if (err >= Success) {
				err = append(&f->bytes, &f->size, &cap, "\n", 1);
			}
		}
	}
	free(dest_dir);
	return err;
}

/* malloc'd path of the OBJ's sibling named stem.mtl in dir (dir NULL: the
 * OBJ's own directory). */
static char* new_mtl_path(const OpModel* m, const char* dir)
{
	const char* obj = m->obj_path != NULL ? m->obj_path : "model.obj";
	char* stem = stem_of(obj);
	char* own_dir = dir == NULL ? op_path_dir(obj) : NULL;
	char* name = stem != NULL ? cat4(stem[0] != '\0' ? stem : "model", ".mtl", NULL, NULL) : NULL;
	char* path = NULL;

	if (name != NULL && (dir != NULL || own_dir != NULL)) {
		path = op_path_join(dir != NULL ? dir : own_dir, name);
	}
	free(stem);
	free(own_dir);
	free(name);
	return path;
}

static Errcode make_plan(OpModel* m, const char* dest, Plan* p)
{
	DestKind kind;
	Errcode err = Success;
	int i, j, files;

	memset(p, 0, sizeof(*p));
	if (m->material_count == 0) {
		return Err_bad_input; /* no model */
	}
	if (dest == NULL || dest[0] == '\0') {
		kind = DEST_IN_PLACE;
	} else if (op_dir_exists(dest)) {
		kind = DEST_DIR;
	} else {
		kind = DEST_FILE;
		if (m->mtl_count > 1) {
			return Err_bad_input;
		}
	}
	files = m->mtl_count > 0 ? m->mtl_count : 1;
	p->files = (PlanFile*)calloc((size_t)files, sizeof(PlanFile));
	if (p->files == NULL) {
		return Err_no_memory;
	}
	if (m->mtl_count == 0) {
		char* path = kind == DEST_FILE ? op_path_normalize(dest)
									   : new_mtl_path(m, kind == DEST_DIR ? dest : NULL);

		p->count = 1;
		err = path == NULL ? Err_no_memory : plan_new_mtl(m, path, &p->files[0]);
		free(path);
	} else {
		for (i = 0; i < m->mtl_count && err >= Success; i++) {
			char* path;

			if (kind == DEST_IN_PLACE) {
				path = op_path_normalize(m->mtl_paths[i]);
			} else if (kind == DEST_DIR) {
				path = op_path_join(dest, op_path_base(m->mtl_paths[i]));
			} else {
				path = op_path_normalize(dest);
			}
			p->count++;
			err = path == NULL ? Err_no_memory : plan_mtl(m, i, path, &p->files[i]);
			free(path);
		}
	}
	/* In another directory the OBJ's mtllib would still find the old MTL:
	 * the OBJ goes there too. */
	if (err >= Success && kind == DEST_DIR && m->mtl_count > 0 && m->obj_path != NULL) {
		char* obj_dir = op_path_dir(m->obj_path);

		if (obj_dir == NULL) {
			err = Err_no_memory;
		} else if (!op_path_eq(obj_dir, dest)) {
			p->obj_copy = op_path_join(dest, op_path_base(m->obj_path));
			if (p->obj_copy == NULL) {
				err = Err_no_memory;
			} else {
				err = op_file_read(m->obj_path, OP_MAX_OBJ_BYTES, &p->obj_bytes, &p->obj_size);
			}
		}
		free(obj_dir);
	}
	/* two files to one path */
	for (i = 0; i < p->count && err >= Success; i++) {
		for (j = i + 1; j < p->count; j++) {
			if (path_eq_ci(p->files[i].dest, p->files[j].dest)) {
				err = Err_extant;
			}
		}
		if (p->obj_copy != NULL && path_eq_ci(p->files[i].dest, p->obj_copy)) {
			err = Err_extant;
		}
	}
	if (err < Success) {
		plan_free(p);
	}
	return err;
}

Errcode op_mtl_targets(OpModel* m, const char* dest, char** list)
{
	Plan p;
	char* out = NULL;
	size_t size = 0, cap = 0;
	int i, n = 0;
	Errcode err;

	if (list == NULL) {
		return Err_bad_input;
	}
	*list = NULL;
	err = make_plan(m, dest, &p);
	if (err < Success) {
		return err;
	}
	err = append(&out, &size, &cap, "", 0);
	for (i = 0; i < p.count && err >= Success; i++) {
		if (p.files[i].write) {
			if (n++ > 0) {
				err = append(&out, &size, &cap, "\n", 1);
			}
			if (err >= Success) {
				err = append(&out, &size, &cap, p.files[i].dest, strlen(p.files[i].dest));
			}
		}
	}
	if (p.obj_copy != NULL && err >= Success) {
		if (n++ > 0) {
			err = append(&out, &size, &cap, "\n", 1);
		}
		if (err >= Success) {
			err = append(&out, &size, &cap, p.obj_copy, strlen(p.obj_copy));
		}
	}
	plan_free(&p);
	if (err < Success) {
		free(out);
		return err;
	}
	*list = out;
	return n;
}

/* Point a map statement at what was written. */
static Errcode update_ref(OpMapRef* ref, const PlanMap* pm, uint16_t mtl)
{
	if (pm->token != NULL) {
		char* file = cat4(pm->token, NULL, NULL, NULL);
		char* resolved = cat4(pm->target, NULL, NULL, NULL);

		if (file == NULL || resolved == NULL) {
			free(file);
			free(resolved);
			return Err_no_memory;
		}
		free(ref->file);
		free(ref->resolved);
		ref->file = file;
		ref->resolved = resolved;
	}
	ref->mtl = mtl;
	ref->at = pm->at;
	ref->len = pm->len;
	return Success;
}

Errcode op_mtl_rewrite(OpModel* m, const char* dest)
{
	Plan p;
	int i, j, written = 0;
	Errcode err;

	err = make_plan(m, dest, &p);
	if (err < Success) {
		return err;
	}
	for (i = 0; i < p.count && err >= Success; i++) {
		PlanFile* f = &p.files[i];

		if (!f->write) {
			continue;
		}
		err = op_file_write(f->dest, f->bytes, f->size);
		if (err < Success) {
			break;
		}
		written++;
		/* the model now reads this file */
		if (f->mtl < 0) {
			char** paths = (char**)malloc(sizeof(char*));

			if (paths == NULL) {
				err = Err_no_memory;
				break;
			}
			paths[0] = f->dest;
			f->dest = NULL;
			free(m->mtl_paths);
			m->mtl_paths = paths;
			m->mtl_count = 1;
			for (j = 0; j < f->map_count && err >= Success; j++) {
				err = update_ref(f->maps[j].ref, &f->maps[j], 0);
			}
		} else {
			free(m->mtl_paths[f->mtl]);
			m->mtl_paths[f->mtl] = f->dest;
			f->dest = NULL;
			for (j = 0; j < f->map_count && err >= Success; j++) {
				err = update_ref(f->maps[j].ref, &f->maps[j], (uint16_t)f->mtl);
			}
		}
	}
	if (err >= Success && p.obj_copy != NULL) {
		err = op_file_write(p.obj_copy, p.obj_bytes, p.obj_size);
		if (err >= Success) {
			written++;
			free(m->obj_path);
			m->obj_path = p.obj_copy;
			p.obj_copy = NULL;
		}
	}
	if (err >= Success) {
		/* the textures are the files written */
		for (i = 0; i < m->texture_count; i++) {
			OpTexture* tex = &m->textures[i];

			if (tex->export_path != NULL) {
				free(tex->path);
				tex->path = tex->export_path;
				tex->export_path = NULL;
			}
		}
	}
	plan_free(&p);
	return err < Success ? err : written;
}
