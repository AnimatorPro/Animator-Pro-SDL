/* op_model.h - objpaint.poe: the loaded model.
 *
 * An OBJ with its MTLs, flattened into triangles that carry their part,
 * material and UV island; the distinct texture files the materials use, one
 * per FLIC frame (frame index = texture index); and, once the texture size is
 * known, a map from texel to UV island.
 *
 * Loading never fails on content it can skip: unknown statements are
 * ignored, malformed lines and faces are dropped and counted, and missing
 * MTLs or texture files leave materials untextured.  What was skipped is
 * reported in a list of warnings.  A model is refused only when it has no
 * faces, or no face has UVs (there would be nothing to paint), or it cannot
 * be read or held in memory. */
#ifndef OP_MODEL_H
#define OP_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#include "op_math.h"
#include "stdtypes.h"
#include "errcodes.h"

/* Material slots, in the order the texture set is built. */
enum { OP_SLOT_KD, OP_SLOT_KS, OP_SLOT_KE, OP_SLOT_NS, OP_SLOT_D, OP_SLOT_BUMP, OP_SLOT_COUNT };

/* OpTri.t[] of a triangle whose face had no vt; OpTri.island too. */
#define OP_NO_UV UINT32_MAX
#define OP_NO_ISLAND UINT16_MAX

/* Limits: indices are 32 bits with UINT32_MAX reserved; part and material
 * indices are 16 bits; texture indices are int16 with -1 for none; island ids
 * are 16 bits with OP_NO_ISLAND reserved, and the island map holds id + 1. */
#define OP_MAX_ELEMENTS 0x7fffffffu
#define OP_MAX_PARTS 65535u
#define OP_MAX_MATERIALS 65535u
#define OP_MAX_TEXTURES 32767u
#define OP_MAX_ISLANDS 65535u
#define OP_MAX_WARNINGS 64

/* Largest OBJ and MTL files read, and the largest island map. */
#define OP_MAX_OBJ_BYTES ((size_t)1 << 30)
#define OP_MAX_MTL_BYTES ((size_t)1 << 26)
#define OP_MAX_TEX_SIDE 16384

/* Why a load was refused (OpModel.load_error); the script maps these to its
 * own strings. */
typedef enum {
	OP_LOAD_OK = 0,
	OP_LOAD_NOT_FOUND, /* the OBJ cannot be opened */
	OP_LOAD_READ,      /* reading it failed */
	OP_LOAD_TOO_BIG,   /* the file, or a count in it, is beyond a limit above */
	OP_LOAD_NO_MEMORY,
	OP_LOAD_NO_FACES, /* nothing to draw */
	OP_LOAD_NO_UVS,   /* "This model has no UVs." */
} OpLoadError;

typedef struct OpTri {
	uint32_t v[3];     /* position indices */
	uint32_t t[3];     /* uv indices; OP_NO_UV when the face has no vt */
	uint16_t part;     /* index into parts[] */
	uint16_t material; /* index into materials[] */
	uint16_t island;   /* UV island id; OP_NO_ISLAND without UVs */
	OpVec3 normal;     /* geometric, unit length; zero for a degenerate triangle */
} OpTri;

typedef struct OpPart {
	char* name; /* as written after o / g; the OBJ's file name for an unnamed part */
	uint32_t first_tri, tri_count;
	OpVec3 bmin, bmax;
} OpPart;

/* One map statement of a material: the file-name token as written and where
 * it sits in its MTL, so the MTL can be rewritten with only that token
 * changed. */
typedef struct OpMapRef {
	char* file;     /* the token, NULL when the slot has no map */
	char* resolved; /* the existing file it names, NULL if none was found */
	uint16_t mtl;   /* index into mtl_paths[] */
	uint32_t at;    /* byte offset of the token in that MTL */
	uint32_t len;   /* its length in bytes */
} OpMapRef;

typedef struct OpMaterial {
	char* name;
	float kd[3];
	int16_t texture[OP_SLOT_COUNT]; /* index into textures[], -1 if none */
	OpMapRef map[OP_SLOT_COUNT];
	bool defined; /* by newmtl; false for a usemtl no MTL defines, or none */
	uint32_t tri_count;
	OpVec3 bmin, bmax;
} OpMaterial;

typedef struct OpTexture { /* one per distinct file == one FLIC frame */
	char* path;            /* resolved, normalised */
	uint8_t slot;          /* slot of first use, for naming on export */
	uint16_t orig_w, orig_h;
	bool alpha;
	uint8_t* pixels; /* shadow copy, tex_w * tex_h indices; NULL until imported */
	uint8_t pal[256][3];
	uint32_t rgb[256];
	uint8_t to_active[256];
} OpTexture;

typedef struct OpModel {
	OpVec3* pos;
	OpUv* uv;
	OpTri* tris;
	OpPart* parts;
	OpMaterial* materials;
	OpTexture* textures;
	uint32_t pos_count, uv_count, tri_count;
	uint16_t part_count, material_count, texture_count;
	uint16_t island_count;

	char* obj_path;
	char** mtl_paths; /* resolved MTLs that were read, in mtllib order */
	uint16_t mtl_count;

	OpLoadError load_error;
	uint32_t faces_without_uv;
	char** warnings;
	int warning_count;
	bool warnings_truncated;

	int tex_w, tex_h;     /* one size for all textures */
	uint16_t* island_map; /* tex_w * tex_h: island id + 1 covering each texel, 0 = none */
	OpVec3 bmin, bmax;
} OpModel;

void op_model_init(OpModel* m);

/* Free everything the model holds and leave it empty (as after init). */
void op_model_free(OpModel* m);

/* Load the OBJ at path and the MTLs it names, replacing whatever m held.  On
 * failure m is left empty except for load_error and the warnings. */
Errcode op_model_load(OpModel* m, const char* path);

/* The same from OBJ text in memory; path places it (MTLs are looked for
 * beside it) and names an unnamed part.  data need not be NUL-terminated. */
Errcode op_model_load_text(OpModel* m, const char* path, const char* data, size_t size);

int op_model_warning_count(const OpModel* m);
const char* op_model_warning(const OpModel* m, int ix); /* NULL out of range */

/* An English fallback for a load error. */
const char* op_load_error_text(OpLoadError e);

/* Rasterize every UV triangle at w x h, conservatively and with UVs wrapped,
 * into island_map (replacing any earlier one); sets tex_w and tex_h.  Where
 * islands overlap, the triangle that comes first in the file wins. */
Errcode op_model_build_island_map(OpModel* m, int w, int h);

/* Island id + 1 at texel (x, y), 0 for none or outside the map. */
int op_model_island_at(const OpModel* m, int x, int y);

/* The size every texture is cropped to (op_plan_sizes over the textures'
 * orig_w and orig_h, which the caller has set from the files); returns how
 * many textures will be cropped. */
int op_model_plan_texture_sizes(const OpModel* m, int* w, int* h);

/*----------------------------------------------------------------------------
 * Between the loader's parts (op_obj.c, op_mtl.c, op_island.c)
 *--------------------------------------------------------------------------*/

/* Append a warning, printf style.  Past OP_MAX_WARNINGS the rest are
 * dropped and the last entry says so. */
void op_model_warn(OpModel* m, const char* fmt, ...);

/* The material named name, appending a new, undefined one if there is none.
 * -1 when out of memory or materials. */
int op_model_material(OpModel* m, const char* name, Errcode* err);

/* Parse one MTL's text, defining materials in m.  mtl_ix is its index in
 * mtl_paths[]; map files are resolved relative to its directory.  Sets
 * *options_seen when a map line carried options (they are skipped). */
Errcode op_mtl_parse(OpModel* m, uint16_t mtl_ix, const char* data, size_t size,
					 bool* options_seen);

/* Label UV islands over shared UV edges: sets each triangle's island and
 * island_count. */
Errcode op_model_label_islands(OpModel* m);

#endif /* OP_MODEL_H */
