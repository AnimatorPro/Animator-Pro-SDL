/* op_view.c - objpaint.poe: the views' pictures (design 6.5, 6.6).
 *
 * The texture view: the active texture's shadow copy through its rgb[] at
 * the view's zoom and pan, the surround outside it, then the UV wires of the
 * triangles that use the texture and, from zoom 4, their vertex dots.  The
 * picture is rendered whole on every call (the service passes no dirty
 * rectangle): one table lookup per texel and a fill per fat pixel, rows of
 * one texel row copied, then the wires.
 *
 * The 3D view: the model rasterized (op_raster.c) through the camera over
 * the gradient, then its wireframe.
 *
 * Both draw the active part's wires in the highlight colour, over the
 * others. */
#include "op_view.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "op_paint.h"
#include "rastcall.h"

void op_view_init(OpView* v)
{
	memset(v, 0, sizeof(*v));
	v->active = -1;
	v->wire = true;
	v->wire_rgb = OP_WIRE_RGB;
	v->dot_rgb = OP_DOT_RGB;
	v->surround_rgb = OP_SURROUND_RGB;
	v->grad_top_rgb = OP_GRAD_TOP_RGB;
	v->grad_bottom_rgb = OP_GRAD_BOTTOM_RGB;
	v->active_wire_rgb = OP_ACTIVE_WIRE_RGB;
	v->part_kind = OBJ_PART_GROUP;
	v->part_ix = -1;
	v->glancing_cutoff = OP_GLANCING_CUTOFF;
	v->seam_padding = OP_SEAM_PADDING;
	v->limit_mode = OP_LIMIT_OFF;
	v->limit_angle = OP_LIMIT_ANGLE;
	v->limit_distance = OP_LIMIT_DISTANCE;
	v->limit_connected = -1;
	op_camera_init(&v->camera);
}

void op_view_free(OpView* v)
{
	free(v->stroke_mask);
	op_view_init(v);
}

static bool part_ok(const OpModel* m, int kind, int ix)
{
	if (kind == OBJ_PART_GROUP) {
		return ix >= 0 && ix < m->part_count;
	}
	return kind == OBJ_PART_MATERIAL && ix >= 0 && ix < m->material_count;
}

bool op_view_set_active_part(OpView* v, const OpModel* m, int kind, int ix)
{
	bool ok = ix == -1 ? (kind == OBJ_PART_GROUP || kind == OBJ_PART_MATERIAL)
					   : part_ok(m, kind, ix);

	v->part_kind = ok ? kind : OBJ_PART_GROUP;
	v->part_ix = ok ? ix : -1;
	return ok;
}

int op_view_pick(const OpView* v, const OpModel* m, int x, int y, int kind)
{
	const OpRaster* r = v->raster;
	uint32_t it;
	const OpTri* t;

	if (r == NULL || r->item == NULL || x < 0 || y < 0 || x >= r->w || y >= r->h ||
		(kind != OBJ_PART_GROUP && kind != OBJ_PART_MATERIAL)) {
		return -1;
	}
	it = r->item[(size_t)y * (size_t)r->w + (size_t)x];
	if (it == 0 || it - 1 >= m->tri_count || r->plane_count != m->tri_count) {
		return -1;
	}
	t = &m->tris[it - 1];
	return kind == OBJ_PART_GROUP ? (int)t->part : (int)t->material;
}

/* Pixel (px, py) of r shows a triangle that sampled the active texture. */
static bool paintable(const OpView* v, const OpModel* m, int px, int py)
{
	const OpRaster* r = v->raster;
	size_t i;
	uint32_t it;
	const OpRasterPlane* p;

	if (px < 0 || py < 0 || px >= r->w || py >= r->h) {
		return false;
	}
	i = (size_t)py * (size_t)r->w + (size_t)px;
	it = r->item[i];
	if (it == 0 || it - 1 >= m->tri_count || r->texel[i * 2] == OP_RASTER_NO_TEXEL) {
		return false;
	}
	p = &r->planes[it - 1];
	return p->valid && p->texture >= 0 && p->texture == v->active;
}

/* Brush cells up to this many are marked on the stack. */
#define FOOT_STACK 4096

int op_view_brush_footprint(const OpView* v, const OpModel* m, int x, int y, const uint8_t* brush,
							int bw, int bh, int cx, int cy, Short_xy* out, int capacity)
{
	const OpRaster* r = v->raster;
	uint8_t stack_set[FOOT_STACK];
	uint8_t* set = stack_set;
	size_t cells;
	int bx, by, n = 0, any = 0, centre = 0;

	if (r == NULL || r->item == NULL || r->texel == NULL || r->planes == NULL ||
		r->plane_count != m->tri_count || v->active < 0 || brush == NULL || bw <= 0 ||
		bh <= 0 || out == NULL || capacity <= 0) {
		return 0;
	}
	cells = (size_t)bw * (size_t)bh;
	if (cells > FOOT_STACK && (set = (uint8_t*)malloc(cells)) == NULL) {
		return 0;
	}
	x -= cx;
	y -= cy;
	for (by = 0; by < bh; by++) {
		for (bx = 0; bx < bw; bx++) {
			size_t i = (size_t)by * (size_t)bw + (size_t)bx;

			set[i] = (uint8_t)(brush[i] != 0 && paintable(v, m, x + bx, y + by));
			any |= set[i];
		}
	}
	for (by = 0; any && by < bh; by++) {
		for (bx = 0; bx < bw && n < capacity; bx++) {
			const uint8_t* s = set + (size_t)by * (size_t)bw + (size_t)bx;

			if (!*s || (bx > 0 && s[-1] && bx < bw - 1 && s[1] && by > 0 && s[-bw] &&
						by < bh - 1 && s[bw])) {
				continue;
			}
			out[n].x = (SHORT)(x + bx);
			out[n].y = (SHORT)(y + by);
			centre |= bx == cx && by == cy;
			n++;
		}
	}
	if (any && !centre && n < capacity) {
		out[n].x = (SHORT)(x + cx);
		out[n].y = (SHORT)(y + cy);
		n++;
	}
	if (set != stack_set) {
		free(set);
	}
	return n;
}

void op_view_wire_opts(const OpView* v, OpWireOpts* w)
{
	op_raster_default_wire(w);
	w->wire_rgb = v->wire_rgb;
	w->active_rgb = v->active_wire_rgb;
	w->dot_rgb = v->dot_rgb;
	w->part_kind = v->part_kind;
	w->part_ix = v->part_ix;
}

void op_view_raster_opts(const OpView* v, const OpModel* m, OpRasterOpts* o)
{
	op_raster_default_opts(o);
	o->flags = (v->backfaces ? OP_RASTER_BACKFACES : 0u) | (v->affine ? OP_RASTER_AFFINE : 0u);
	o->grad_top = v->grad_top_rgb;
	o->grad_bottom = v->grad_bottom_rgb;
	if (v->isolate && v->part_ix >= 0) {
		o->flags |= OP_RASTER_ISOLATE;
		o->part_kind = v->part_kind;
		o->part_ix = v->part_ix;
	}
	if (v->active >= 0 && v->active < m->texture_count && m->textures[v->active].slot < OP_SLOT_COUNT) {
		o->slot = m->textures[v->active].slot;
	}
}

static bool rgb_value(double value, uint32_t* out)
{
	if (!(value >= 0.0 && value <= (double)0xFFFFFF)) {
		return false;
	}
	*out = (uint32_t)value;
	return true;
}

Errcode op_view_set_option(OpView* v, int option, double value)
{
	switch (option) {
		case OBJ_OPT_WIRE:
			v->wire = value != 0.0;
			return Success;
		case OBJ_OPT_WIRE_RGB:
			return rgb_value(value, &v->wire_rgb) ? Success : Err_bad_input;
		case OBJ_OPT_DOT_RGB:
			return rgb_value(value, &v->dot_rgb) ? Success : Err_bad_input;
		case OBJ_OPT_SURROUND_RGB:
			return rgb_value(value, &v->surround_rgb) ? Success : Err_bad_input;
		case OBJ_OPT_BACKFACES:
			v->backfaces = value != 0.0;
			return Success;
		case OBJ_OPT_AFFINE:
			v->affine = value != 0.0;
			return Success;
		case OBJ_OPT_GRAD_TOP_RGB:
			return rgb_value(value, &v->grad_top_rgb) ? Success : Err_bad_input;
		case OBJ_OPT_GRAD_BOTTOM_RGB:
			return rgb_value(value, &v->grad_bottom_rgb) ? Success : Err_bad_input;
		case OBJ_OPT_UP_Y:
			v->up_y = value != 0.0;
			return Success;
		case OBJ_OPT_ISOLATE:
			v->isolate = value != 0.0;
			return Success;
		case OBJ_OPT_ACTIVE_WIRE_RGB:
			return rgb_value(value, &v->active_wire_rgb) ? Success : Err_bad_input;
		case OBJ_OPT_PAINT_BACKFACES:
			v->paint_backfaces = value != 0.0;
			return Success;
		case OBJ_OPT_GLANCING_CUTOFF:
			if (!(value >= 0.0 && value <= 90.0)) {
				return Err_bad_input;
			}
			v->glancing_cutoff = value;
			return Success;
		case OBJ_OPT_SEAM_PADDING:
			if (!(value >= 0.0 && value <= (double)OP_SEAM_PADDING_MAX) || value != floor(value)) {
				return Err_bad_input;
			}
			v->seam_padding = (int)value;
			return Success;
		case OBJ_OPT_LIMIT_MODE:
			if (!(value >= 0.0 && value < (double)OP_LIMIT_COUNT) || value != floor(value)) {
				return Err_bad_input;
			}
			v->limit_mode = (int)value;
			return Success;
		case OBJ_OPT_LIMIT_ANGLE:
			if (!(value >= 0.0 && value <= 180.0)) {
				return Err_bad_input;
			}
			v->limit_angle = value;
			return Success;
		case OBJ_OPT_LIMIT_DISTANCE:
			if (!(value >= 0.0 && value <= 100.0)) {
				return Err_bad_input;
			}
			v->limit_distance = value;
			return Success;
		case OBJ_OPT_LIMIT_CONNECTED:
			if (value != -1.0 && value != 0.0 && value != 1.0) {
				return Err_bad_input;
			}
			v->limit_connected = (int)value;
			return Success;
		case OBJ_OPT_TEXEL_BRUSH:
			v->texel_brush = value != 0.0;
			return Success;
		default: /* OBJ_OPT_CAMERA_PLACED is read only */
			return Err_bad_input;
	}
}

double op_view_get_option(const OpView* v, int option)
{
	switch (option) {
		case OBJ_OPT_WIRE:
			return v->wire ? 1.0 : 0.0;
		case OBJ_OPT_WIRE_RGB:
			return (double)v->wire_rgb;
		case OBJ_OPT_DOT_RGB:
			return (double)v->dot_rgb;
		case OBJ_OPT_SURROUND_RGB:
			return (double)v->surround_rgb;
		case OBJ_OPT_BACKFACES:
			return v->backfaces ? 1.0 : 0.0;
		case OBJ_OPT_AFFINE:
			return v->affine ? 1.0 : 0.0;
		case OBJ_OPT_GRAD_TOP_RGB:
			return (double)v->grad_top_rgb;
		case OBJ_OPT_GRAD_BOTTOM_RGB:
			return (double)v->grad_bottom_rgb;
		case OBJ_OPT_UP_Y:
			return v->up_y ? 1.0 : 0.0;
		case OBJ_OPT_CAMERA_PLACED:
			return v->camera.placed ? 1.0 : 0.0;
		case OBJ_OPT_ISOLATE:
			return v->isolate ? 1.0 : 0.0;
		case OBJ_OPT_ACTIVE_WIRE_RGB:
			return (double)v->active_wire_rgb;
		case OBJ_OPT_PAINT_BACKFACES:
			return v->paint_backfaces ? 1.0 : 0.0;
		case OBJ_OPT_GLANCING_CUTOFF:
			return v->glancing_cutoff;
		case OBJ_OPT_SEAM_PADDING:
			return (double)v->seam_padding;
		case OBJ_OPT_LIMIT_MODE:
			return (double)v->limit_mode;
		case OBJ_OPT_LIMIT_ANGLE:
			return v->limit_angle;
		case OBJ_OPT_LIMIT_DISTANCE:
			return v->limit_distance;
		case OBJ_OPT_LIMIT_CONNECTED:
			return (double)v->limit_connected;
		case OBJ_OPT_TEXEL_BRUSH:
			return v->texel_brush ? 1.0 : 0.0;
		default:
			return -1.0;
	}
}

/*----------------------------------------------------------------------------
 * State string
 *--------------------------------------------------------------------------*/

Errcode op_view_get_state(const OpView* v, char* buf, int size)
{
	char s[OP_STATE_SIZE];
	int n;

	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	buf[0] = '\0';
	n = snprintf(s, sizeof(s),
				 "wire=%d wire_rgb=%06lx dot_rgb=%06lx surround_rgb=%06lx backfaces=%d "
				 "affine=%d grad_top=%06lx grad_bottom=%06lx up_y=%d isolate=%d "
				 "active_wire_rgb=%06lx paint_backfaces=%d glancing=%.17g seam_padding=%d "
				 "limit=%d limit_angle=%.17g limit_dist=%.17g limit_connected=%d "
				 "texel_brush=%d",
				 v->wire ? 1 : 0, (unsigned long)v->wire_rgb, (unsigned long)v->dot_rgb,
				 (unsigned long)v->surround_rgb, v->backfaces ? 1 : 0, v->affine ? 1 : 0,
				 (unsigned long)v->grad_top_rgb, (unsigned long)v->grad_bottom_rgb, v->up_y ? 1 : 0,
				 v->isolate ? 1 : 0, (unsigned long)v->active_wire_rgb, v->paint_backfaces ? 1 : 0,
				 v->glancing_cutoff, v->seam_padding, v->limit_mode, v->limit_angle,
				 v->limit_distance, v->limit_connected, v->texel_brush ? 1 : 0);
	if (n >= 0 && n < (int)sizeof(s) - 1 && v->camera.placed) {
		int k;

		s[n++] = ' ';
		k = op_camera_state(&v->camera, s + n, (int)sizeof(s) - n);
		n = k < 0 ? -1 : n + k;
	}
	if (n < 0 || n >= (int)sizeof(s) || n >= size) {
		return Err_too_big;
	}
	memcpy(buf, s, (size_t)n + 1);
	return Success;
}

/* The value of one word: decimal (base 10) or hex (base 16), all of it. */
static bool state_number(const char* s, size_t n, int base, unsigned long* out)
{
	char tmp[16];
	char* end;

	if (n == 0 || n >= sizeof(tmp)) {
		return false;
	}
	memcpy(tmp, s, n);
	tmp[n] = '\0';
	if (tmp[0] == '-' || tmp[0] == '+') {
		return false;
	}
	*out = strtoul(tmp, &end, base);
	return *end == '\0';
}

/* One finite decimal number, all of the word (a sign allowed). */
static bool state_double(const char* s, size_t n, double* out)
{
	char tmp[64];
	char* end;

	if (n == 0 || n >= sizeof(tmp)) {
		return false;
	}
	memcpy(tmp, s, n);
	tmp[n] = '\0';
	*out = strtod(tmp, &end);
	return end == tmp + n && isfinite(*out);
}

Errcode op_view_set_state(OpView* v, const char* state)
{
	enum { WORD_BOOL, WORD_HEX, WORD_WHOLE, WORD_REAL };
	static const struct {
		const char* key;
		int option;
		int kind;
	} keys[] = {
		{"wire", OBJ_OPT_WIRE, WORD_BOOL},
		{"wire_rgb", OBJ_OPT_WIRE_RGB, WORD_HEX},
		{"dot_rgb", OBJ_OPT_DOT_RGB, WORD_HEX},
		{"surround_rgb", OBJ_OPT_SURROUND_RGB, WORD_HEX},
		{"backfaces", OBJ_OPT_BACKFACES, WORD_BOOL},
		{"affine", OBJ_OPT_AFFINE, WORD_BOOL},
		{"grad_top", OBJ_OPT_GRAD_TOP_RGB, WORD_HEX},
		{"grad_bottom", OBJ_OPT_GRAD_BOTTOM_RGB, WORD_HEX},
		{"up_y", OBJ_OPT_UP_Y, WORD_BOOL},
		{"isolate", OBJ_OPT_ISOLATE, WORD_BOOL},
		{"active_wire_rgb", OBJ_OPT_ACTIVE_WIRE_RGB, WORD_HEX},
		{"paint_backfaces", OBJ_OPT_PAINT_BACKFACES, WORD_BOOL},
		{"glancing", OBJ_OPT_GLANCING_CUTOFF, WORD_REAL},
		{"seam_padding", OBJ_OPT_SEAM_PADDING, WORD_WHOLE},
		{"limit", OBJ_OPT_LIMIT_MODE, WORD_WHOLE},
		{"limit_angle", OBJ_OPT_LIMIT_ANGLE, WORD_REAL},
		{"limit_dist", OBJ_OPT_LIMIT_DISTANCE, WORD_REAL},
		{"limit_connected", OBJ_OPT_LIMIT_CONNECTED, WORD_REAL},
		{"texel_brush", OBJ_OPT_TEXEL_BRUSH, WORD_BOOL},
	};
	OpView next;
	const char* p = state;

	if (state == NULL) {
		return Err_bad_input;
	}
	next = *v;
	while (*p != '\0') {
		const char* word;
		const char* eq;
		size_t klen, vlen, i;

		while (*p == ' ' || *p == '\t') {
			++p;
		}
		word = p;
		while (*p != '\0' && *p != ' ' && *p != '\t') {
			++p;
		}
		if (p == word) {
			break;
		}
		eq = memchr(word, '=', (size_t)(p - word));
		if (eq == NULL) {
			continue;
		}
		klen = (size_t)(eq - word);
		vlen = (size_t)(p - eq - 1);
		switch (op_camera_set_word(&next.camera, word, klen, eq + 1, vlen)) {
			case 1:
				continue;
			case -1:
				return Err_bad_input;
			default:
				break;
		}
		for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			unsigned long value = 0;
			double real = 0.0;
			bool ok;

			if (strlen(keys[i].key) != klen || memcmp(keys[i].key, word, klen) != 0) {
				continue;
			}
			switch (keys[i].kind) {
				case WORD_BOOL:
					ok = state_number(eq + 1, vlen, 10, &value) && value <= 1;
					real = (double)value;
					break;
				case WORD_WHOLE:
					ok = state_number(eq + 1, vlen, 10, &value);
					real = (double)value;
					break;
				case WORD_HEX:
					ok = state_number(eq + 1, vlen, 16, &value);
					real = (double)value;
					break;
				default:
					ok = state_double(eq + 1, vlen, &real);
					break;
			}
			if (!ok || op_view_set_option(&next, keys[i].option, real) < Success) {
				return Err_bad_input;
			}
		}
	}
	*v = next;
	return Success;
}

/*----------------------------------------------------------------------------
 * The active texture's shadow copy
 *--------------------------------------------------------------------------*/

void op_view_texture_changed(OpView* v, Rcel* src, const Rectangle* rect)
{
	long x0, y0, x1, y1;

	if (src == NULL || rect == NULL || rect->width == 0 || rect->height == 0) {
		return;
	}
	x0 = rect->x;
	y0 = rect->y;
	x1 = x0 + rect->width;
	y1 = y0 + rect->height;
	if (x0 < 0) {
		x0 = 0;
	}
	if (y0 < 0) {
		y0 = 0;
	}
	if (x1 > src->width) {
		x1 = src->width;
	}
	if (y1 > src->height) {
		y1 = src->height;
	}
	if (x1 <= x0 || y1 <= y0) {
		return;
	}
	if (v->pending_src == src && v->pend_x1 > v->pend_x0) {
		if (v->pend_x0 < x0) {
			x0 = v->pend_x0;
		}
		if (v->pend_y0 < y0) {
			y0 = v->pend_y0;
		}
		if (v->pend_x1 > x1) {
			x1 = v->pend_x1;
		}
		if (v->pend_y1 > y1) {
			y1 = v->pend_y1;
		}
	}
	v->pending_src = src;
	v->pend_x0 = (int)x0;
	v->pend_y0 = (int)y0;
	v->pend_x1 = (int)x1;
	v->pend_y1 = (int)y1;
}

static bool active_ok(const OpView* v, const OpModel* m)
{
	return v->active >= 0 && v->active < m->texture_count && m->tex_w > 0 && m->tex_h > 0;
}

void op_view_flush(OpView* v, OpModel* m)
{
	OpTexture* tex;
	Rcel* src = v->pending_src;
	int y;

	if (src == NULL || v->pend_x1 <= v->pend_x0) {
		return;
	}
	v->pending_src = NULL;
	if (!active_ok(v, m) || src->width != m->tex_w || src->height != m->tex_h) {
		return;
	}
	tex = &m->textures[v->active];
	if (tex->pixels == NULL) {
		/* a texture the script never imported nor synced: read all of it */
		tex->pixels = (uint8_t*)calloc((size_t)m->tex_w * (size_t)m->tex_h, 1);
		if (tex->pixels == NULL) {
			return;
		}
		v->pend_x0 = v->pend_y0 = 0;
		v->pend_x1 = m->tex_w;
		v->pend_y1 = m->tex_h;
	}
	for (y = v->pend_y0; y < v->pend_y1; y++) {
		pj_get_hseg((Raster*)src, tex->pixels + (size_t)y * (size_t)m->tex_w + v->pend_x0,
					(Coor)v->pend_x0, (Coor)y, (Ucoor)(v->pend_x1 - v->pend_x0));
	}
}

void op_view_frame_changed(OpView* v, OpModel* m, int frame_ix, const Cmap* cmap)
{
	OpTexture* tex;
	int i;

	v->active = frame_ix >= 0 && frame_ix < m->texture_count ? frame_ix : -1;
	if (m->texture_count > 0) {
		op_model_settle_texture_size(m);
	}
	if (!active_ok(v, m)) {
		v->active = -1;
		return;
	}
	tex = &m->textures[v->active];
	if (cmap != NULL) {
		for (i = 0; i < 256; i++) {
			if (i < cmap->num_colors) {
				tex->pal[i][0] = cmap->ctab[i].r;
				tex->pal[i][1] = cmap->ctab[i].g;
				tex->pal[i][2] = cmap->ctab[i].b;
			} else {
				tex->pal[i][0] = tex->pal[i][1] = tex->pal[i][2] = 0;
			}
			tex->rgb[i] = ((uint32_t)tex->pal[i][0] << 16) | ((uint32_t)tex->pal[i][1] << 8) |
						  (uint32_t)tex->pal[i][2];
		}
	}
	op_paint_rebuild_to_active(m, v->active);
	op_view_flush(v, m);
}

/*----------------------------------------------------------------------------
 * Rendering
 *--------------------------------------------------------------------------*/

static void fill_row(uint32_t* row, int n, uint32_t rgb)
{
	int x;

	for (x = 0; x < n; x++) {
		row[x] = rgb;
	}
}

static void fill_all(const AniModeDirect* out, uint32_t rgb)
{
	int y;

	for (y = 0; y < out->height; y++) {
		fill_row(out->pixels + (size_t)y * (size_t)out->pitch, out->width, rgb);
	}
}

/* Where the texture is drawn in the view, clipped to the view and to the
 * texture's own extent from src. */
typedef struct {
	int s;              /* scale */
	int src_x, src_y;   /* texel at (ox, oy) */
	int ox, oy;         /* view point of texel src */
	int x0, y0, x1, y1; /* the drawn rectangle, x1 and y1 exclusive */
} Place;

static bool place_texture(const OpModel* m, const AniModeDirect* out, const AniModeTexXform* tx,
						  Place* p)
{
	long ex, ey;

	if (tx->scale < 1 || tx->src_x < 0 || tx->src_y < 0 || tx->src_x >= m->tex_w ||
		tx->src_y >= m->tex_h) {
		return false;
	}
	p->s = tx->scale;
	p->src_x = tx->src_x;
	p->src_y = tx->src_y;
	p->ox = tx->box_x;
	p->oy = tx->box_y;
	p->x0 = tx->box_x > 0 ? tx->box_x : 0;
	p->y0 = tx->box_y > 0 ? tx->box_y : 0;
	p->x1 = tx->box_x + tx->box_w < out->width ? tx->box_x + tx->box_w : out->width;
	p->y1 = tx->box_y + tx->box_h < out->height ? tx->box_y + tx->box_h : out->height;
	/* the texture's right and bottom edges, from src */
	ex = (long)tx->box_x + (long)(m->tex_w - tx->src_x) * tx->scale;
	ey = (long)tx->box_y + (long)(m->tex_h - tx->src_y) * tx->scale;
	if (ex < p->x1) {
		p->x1 = (int)ex;
	}
	if (ey < p->y1) {
		p->y1 = (int)ey;
	}
	return p->x1 > p->x0 && p->y1 > p->y0;
}

static void render_texels(const OpView* v, const OpModel* m, const AniModeDirect* out,
						  const Place* p)
{
	const OpTexture* tex = &m->textures[v->active];
	int y, prev_ty = -1;

	for (y = 0; y < out->height; y++) {
		uint32_t* row = out->pixels + (size_t)y * (size_t)out->pitch;
		const uint8_t* trow;
		int ty, x, tcol;

		if (y < p->y0 || y >= p->y1) {
			fill_row(row, out->width, v->surround_rgb);
			continue;
		}
		ty = p->src_y + (y - p->oy) / p->s;
		if (ty == prev_ty) {
			memcpy(row, row - out->pitch, (size_t)out->width * sizeof(uint32_t));
			continue;
		}
		prev_ty = ty;
		fill_row(row, p->x0, v->surround_rgb);
		fill_row(row + p->x1, out->width - p->x1, v->surround_rgb);
		trow = tex->pixels + (size_t)ty * (size_t)m->tex_w;
		x = p->x0;
		tcol = p->src_x + (x - p->ox) / p->s;
		while (x < p->x1) {
			/* the rest of texel tcol's fat pixel */
			int end = p->ox + (tcol - p->src_x + 1) * p->s;
			uint32_t c = tex->rgb[trow[tcol]];

			if (end > p->x1) {
				end = p->x1;
			}
			for (; x < end; x++) {
				row[x] = c;
			}
			tcol++;
		}
	}
}

static void plot(const AniModeDirect* out, const Place* p, int x, int y, uint32_t rgb)
{
	if (x >= p->x0 && x < p->x1 && y >= p->y0 && y < p->y1) {
		out->pixels[(size_t)y * (size_t)out->pitch + x] = rgb;
	}
}

/* Clip the segment to the drawn rectangle (Liang-Barsky); false if none of
 * it is inside. */
static bool clip_segment(const Place* p, double* ax, double* ay, double* bx, double* by)
{
	double dx = *bx - *ax, dy = *by - *ay;
	double t0 = 0.0, t1 = 1.0;
	double pp[4], qq[4];
	int i;

	pp[0] = -dx;
	qq[0] = *ax - p->x0;
	pp[1] = dx;
	qq[1] = (p->x1 - 1) - *ax;
	pp[2] = -dy;
	qq[2] = *ay - p->y0;
	pp[3] = dy;
	qq[3] = (p->y1 - 1) - *ay;
	for (i = 0; i < 4; i++) {
		if (pp[i] == 0.0) {
			if (qq[i] < 0.0) {
				return false;
			}
		} else {
			double r = qq[i] / pp[i];

			if (pp[i] < 0.0) {
				if (r > t1) {
					return false;
				}
				if (r > t0) {
					t0 = r;
				}
			} else {
				if (r < t0) {
					return false;
				}
				if (r < t1) {
					t1 = r;
				}
			}
		}
	}
	*bx = *ax + t1 * dx;
	*by = *ay + t1 * dy;
	*ax = *ax + t0 * dx;
	*ay = *ay + t0 * dy;
	return true;
}

/* A line between pixel points a and b, clipped to the texture. */
static void line(const AniModeDirect* out, const Place* p, int ax, int ay, int bx, int by,
				 uint32_t rgb)
{
	double fax = ax, fay = ay, fbx = bx, fby = by;
	int x0, y0, x1, y1, dx, dy, sx, sy, err;

	if (!clip_segment(p, &fax, &fay, &fbx, &fby)) {
		return;
	}
	x0 = (int)floor(fax + 0.5);
	y0 = (int)floor(fay + 0.5);
	x1 = (int)floor(fbx + 0.5);
	y1 = (int)floor(fby + 0.5);
	dx = abs(x1 - x0);
	dy = -abs(y1 - y0);
	sx = x0 < x1 ? 1 : -1;
	sy = y0 < y1 ? 1 : -1;
	err = dx + dy;
	for (;;) {
		int e2;

		plot(out, p, x0, y0, rgb);
		if (x0 == x1 && y0 == y1) {
			break;
		}
		e2 = 2 * err;
		if (e2 >= dy) {
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y0 += sy;
		}
	}
}

/* Does triangle t's material use texture ix in any slot? */
static bool tri_uses(const OpModel* m, const OpTri* t, int ix)
{
	int s;

	if (t->t[0] == OP_NO_UV || t->material >= m->material_count) {
		return false;
	}
	for (s = 0; s < OP_SLOT_COUNT; s++) {
		if (m->materials[t->material].texture[s] == ix) {
			return true;
		}
	}
	return false;
}

/* The view pixel of texel-space point (x, y): a corner on the texture's
 * right or bottom edge lands on its last texel. */
static int view_x(const OpModel* m, const Place* p, double x)
{
	double v = p->ox + (x - p->src_x) * p->s;
	double lim = p->ox + (double)(m->tex_w - p->src_x) * p->s - 1.0;
	double low = p->ox - (double)p->src_x * p->s;

	if (v > lim) {
		v = lim;
	}
	if (v < low) {
		v = low;
	}
	return (int)floor(v);
}

static int view_y(const OpModel* m, const Place* p, double y)
{
	double v = p->oy + (y - p->src_y) * p->s;
	double lim = p->oy + (double)(m->tex_h - p->src_y) * p->s - 1.0;
	double low = p->oy - (double)p->src_y * p->s;

	if (v > lim) {
		v = lim;
	}
	if (v < low) {
		v = low;
	}
	return (int)floor(v);
}

/* The triangle's corners as view pixels.  A triangle outside UV 0..1 is
 * moved by whole textures so its centre is on the texture, as the island
 * map wraps it. */
static bool tri_corners(const OpModel* m, const Place* p, const OpTri* t, int* cx, int* cy)
{
	double x[3], y[3], ox, oy;
	int i;

	for (i = 0; i < 3; i++) {
		const OpUv* uv;

		if (t->t[i] >= m->uv_count) {
			return false;
		}
		uv = &m->uv[t->t[i]];
		x[i] = op_uv_x(uv->u, m->tex_w);
		y[i] = op_uv_y(uv->v, m->tex_h);
	}
	ox = floor((x[0] + x[1] + x[2]) / 3.0 / m->tex_w) * m->tex_w;
	oy = floor((y[0] + y[1] + y[2]) / 3.0 / m->tex_h) * m->tex_h;
	if (!(fabs(ox) < 1e12 && fabs(oy) < 1e12)) {
		return false;
	}
	for (i = 0; i < 3; i++) {
		cx[i] = view_x(m, p, x[i] - ox);
		cy[i] = view_y(m, p, y[i] - oy);
	}
	return true;
}

static void render_wires(const OpView* v, const OpModel* m, const AniModeDirect* out,
						 const Place* p)
{
	bool dots = p->s >= OP_DOT_MIN_SCALE;
	bool active = v->part_ix >= 0;
	uint32_t i;
	int pass;

	/* the wires, the active part's over them, then the dots over both */
	for (pass = 0; pass < 3; pass++) {
		if ((pass == 1 && !active) || (pass == 2 && !dots)) {
			continue;
		}
		for (i = 0; i < m->tri_count; i++) {
			const OpTri* t = &m->tris[i];
			int cx[3], cy[3], k;

			if (pass < 2 && active && op_tri_in_part(t, v->part_kind, v->part_ix) != (pass == 1)) {
				continue;
			}
			if (!tri_uses(m, t, v->active) || !tri_corners(m, p, t, cx, cy)) {
				continue;
			}
			for (k = 0; k < 3; k++) {
				if (pass < 2) {
					line(out, p, cx[k], cy[k], cx[(k + 1) % 3], cy[(k + 1) % 3],
						 pass == 1 ? v->active_wire_rgb : v->wire_rgb);
				} else {
					int dx, dy;

					for (dy = -1; dy <= 1; dy++) {
						for (dx = -1; dx <= 1; dx++) {
							plot(out, p, cx[k] + dx, cy[k] + dy, v->dot_rgb);
						}
					}
				}
			}
		}
	}
}

void op_view_scene_sphere(const OpView* v, const OpModel* m, OpSphere* s)
{
	OpVec3 zero = op_v3(0.0f, 0.0f, 0.0f);

	if (m->tri_count == 0 || !op_camera_box_sphere(m->bmin, m->bmax, v->up_y, s)) {
		op_camera_box_sphere(zero, zero, false, s);
	}
}

/* The 3D view: the model through the camera over the gradient, then the
 * wireframe unless clean. */
static void render_proxy(OpView* v, OpModel* m, const AniModeDirect* out, unsigned flags)
{
	OpRasterOpts o;
	OpSphere scene;
	float mvp[16];
	int x, y;

	op_view_raster_opts(v, m, &o);
	op_view_scene_sphere(v, m, &scene);
	op_camera_mvp(&v->camera, &scene, v->up_y, out->width, out->height, mvp);
	if (op_raster_render(v->raster, m, mvp, out, &o) >= Success) {
		if (v->wire && (flags & SMODE_RENDER_CLEAN) == 0) {
			OpWireOpts w;

			op_view_wire_opts(v, &w);
			op_raster_wire(v->raster, m, out, &w);
		}
		return;
	}
	for (y = 0; y < out->height; y++) {
		uint32_t c = op_raster_gradient(o.grad_top, o.grad_bottom, y, out->height);
		uint32_t* row = out->pixels + (size_t)y * out->pitch;

		for (x = 0; x < out->width; x++) {
			row[x] = c;
		}
	}
}

void op_view_render(OpView* v, OpModel* m, int kind, const AniModeDirect* out,
					const AniModeTexXform* tx, unsigned flags)
{
	Place p;

	if (out == NULL || out->pixels == NULL || out->width <= 0 || out->height <= 0 ||
		out->pitch < out->width) {
		return;
	}
	op_view_flush(v, m);
	if (kind == SMODE_VIEW_PROXY && v->raster != NULL) {
		render_proxy(v, m, out, flags);
		return;
	}
	if (kind != SMODE_VIEW_TEXTURE || tx == NULL || !active_ok(v, m) ||
		m->textures[v->active].pixels == NULL || !place_texture(m, out, tx, &p)) {
		fill_all(out, v->surround_rgb);
		return;
	}
	render_texels(v, m, out, &p);
	if (v->wire && (flags & SMODE_RENDER_CLEAN) == 0) {
		render_wires(v, m, out, &p);
	}
}

