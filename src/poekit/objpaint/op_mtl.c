/* op_mtl.c - objpaint.poe: the MTL parser.
 *
 * Reads newmtl, Kd and the six map statements; everything else is skipped.
 * Map options (-o, -s, -bm, ...) are stepped over and reported once by the
 * caller.  For each map the file-name token's byte range is kept so the MTL
 * can later be rewritten with only that token changed. */
#include "op_model.h"

#include <stdlib.h>
#include <string.h>

#include "op_file.h"
#include "op_text.h"

/* The slot a map keyword names, -1 if it is not one. */
static int map_slot(const char* p, const char* end)
{
	if (op_word_ieq(p, end, "map_Kd")) {
		return OP_SLOT_KD;
	}
	if (op_word_ieq(p, end, "map_Ks")) {
		return OP_SLOT_KS;
	}
	if (op_word_ieq(p, end, "map_Ke")) {
		return OP_SLOT_KE;
	}
	if (op_word_ieq(p, end, "map_Ns")) {
		return OP_SLOT_NS;
	}
	if (op_word_ieq(p, end, "map_d")) {
		return OP_SLOT_D;
	}
	if (op_word_ieq(p, end, "map_bump") || op_word_ieq(p, end, "bump")) {
		return OP_SLOT_BUMP;
	}
	return -1;
}

/* How many arguments a map option takes; -3 for "up to three numbers". */
static int option_args(const char* p, const char* end)
{
	static const char* const one[] = {"-blendu", "-blendv", "-boost", "-cc",   "-clamp",
									  "-texres", "-bm",     "-imfchan", "-type"};
	size_t i;

	for (i = 0; i < sizeof(one) / sizeof(one[0]); i++) {
		if (op_word_ieq(p, end, one[i])) {
			return 1;
		}
	}
	if (op_word_ieq(p, end, "-mm")) {
		return 2;
	}
	return -3; /* -o, -s, -t and anything unknown */
}

/* Step over the options at the start of a map statement's arguments. */
static const char* skip_options(const char* p, const char* end, bool* seen)
{
	p = op_skip_space(p, end);
	while (p + 1 < end && p[0] == '-' &&
		   ((p[1] >= 'a' && p[1] <= 'z') || (p[1] >= 'A' && p[1] <= 'Z'))) {
		const char* tok_end = op_token_end(p, end);
		int n = option_args(p, tok_end);
		int i;

		*seen = true;
		p = op_skip_space(tok_end, end);
		if (n > 0) {
			for (i = 0; i < n && p < end; i++) {
				p = op_skip_space(op_token_end(p, end), end);
			}
		} else {
			float f;
			const char* q;

			for (i = 0; i < -n && p < end; i++) {
				q = op_token_end(p, end);
				if (!op_parse_float_token(&p, end, &f) && !op_word_ieq(p, q, "on") &&
					!op_word_ieq(p, q, "off")) {
					break;
				}
				p = op_skip_space(q, end);
			}
		}
	}
	return p;
}

static void set_map(OpModel* m, OpMaterial* mat, int slot, uint16_t mtl_ix, const char* data,
					const char* p, const char* end, Errcode* err)
{
	OpMapRef* ref = &mat->map[slot];
	char* file = op_strndup(p, end);
	char* dir;
	char* resolved;

	if (file == NULL) {
		*err = Err_no_memory;
		return;
	}
	dir = op_path_dir(m->mtl_paths[mtl_ix]);
	if (dir == NULL) {
		free(file);
		*err = Err_no_memory;
		return;
	}
	resolved = op_path_resolve(dir, file);
	free(dir);
	if (resolved == NULL) {
		op_model_warn(m, "Texture not found: %s", file);
	}
	free(ref->file);
	free(ref->resolved);
	ref->file = file;
	ref->resolved = resolved;
	ref->mtl = mtl_ix;
	ref->at = (uint32_t)(p - data);
	ref->len = (uint32_t)(end - p);
}

Errcode op_mtl_parse(OpModel* m, uint16_t mtl_ix, const char* data, size_t size,
					 bool* options_seen)
{
	OpLines lines;
	const char* ls;
	const char* le;
	int cur = -1; /* material being defined */
	Errcode err = Success;

	if (size > OP_MAX_MTL_BYTES) {
		return Err_too_big;
	}
	op_lines_init(&lines, data, size);
	while (err >= Success && op_lines_next(&lines, &ls, &le)) {
		const char* p = op_skip_space(ls, le);
		const char* kw_end = op_token_end(p, le);
		int slot;

		if (p == le || *p == '#') {
			continue;
		}
		if (op_word_eq(p, kw_end, "newmtl")) {
			const char* ns = kw_end;
			const char* ne = le;
			char* name;

			op_trim(&ns, &ne);
			name = op_strndup(ns, ne);
			if (name == NULL) {
				return Err_no_memory;
			}
			cur = op_model_material(m, name, &err);
			free(name);
			if (cur >= 0) {
				m->materials[cur].defined = true;
			}
			continue;
		}
		if (cur < 0) {
			continue;
		}
		if (op_word_ieq(p, kw_end, "Kd")) {
			const char* q = kw_end;
			float c[3];
			int n = 0;

			while (n < 3 && op_parse_float_token(&q, le, &c[n])) {
				n++;
			}
			if (n == 1) {
				c[1] = c[2] = c[0];
			}
			if (n == 1 || n == 3) {
				memcpy(m->materials[cur].kd, c, sizeof(c));
			}
			continue;
		}
		slot = map_slot(p, kw_end);
		if (slot >= 0) {
			const char* fs = skip_options(kw_end, le, options_seen);
			const char* fe = le;

			op_trim(&fs, &fe);
			if (fs < fe) {
				set_map(m, &m->materials[cur], slot, mtl_ix, data, fs, fe, &err);
			}
		}
	}
	return err;
}
