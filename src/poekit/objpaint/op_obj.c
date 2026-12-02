/* op_obj.c - objpaint.poe: the OBJ parser and the model it loads.
 *
 * A hand-written line parser for the subset that matters to texture
 * painting: v, vt, f (v, v/vt, v/vt/vn, v//vn; negative indices; polygons
 * fan-triangulated), o, g, usemtl and mtllib.  vn is accepted and ignored
 * (normals are geometric); s, l, p, curves and anything else are skipped.
 *
 * Parts: a new part starts at each o; if the file has no o, at each g;
 * otherwise the whole model is one part.  The MTLs are read before the faces
 * (a first pass collects mtllib and looks for o), so materials keep their MTL
 * order and usemtl names no MTL defines are appended after them. */
#include "op_model.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "op_file.h"
#include "op_text.h"

/*----------------------------------------------------------------------------
 * Model housekeeping
 *--------------------------------------------------------------------------*/

void op_model_init(OpModel* m)
{
	memset(m, 0, sizeof(*m));
}

static void free_warnings(OpModel* m)
{
	int i;

	for (i = 0; i < m->warning_count; i++) {
		free(m->warnings[i]);
	}
	free(m->warnings);
	m->warnings = NULL;
	m->warning_count = 0;
	m->warnings_truncated = false;
}

/* Everything but the warnings and load_error. */
static void free_content(OpModel* m)
{
	OpModel keep;
	uint32_t i;
	int s;

	for (i = 0; i < m->part_count; i++) {
		free(m->parts[i].name);
	}
	for (i = 0; i < m->material_count; i++) {
		free(m->materials[i].name);
		for (s = 0; s < OP_SLOT_COUNT; s++) {
			free(m->materials[i].map[s].file);
			free(m->materials[i].map[s].resolved);
		}
	}
	for (i = 0; i < m->texture_count; i++) {
		free(m->textures[i].path);
		free(m->textures[i].pixels);
		free(m->textures[i].export_path);
	}
	for (i = 0; i < m->mtl_count; i++) {
		free(m->mtl_paths[i]);
	}
	free(m->mtl_paths);
	free(m->pos);
	free(m->uv);
	free(m->tris);
	free(m->parts);
	free(m->materials);
	free(m->textures);
	free(m->obj_path);
	free(m->island_map);
	free(m->tri_edges);
	free(m->edge_verts);
	free(m->edge_tris);
	free(m->edge_tri_first);
	free(m->edge_tri_list);
	keep = *m;
	memset(m, 0, sizeof(*m));
	m->warnings = keep.warnings;
	m->warning_count = keep.warning_count;
	m->warnings_truncated = keep.warnings_truncated;
	m->load_error = keep.load_error;
}

void op_model_free(OpModel* m)
{
	free_content(m);
	free_warnings(m);
	m->load_error = OP_LOAD_OK;
}

void op_model_warn(OpModel* m, const char* fmt, ...)
{
	char buf[512];
	char* s;
	char** list;
	va_list ap;

	if (m->warnings_truncated) {
		return;
	}
	if (m->warning_count >= OP_MAX_WARNINGS - 1) {
		snprintf(buf, sizeof(buf), "There are more warnings.");
		m->warnings_truncated = true;
	} else {
		va_start(ap, fmt);
		vsnprintf(buf, sizeof(buf), fmt, ap);
		va_end(ap);
	}
	s = op_strndup(buf, buf + strlen(buf));
	list = (char**)realloc(m->warnings, (size_t)(m->warning_count + 1) * sizeof(char*));
	if (s == NULL || list == NULL) {
		free(s);
		if (list != NULL) {
			m->warnings = list;
		}
		return;
	}
	m->warnings = list;
	m->warnings[m->warning_count++] = s;
}

int op_model_warning_count(const OpModel* m)
{
	return m->warning_count;
}

const char* op_model_warning(const OpModel* m, int ix)
{
	if (ix < 0 || ix >= m->warning_count) {
		return NULL;
	}
	return m->warnings[ix];
}

const char* op_load_error_text(OpLoadError e)
{
	switch (e) {
	case OP_LOAD_OK:
		return "";
	case OP_LOAD_NOT_FOUND:
		return "The model file cannot be opened.";
	case OP_LOAD_READ:
		return "The model file cannot be read.";
	case OP_LOAD_TOO_BIG:
		return "The model is too large.";
	case OP_LOAD_NO_MEMORY:
		return "Not enough memory for the model.";
	case OP_LOAD_NO_FACES:
		return "This model has no faces.";
	case OP_LOAD_NO_UVS:
		return "This model has no UVs.";
	}
	return "";
}

/* Make room for one more element of an array of count elements. */
static Errcode grow(void** arr, uint32_t* cap, uint32_t count, size_t elem, uint32_t max)
{
	uint32_t ncap;
	void* p;

	if (count < *cap) {
		return Success;
	}
	if (count >= max) {
		return Err_too_big;
	}
	ncap = *cap == 0 ? 64 : (*cap > max / 2 ? max : *cap * 2);
	if ((size_t)ncap > SIZE_MAX / elem) {
		return Err_too_big;
	}
	p = realloc(*arr, (size_t)ncap * elem);
	if (p == NULL) {
		return Err_no_memory;
	}
	*arr = p;
	*cap = ncap;
	return Success;
}

int op_model_material(OpModel* m, const char* name, Errcode* err)
{
	uint32_t i;
	uint32_t cap = m->material_count;
	OpMaterial* mat;
	Errcode e;
	int s;

	for (i = 0; i < m->material_count; i++) {
		if (strcmp(m->materials[i].name, name) == 0) {
			return (int)i;
		}
	}
	/* materials[] grows one at a time: there are few, and it keeps no
	 * capacity field in the model. */
	e = grow((void**)&m->materials, &cap, m->material_count, sizeof(OpMaterial),
			 OP_MAX_MATERIALS);
	if (e < Success) {
		*err = e;
		return -1;
	}
	mat = &m->materials[m->material_count];
	memset(mat, 0, sizeof(*mat));
	mat->name = op_strndup(name, name + strlen(name));
	if (mat->name == NULL) {
		*err = Err_no_memory;
		return -1;
	}
	mat->kd[0] = mat->kd[1] = mat->kd[2] = 0.8f;
	for (s = 0; s < OP_SLOT_COUNT; s++) {
		mat->texture[s] = -1;
	}
	return (int)m->material_count++;
}

/*----------------------------------------------------------------------------
 * Loading
 *--------------------------------------------------------------------------*/

typedef struct {
	uint32_t v, t;
} OpCorner;

typedef struct {
	uint32_t pos_cap, uv_cap, tri_cap, part_cap;
	uint32_t vn_count;
	uint32_t bad_vertex_lines;
	uint32_t bad_faces;
	bool has_o;
	int cur_material; /* -1 until usemtl, or a face needs the default one */
	OpCorner* corners; /* of the face being read */
	uint32_t corner_cap;
} Loader;

static Errcode start_part(OpModel* m, Loader* ld, const char* name)
{
	OpPart* part;
	char* copy = op_strndup(name, name + strlen(name));
	Errcode err;

	if (copy == NULL) {
		return Err_no_memory;
	}
	if (m->part_count > 0 && m->parts[m->part_count - 1].tri_count == 0) {
		/* Nothing was drawn in the last part: this one replaces it. */
		part = &m->parts[m->part_count - 1];
		free(part->name);
		part->name = copy;
		return Success;
	}
	err = grow((void**)&m->parts, &ld->part_cap, m->part_count, sizeof(OpPart), OP_MAX_PARTS);
	if (err < Success) {
		free(copy);
		return err;
	}
	part = &m->parts[m->part_count++];
	memset(part, 0, sizeof(*part));
	part->name = copy;
	part->first_tri = m->tri_count;
	return Success;
}

/* The file name without directory or extension, for an unnamed part. */
static Errcode start_default_part(OpModel* m, Loader* ld)
{
	const char* base = op_path_base(m->obj_path);
	const char* dot = strrchr(base, '.');
	char* name = op_strndup(base, dot != NULL && dot != base ? dot : base + strlen(base));
	Errcode err;

	if (name == NULL) {
		return Err_no_memory;
	}
	err = start_part(m, ld, name[0] != '\0' ? name : "model");
	free(name);
	return err;
}

/* An OBJ index (1-based, or negative from the end) into 0 .. count-1. */
static bool resolve_index(long long ix, uint32_t count, uint32_t* out)
{
	long long r = ix > 0 ? ix - 1 : (long long)count + ix;

	if (ix == 0 || r < 0 || r >= (long long)count) {
		return false;
	}
	*out = (uint32_t)r;
	return true;
}

static Errcode read_vertex(OpModel* m, Loader* ld, const char* p, const char* end)
{
	float f[3] = {0.0f, 0.0f, 0.0f};
	int n = 0;
	Errcode err;

	while (n < 3 && op_parse_float_token(&p, end, &f[n])) {
		n++;
	}
	if (n < 3) {
		ld->bad_vertex_lines++;
	}
	err = grow((void**)&m->pos, &ld->pos_cap, m->pos_count, sizeof(OpVec3), OP_MAX_ELEMENTS);
	if (err < Success) {
		return err;
	}
	m->pos[m->pos_count++] = op_v3(f[0], f[1], f[2]);
	return Success;
}

static Errcode read_uv(OpModel* m, Loader* ld, const char* p, const char* end)
{
	float f[2] = {0.0f, 0.0f};
	int n = 0;
	Errcode err;

	while (n < 2 && op_parse_float_token(&p, end, &f[n])) {
		n++;
	}
	if (n < 1) {
		ld->bad_vertex_lines++;
	}
	err = grow((void**)&m->uv, &ld->uv_cap, m->uv_count, sizeof(OpUv), OP_MAX_ELEMENTS);
	if (err < Success) {
		return err;
	}
	m->uv[m->uv_count].u = f[0];
	m->uv[m->uv_count].v = f[1];
	m->uv_count++;
	return Success;
}

/* One corner "v", "v/vt", "v/vt/vn" or "v//vn" spanning exactly [p, end). */
static bool read_corner(OpModel* m, Loader* ld, const char* p, const char* end, uint32_t* v,
						uint32_t* t)
{
	long long iv;
	long long it;
	long long in;
	uint32_t dummy;

	*t = OP_NO_UV;
	if (!op_parse_int(&p, end, &iv) || !resolve_index(iv, m->pos_count, v)) {
		return false;
	}
	if (p < end && *p == '/') {
		p++;
		if (p < end && *p != '/') {
			if (!op_parse_int(&p, end, &it) || !resolve_index(it, m->uv_count, t)) {
				return false;
			}
		}
		if (p < end && *p == '/') {
			p++;
			if (!op_parse_int(&p, end, &in) || !resolve_index(in, ld->vn_count, &dummy)) {
				return false;
			}
		}
	}
	return p == end;
}

static Errcode read_face(OpModel* m, Loader* ld, const char* p, const char* end)
{
	uint32_t n = 0;
	uint32_t i;
	bool all_uv = true;
	Errcode err;

	for (p = op_skip_space(p, end); p < end; p = op_skip_space(p, end)) {
		const char* te = op_token_end(p, end);

		err = grow((void**)&ld->corners, &ld->corner_cap, n, sizeof(OpCorner), OP_MAX_ELEMENTS);
		if (err < Success) {
			return err;
		}
		if (!read_corner(m, ld, p, te, &ld->corners[n].v, &ld->corners[n].t)) {
			ld->bad_faces++;
			return Success;
		}
		if (ld->corners[n].t == OP_NO_UV) {
			all_uv = false;
		}
		n++;
		p = te;
	}
	if (n < 3) {
		ld->bad_faces++;
		return Success;
	}
	if (m->part_count == 0) {
		err = start_default_part(m, ld);
		if (err < Success) {
			return err;
		}
	}
	if (ld->cur_material < 0) {
		ld->cur_material = op_model_material(m, "default", &err);
		if (ld->cur_material < 0) {
			return err;
		}
	}
	if (!all_uv) {
		m->faces_without_uv++;
	}
	for (i = 1; i + 1 < n; i++) {
		OpTri* tri;
		static const uint32_t none[3] = {OP_NO_UV, OP_NO_UV, OP_NO_UV};

		err = grow((void**)&m->tris, &ld->tri_cap, m->tri_count, sizeof(OpTri), OP_MAX_ELEMENTS);
		if (err < Success) {
			return err;
		}
		tri = &m->tris[m->tri_count++];
		memset(tri, 0, sizeof(*tri));
		tri->v[0] = ld->corners[0].v;
		tri->v[1] = ld->corners[i].v;
		tri->v[2] = ld->corners[i + 1].v;
		if (all_uv) {
			tri->t[0] = ld->corners[0].t;
			tri->t[1] = ld->corners[i].t;
			tri->t[2] = ld->corners[i + 1].t;
		} else {
			memcpy(tri->t, none, sizeof(none));
		}
		tri->part = (uint16_t)(m->part_count - 1);
		tri->material = (uint16_t)ld->cur_material;
		tri->island = OP_NO_ISLAND;
		m->parts[m->part_count - 1].tri_count++;
	}
	return Success;
}

/* The rest of a statement's line, trimmed, as a malloc'd string. */
static char* rest_of_line(const char* p, const char* end)
{
	op_trim(&p, &end);
	return op_strndup(p, end);
}

/* Read one MTL that a mtllib statement names. */
static Errcode load_mtl(OpModel* m, const char* obj_dir, const char* ref, bool* options_seen)
{
	char* path = op_path_resolve(obj_dir, ref);
	char* data = NULL;
	size_t size = 0;
	char** list;
	uint16_t i;
	Errcode err;

	if (path == NULL) {
		op_model_warn(m, "Material file not found: %s", ref);
		return Success;
	}
	for (i = 0; i < m->mtl_count; i++) {
		if (strcmp(m->mtl_paths[i], path) == 0) {
			free(path); /* named twice */
			return Success;
		}
	}
	err = op_file_read(path, OP_MAX_MTL_BYTES, &data, &size);
	if (err < Success) {
		if (err == Err_no_memory) {
			free(path);
			return err;
		}
		op_model_warn(m, "Material file cannot be read: %s", ref);
		free(path);
		return Success;
	}
	if (m->mtl_count >= UINT16_MAX) {
		free(data);
		free(path);
		return Success;
	}
	list = (char**)realloc(m->mtl_paths, (size_t)(m->mtl_count + 1) * sizeof(char*));
	if (list == NULL) {
		free(data);
		free(path);
		return Err_no_memory;
	}
	m->mtl_paths = list;
	m->mtl_paths[m->mtl_count] = path;
	err = op_mtl_parse(m, m->mtl_count, data, size, options_seen);
	m->mtl_count++;
	free(data);
	return err;
}

/* A mtllib line: the whole rest if it names a file (names with spaces), else
 * each word. */
static Errcode read_mtllib(OpModel* m, const char* obj_dir, const char* p, const char* end,
						   bool* options_seen)
{
	char* whole = rest_of_line(p, end);
	char* probe;
	Errcode err = Success;

	if (whole == NULL) {
		return Err_no_memory;
	}
	if (whole[0] == '\0') {
		free(whole);
		return Success;
	}
	probe = op_path_resolve(obj_dir, whole);
	if (probe != NULL || strpbrk(whole, " \t") == NULL) {
		free(probe);
		err = load_mtl(m, obj_dir, whole, options_seen);
		free(whole);
		return err;
	}
	free(whole);
	for (p = op_skip_space(p, end); p < end && err >= Success; p = op_skip_space(p, end)) {
		const char* te = op_token_end(p, end);
		char* one = op_strndup(p, te);

		if (one == NULL) {
			return Err_no_memory;
		}
		err = load_mtl(m, obj_dir, one, options_seen);
		free(one);
		p = te;
	}
	return err;
}

/* Strip an end-of-line comment. */
static const char* comment_start(const char* p, const char* end)
{
	const char* hash = (const char*)memchr(p, '#', (size_t)(end - p));

	return hash != NULL ? hash : end;
}

/* First pass: is there an o, and read the MTLs. */
static Errcode first_pass(OpModel* m, Loader* ld, const char* obj_dir, const char* data,
						  size_t size, bool* options_seen)
{
	OpLines lines;
	const char* ls;
	const char* le;
	Errcode err = Success;

	op_lines_init(&lines, data, size);
	while (err >= Success && op_lines_next(&lines, &ls, &le)) {
		const char* p = op_skip_space(ls, le);
		const char* kw_end = op_token_end(p, le);

		if (op_word_eq(p, kw_end, "o")) {
			ld->has_o = true;
		} else if (op_word_eq(p, kw_end, "mtllib")) {
			err = read_mtllib(m, obj_dir, kw_end, comment_start(kw_end, le), options_seen);
		}
	}
	return err;
}

static Errcode second_pass(OpModel* m, Loader* ld, const char* data, size_t size)
{
	OpLines lines;
	const char* ls;
	const char* le;
	Errcode err = Success;

	op_lines_init(&lines, data, size);
	while (err >= Success && op_lines_next(&lines, &ls, &le)) {
		const char* p = op_skip_space(ls, le);
		const char* end = comment_start(p, le);
		const char* kw_end = op_token_end(p, end);

		if (p == end) {
			continue;
		}
		if (op_word_eq(p, kw_end, "v")) {
			err = read_vertex(m, ld, kw_end, end);
		} else if (op_word_eq(p, kw_end, "vt")) {
			err = read_uv(m, ld, kw_end, end);
		} else if (op_word_eq(p, kw_end, "vn")) {
			ld->vn_count++;
		} else if (op_word_eq(p, kw_end, "f")) {
			err = read_face(m, ld, kw_end, end);
		} else if ((ld->has_o && op_word_eq(p, kw_end, "o")) ||
				   (!ld->has_o && op_word_eq(p, kw_end, "g"))) {
			char* name = rest_of_line(kw_end, end);

			if (name == NULL) {
				return Err_no_memory;
			}
			err = name[0] != '\0' ? start_part(m, ld, name) : start_default_part(m, ld);
			free(name);
		} else if (op_word_eq(p, kw_end, "usemtl")) {
			char* name = rest_of_line(kw_end, end);

			if (name == NULL) {
				return Err_no_memory;
			}
			if (ld->cur_material < 0 || strcmp(m->materials[ld->cur_material].name, name) != 0) {
				ld->cur_material = op_model_material(m, name, &err);
			}
			free(name);
		}
	}
	return err;
}

static bool same_path(const char* a, const char* b)
{
#if defined(_WIN32) || defined(__APPLE__)
	/* case-insensitive file systems: one file, however its name is cased */
	while (*a != '\0' && *b != '\0') {
		int ca = (unsigned char)*a;
		int cb = (unsigned char)*b;

		if (ca >= 'A' && ca <= 'Z') {
			ca += 'a' - 'A';
		}
		if (cb >= 'A' && cb <= 'Z') {
			cb += 'a' - 'A';
		}
		if (ca != cb) {
			return false;
		}
		a++;
		b++;
	}
	return *a == *b;
#else
	return strcmp(a, b) == 0;
#endif
}

/* Distinct resolved map files of the materials faces use, in material order
 * then slot order; each material slot gets its texture index. */
static Errcode build_texture_set(OpModel* m)
{
	uint32_t cap = 0;
	uint32_t i;
	int s;

	for (i = 0; i < m->material_count; i++) {
		OpMaterial* mat = &m->materials[i];

		if (mat->tri_count == 0) {
			continue;
		}
		for (s = 0; s < OP_SLOT_COUNT; s++) {
			const char* path = mat->map[s].resolved;
			uint32_t t;
			Errcode err;

			if (path == NULL) {
				continue;
			}
			for (t = 0; t < m->texture_count; t++) {
				if (same_path(m->textures[t].path, path)) {
					break;
				}
			}
			if (t == m->texture_count) {
				OpTexture* tex;

				err = grow((void**)&m->textures, &cap, m->texture_count, sizeof(OpTexture),
						   OP_MAX_TEXTURES);
				if (err < Success) {
					return err;
				}
				tex = &m->textures[m->texture_count];
				memset(tex, 0, sizeof(*tex));
				tex->path = op_strndup(path, path + strlen(path));
				if (tex->path == NULL) {
					return Err_no_memory;
				}
				tex->slot = (uint8_t)s;
				m->texture_count++;
			}
			mat->texture[s] = (int16_t)t;
		}
	}
	return Success;
}

static void grow_bounds(OpVec3* bmin, OpVec3* bmax, bool first, OpVec3 p)
{
	if (first) {
		*bmin = p;
		*bmax = p;
	} else {
		*bmin = op_v3_min(*bmin, p);
		*bmax = op_v3_max(*bmax, p);
	}
}

/* Normals, per-material triangle counts and every bounding box. */
static void finish_geometry(OpModel* m)
{
	uint32_t i;
	int k;

	for (i = 0; i < m->tri_count; i++) {
		OpTri* tri = &m->tris[i];
		OpPart* part = &m->parts[tri->part];
		OpMaterial* mat = &m->materials[tri->material];
		OpVec3 a = m->pos[tri->v[0]];
		OpVec3 b = m->pos[tri->v[1]];
		OpVec3 c = m->pos[tri->v[2]];

		tri->normal = op_v3_normalize(op_v3_cross(op_v3_sub(b, a), op_v3_sub(c, a)));
		for (k = 0; k < 3; k++) {
			OpVec3 p = m->pos[tri->v[k]];

			grow_bounds(&m->bmin, &m->bmax, i == 0 && k == 0, p);
			grow_bounds(&part->bmin, &part->bmax, i == part->first_tri && k == 0, p);
			grow_bounds(&mat->bmin, &mat->bmax, mat->tri_count == 0 && k == 0, p);
		}
		mat->tri_count++;
	}
}

/* Drop a last part nothing was drawn in. */
static void drop_empty_last_part(OpModel* m)
{
	if (m->part_count > 0 && m->parts[m->part_count - 1].tri_count == 0) {
		free(m->parts[m->part_count - 1].name);
		m->part_count--;
	}
}

static OpLoadError load_error_of(Errcode err)
{
	switch (err) {
	case Err_no_memory:
		return OP_LOAD_NO_MEMORY;
	case Err_too_big:
		return OP_LOAD_TOO_BIG;
	case Err_no_file:
		return OP_LOAD_NOT_FOUND;
	default:
		return OP_LOAD_READ;
	}
}

static Errcode refuse(OpModel* m, OpLoadError why, Errcode err)
{
	m->load_error = why;
	free_content(m);
	return err;
}

Errcode op_model_load_text(OpModel* m, const char* path, const char* data, size_t size)
{
	Loader ld;
	char* obj_dir;
	bool options_seen = false;
	Errcode err;

	op_model_free(m);
	if (path == NULL) {
		path = "";
	}
	if (data == NULL) {
		size = 0;
	}
	if (size > OP_MAX_OBJ_BYTES) {
		return refuse(m, OP_LOAD_TOO_BIG, Err_too_big);
	}
	memset(&ld, 0, sizeof(ld));
	ld.cur_material = -1;
	m->obj_path = op_path_normalize(path);
	obj_dir = m->obj_path != NULL ? op_path_dir(m->obj_path) : NULL;
	if (obj_dir == NULL) {
		return refuse(m, OP_LOAD_NO_MEMORY, Err_no_memory);
	}
	err = first_pass(m, &ld, obj_dir, data, size, &options_seen);
	free(obj_dir);
	if (err >= Success) {
		err = second_pass(m, &ld, data, size);
	}
	free(ld.corners);
	if (err < Success) {
		return refuse(m, load_error_of(err), err);
	}
	drop_empty_last_part(m);
	if (options_seen) {
		op_model_warn(m, "Options on map statements are ignored.");
	}
	if (ld.bad_vertex_lines > 0) {
		op_model_warn(m, "%u vertex lines could not be read.", (unsigned)ld.bad_vertex_lines);
	}
	if (ld.bad_faces > 0) {
		op_model_warn(m, "%u faces could not be read and were skipped.",
					  (unsigned)ld.bad_faces);
	}
	if (m->tri_count == 0) {
		return refuse(m, OP_LOAD_NO_FACES, Err_format);
	}
	if (m->faces_without_uv > 0) {
		uint32_t without = m->faces_without_uv;
		bool any_uv = false;
		uint32_t i;

		for (i = 0; i < m->tri_count && !any_uv; i++) {
			any_uv = m->tris[i].t[0] != OP_NO_UV;
		}
		if (!any_uv) {
			return refuse(m, OP_LOAD_NO_UVS, Err_format);
		}
		op_model_warn(m, "%u faces have no UVs.", (unsigned)without);
	}
	if (m->mtl_count > 0) {
		uint32_t i;

		for (i = 0; i < m->material_count; i++) {
			if (!m->materials[i].defined && strcmp(m->materials[i].name, "default") != 0) {
				op_model_warn(m, "Material not defined: %s", m->materials[i].name);
			}
		}
	}
	finish_geometry(m);
	err = build_texture_set(m);
	if (err >= Success) {
		err = op_model_label_islands(m);
	}
	if (err < Success) {
		return refuse(m, load_error_of(err), err);
	}
	return Success;
}

Errcode op_model_load(OpModel* m, const char* path)
{
	char* data = NULL;
	size_t size = 0;
	Errcode err;

	op_model_free(m);
	err = op_file_read(path, OP_MAX_OBJ_BYTES, &data, &size);
	if (err < Success) {
		m->load_error = load_error_of(err);
		return err;
	}
	err = op_model_load_text(m, path, data, size);
	free(data);
	return err;
}

int op_model_plan_texture_sizes(const OpModel* m, int* w, int* h)
{
	int i, cropped = 0, mw = 0, mh = 0;

	/* As op_plan_sizes: textures of unknown size (0) are left out. */
	for (i = 0; i < m->texture_count; i++) {
		const OpTexture* t = &m->textures[i];

		if (t->orig_w == 0 || t->orig_h == 0) {
			continue;
		}
		if (mw == 0 || t->orig_w < mw) {
			mw = t->orig_w;
		}
		if (mh == 0 || t->orig_h < mh) {
			mh = t->orig_h;
		}
	}
	for (i = 0; i < m->texture_count; i++) {
		const OpTexture* t = &m->textures[i];

		if (t->orig_w != 0 && t->orig_h != 0 && (t->orig_w > mw || t->orig_h > mh)) {
			cropped++;
		}
	}
	*w = mw;
	*h = mh;
	return cropped;
}
