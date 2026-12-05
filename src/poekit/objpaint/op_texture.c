/* op_texture.c - objpaint.poe: a model's textures between their files and
 * the FLIC frames.
 *
 * One texture per frame, all of one size (the plan of op_plan_sizes: the
 * least width and least height, larger files cropped to it).  Each texture
 * keeps a shadow copy of its frame's indices and palette for the renderer;
 * import fills it from the file, sync from the frame as painted.  The frames
 * themselves are the host's: the module's builtins write and read them. */
#include "op_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "op_file.h"

static void set_rgb(OpTexture* tex)
{
	int i;

	for (i = 0; i < 256; i++) {
		tex->rgb[i] = ((uint32_t)tex->pal[i][0] << 16) | ((uint32_t)tex->pal[i][1] << 8) |
					  (uint32_t)tex->pal[i][2];
	}
}

/* Forget the texture size, the island map built at it and the shadow
 * copies made at it. */
static void unsettle(OpModel* m)
{
	int i;

	for (i = 0; i < m->texture_count; i++) {
		free(m->textures[i].pixels);
		m->textures[i].pixels = NULL;
	}
	free(m->island_map);
	m->island_map = NULL;
	m->tex_w = 0;
	m->tex_h = 0;
}

/* Remove texture ix; material slots that used it lose their texture and
 * those after it move down. */
static void drop_texture(OpModel* m, int ix)
{
	uint32_t i;
	int s;

	free(m->textures[ix].path);
	free(m->textures[ix].pixels);
	free(m->textures[ix].export_path);
	memmove(&m->textures[ix], &m->textures[ix + 1],
			(size_t)(m->texture_count - ix - 1) * sizeof(OpTexture));
	m->texture_count--;
	for (i = 0; i < m->material_count; i++) {
		for (s = 0; s < OP_SLOT_COUNT; s++) {
			int16_t* t = &m->materials[i].texture[s];

			if (*t == ix) {
				*t = -1;
			} else if (*t > ix) {
				(*t)--;
			}
		}
	}
}

Errcode op_model_probe_textures(OpModel* m)
{
	char msg[OP_IMAGE_MSG_SIZE];
	int i = 0;

	while (i < m->texture_count) {
		OpTexture* tex = &m->textures[i];
		OpImageInfo info;
		Errcode err;

		if (tex->path == NULL) { /* blank: its size is already set */
			i++;
			continue;
		}
		msg[0] = '\0';
		err = op_image_info(tex->path, &info, msg, sizeof(msg));
		if (err == Err_no_memory) {
			return err;
		}
		if (err < Success) {
			op_model_warn(m, "Texture cannot be read: %s", msg[0] != '\0' ? msg : tex->path);
			drop_texture(m, i);
			continue;
		}
		tex->orig_w = (uint16_t)info.w;
		tex->orig_h = (uint16_t)info.h;
		i++;
	}
	unsettle(m);
	return Success;
}

int op_model_material_texture(const OpModel* m, int material, int slot)
{
	int t;

	if (material < 0 || material >= m->material_count || slot < 0 || slot >= OP_SLOT_COUNT) {
		return -1;
	}
	t = m->materials[material].texture[slot];
	return t >= 0 && t < m->texture_count ? t : -1;
}

Errcode op_model_add_texture(OpModel* m, const char* path, int w, int h, char* msg, size_t msg_size)
{
	OpTexture* tex;
	char* copy = NULL;
	uint32_t i;

	if (msg != NULL && msg_size > 0) {
		msg[0] = '\0';
	}
	if (m->texture_count > 0) {
		return Err_extant;
	}
	if (m->material_count == 0) {
		return Err_bad_input; /* no model */
	}
	if (path != NULL) {
		OpImageInfo info;
		Errcode err = op_image_info(path, &info, msg, msg_size);

		if (err < Success) {
			return err;
		}
		w = info.w;
		h = info.h;
		copy = op_path_normalize(path);
		if (copy == NULL) {
			return Err_no_memory;
		}
	} else if (w < 1 || h < 1 || w > OP_MAX_TEX_SIDE || h > OP_MAX_TEX_SIDE ||
			   (size_t)w * (size_t)h > OP_IMAGE_MAX_PIXELS) {
		return Err_range;
	}
	tex = (OpTexture*)calloc(1, sizeof(OpTexture));
	if (tex == NULL) {
		free(copy);
		return Err_no_memory;
	}
	free(m->textures);
	m->textures = tex;
	tex->path = copy;
	tex->slot = OP_SLOT_KD;
	tex->orig_w = (uint16_t)w;
	tex->orig_h = (uint16_t)h;
	m->texture_count = 1;
	for (i = 0; i < m->material_count; i++) {
		m->materials[i].texture[OP_SLOT_KD] = 0;
	}
	unsettle(m);
	return Success;
}

Errcode op_model_settle_texture_size(OpModel* m)
{
	int w, h;

	if (m->island_map != NULL) {
		return Success;
	}
	op_model_plan_texture_sizes(m, &w, &h);
	if (w < 1 || h < 1) {
		return Err_not_found;
	}
	return op_model_build_island_map(m, w, h);
}

bool op_model_texture_is_cropped(OpModel* m, int ix)
{
	const OpTexture* tex;

	if (ix < 0 || ix >= m->texture_count || op_model_settle_texture_size(m) < Success) {
		return false;
	}
	tex = &m->textures[ix];
	return tex->orig_w > m->tex_w || tex->orig_h > m->tex_h;
}

/* The blank texture's frame: every pixel OP_BLANK_FILL. */
static Errcode make_blank(int w, int h, OpIndexed* out)
{
	int r, g, b, i;

	op_indexed_free(out);
	out->pixels = (uint8_t*)malloc((size_t)w * (size_t)h);
	if (out->pixels == NULL) {
		return Err_no_memory;
	}
	memset(out->pixels, OP_BLANK_FILL, (size_t)w * (size_t)h);
	out->w = w;
	out->h = h;
	i = 0;
	for (r = 0; r < 6; r++) {
		for (g = 0; g < 6; g++) {
			for (b = 0; b < 6; b++) {
				out->pal[i][0] = (uint8_t)(r * 51);
				out->pal[i][1] = (uint8_t)(g * 51);
				out->pal[i][2] = (uint8_t)(b * 51);
				i++;
			}
		}
	}
	for (; i < 256; i++) {
		uint8_t v = (uint8_t)((i - 216) * 255 / 39);

		out->pal[i][0] = out->pal[i][1] = out->pal[i][2] = v;
	}
	for (i = 0; i < 256; i++) {
		out->rgb[i] = ((uint32_t)out->pal[i][0] << 16) | ((uint32_t)out->pal[i][1] << 8) |
					  (uint32_t)out->pal[i][2];
	}
	out->colors = 256;
	out->quantized = false;
	out->swapped_from = -1;
	return Success;
}

/* Make sure texture ix has a shadow copy of the texture size. */
static Errcode shadow_of(OpModel* m, OpTexture* tex)
{
	if (tex->pixels == NULL) {
		tex->pixels = (uint8_t*)malloc((size_t)m->tex_w * (size_t)m->tex_h);
		if (tex->pixels == NULL) {
			return Err_no_memory;
		}
	}
	return Success;
}

Errcode op_model_import_texture(OpModel* m, int ix, int flags, OpIndexed* out, char* msg,
								size_t msg_size)
{
	OpTexture* tex;
	bool keyed = (flags & OP_IMPORT_ALPHA) != 0;
	Errcode err;

	if (msg != NULL && msg_size > 0) {
		msg[0] = '\0';
	}
	if (ix < 0 || ix >= m->texture_count) {
		return Err_range;
	}
	err = op_model_settle_texture_size(m);
	if (err < Success) {
		return err;
	}
	tex = &m->textures[ix];
	if (tex->path == NULL) {
		err = make_blank(m->tex_w, m->tex_h, out);
	} else {
		OpImage img;

		op_image_init(&img);
		err = op_image_load(&img, tex->path, msg, msg_size);
		if (err >= Success && (img.w < m->tex_w || img.h < m->tex_h)) {
			if (msg != NULL && msg_size > 0) {
				snprintf(msg, msg_size, "%s: is now %dx%d, smaller than the texture size %dx%d",
						 tex->path, img.w, img.h, m->tex_w, m->tex_h);
			}
			err = Err_wrong_res;
		}
		if (err >= Success) {
			keyed = keyed || img.has_alpha;
			err = op_image_import(&img, m->tex_w, m->tex_h,
								  keyed ? flags | OP_IMPORT_ALPHA : flags & ~OP_IMPORT_ALPHA, out,
								  msg, msg_size);
		}
		op_image_free(&img);
	}
	if (err >= Success) {
		err = shadow_of(m, tex);
	}
	if (err < Success) {
		op_indexed_free(out);
		return err;
	}
	memcpy(tex->pixels, out->pixels, (size_t)m->tex_w * (size_t)m->tex_h);
	memcpy(tex->pal, out->pal, sizeof(tex->pal));
	set_rgb(tex);
	tex->alpha = keyed;
	return Success;
}

Errcode op_model_sync_texture(OpModel* m, int ix, const uint8_t* pixels, int w, int h,
							  const uint8_t (*pal)[3])
{
	OpTexture* tex;
	Errcode err;

	if (ix < 0 || ix >= m->texture_count || pixels == NULL || pal == NULL) {
		return ix < 0 || ix >= m->texture_count ? Err_range : Err_bad_input;
	}
	err = op_model_settle_texture_size(m);
	if (err < Success) {
		return err;
	}
	if (w != m->tex_w || h != m->tex_h) {
		return Err_wrong_res;
	}
	tex = &m->textures[ix];
	err = shadow_of(m, tex);
	if (err < Success) {
		return err;
	}
	memcpy(tex->pixels, pixels, (size_t)w * (size_t)h);
	memcpy(tex->pal, pal, sizeof(tex->pal));
	set_rgb(tex);
	return Success;
}
