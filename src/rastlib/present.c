/* present.c - converting the screen to 32-bit pixels; see present.h. */

#include <stddef.h>
#include <string.h>

#include "present.h"

#if defined(_MSC_VER) && !defined(__clang__) && \
	(!defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L)
#define ALIGN64 __declspec(align(64))
#else
#define ALIGN64 _Alignas(64)
#endif

#define OPAQUE 0xFF000000u

/* Picture palette at [0, 256), UI table at [256, 512): a pixel of class c
 * and index i is table[(c << 8) | i]. */
static ALIGN64 uint32_t table[PJ_PRESENT_TABLE_SIZE];
static unsigned long rebuilds;

/* The UI table as last set; ui_set false while it mirrors the palette. */
static uint32_t ui_rgb[256];
static int ui_set;
static void (*ui_refresh)(void);

static struct {
	Pj_present_layer_fn fn;
	void* data;
} layers[PJ_PRESENT_MAX_VIEW_LAYERS];

static int layer_count;

typedef struct {
	const uint8_t* image;
	int w, h;
	int x, y; /* screen position of the image's top left */
	int visible;
} Sprite;

static Sprite sprite;

/* Present scheduling: invalidated since the last present, the sprite then,
 * and the count of screen writes. */
static int stale = 1;
static Sprite shown_sprite;
static uint32_t shown_rings;
static unsigned long screen_writes;
static int writes_ignored;

/*--------------------------------------------------------------*/
/* Table.                                                       */
/*--------------------------------------------------------------*/

void pj_present_set_palette(int start, int count, const uint8_t* rgb)
{
	int i;

	if (start < 0 || count <= 0 || start + count > 256 || rgb == NULL) {
		return;
	}
	for (i = 0; i < count; i++, rgb += 3) {
		uint32_t c = OPAQUE | ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | rgb[2];

		table[start + i] = c;
		if (!ui_set) {
			table[256 + start + i] = c;
		}
	}
	rebuilds++;
	stale = 1;
	if (ui_refresh != NULL) {
		ui_refresh();
	}
}

void pj_present_set_ui_table(const uint32_t ui[256])
{
	int i;

	if (ui == NULL) {
		ui_set = 0;
		memcpy(&table[256], &table[0], 256 * sizeof(table[0]));
	} else {
		ui_set = 1;
		for (i = 0; i < 256; i++) {
			ui_rgb[i] = OPAQUE | (ui[i] & 0xFFFFFFu);
		}
		memcpy(&table[256], ui_rgb, sizeof(ui_rgb));
	}
	rebuilds++;
	stale = 1;
}

void pj_present_set_ui_refresh(void (*fn)(void))
{
	ui_refresh = fn;
}

const uint32_t* pj_present_table(void)
{
	return table;
}

unsigned long pj_present_table_rebuilds(void)
{
	return rebuilds;
}

/*--------------------------------------------------------------*/
/* View layers and cursor sprite.                               */
/*--------------------------------------------------------------*/

int pj_present_add_view_layer(Pj_present_layer_fn fn, void* data)
{
	if (fn == NULL || layer_count >= PJ_PRESENT_MAX_VIEW_LAYERS) {
		return -1;
	}
	layers[layer_count].fn = fn;
	layers[layer_count].data = data;
	layer_count++;
	stale = 1;
	return 0;
}

void pj_present_remove_view_layer(Pj_present_layer_fn fn, void* data)
{
	int i;

	for (i = 0; i < layer_count; i++) {
		if (layers[i].fn == fn && layers[i].data == data) {
			memmove(&layers[i], &layers[i + 1], (size_t)(layer_count - i - 1) * sizeof(layers[0]));
			layer_count--;
			stale = 1;
			return;
		}
	}
}

/*--------------------------------------------------------------*/
/* True-colour views.                                           */
/*--------------------------------------------------------------*/

/* A screen row of the table lookup, columns [x0, x1); cp may be NULL. */
static void lookup_span(uint32_t* op, const uint8_t* ip, const uint8_t* cp, int x0, int x1)
{
	const uint32_t* t = table;
	int x;

	if (cp == NULL) {
		for (x = x0; x < x1; x++) {
			op[x] = t[ip[x]];
		}
	} else {
		for (x = x0; x < x1; x++) {
			op[x] = t[((unsigned)(cp[x] & 1) << 8) | ip[x]];
		}
	}
}

static const uint8_t* view_visible(Pj_present_view* v, int vy)
{
	if (v->visible_row == NULL) {
		return NULL;
	}
	v->visible_row(v->visible_data, vy, v->row);
	return v->row;
}

#define ONES64 0x0101010101010101ull
/* Is some byte of v zero? */
#define HAS_ZERO_BYTE(v) ((((v) - ONES64) & ~(v) & (ONES64 << 7)) != 0)

static uint64_t load64(const uint8_t* p)
{
	uint64_t v;

	memcpy(&v, p, sizeof(v));
	return v;
}

/* The composite rule for one pixel; vis and cp may be NULL. */
#define VIEW_PIXEL(k)                                                                    \
	do {                                                                                 \
		if ((vis == NULL || vis[k]) && (cp == NULL || !(cp[k] & 1)) && ip[k] == rp[k]) { \
			op[k] = OPAQUE | dp[k];                                                      \
		}                                                                                \
	} while (0)

/* View v's row vy over screen columns [v->x + vx0, v->x + vx1), with the
 * table lookup done here too when lookup is set (each pixel is written
 * once) or already done when it is not. */
static void view_span(Pj_present_view* v, const Pj_present_frame* f, int vy, int vx0, int vx1,
					  int lookup)
{
	size_t sy = (size_t)(v->y + vy);
	const uint8_t* ip = f->index + sy * f->index_pitch + v->x;
	const uint8_t* cp = f->cls != NULL ? f->cls + sy * f->cls_pitch + v->x : NULL;
	const uint8_t* rp = v->ref + (size_t)vy * v->w;
	const uint32_t* dp = v->direct + (size_t)vy * v->w;
	uint32_t* op = f->out + sy * f->out_pitch + v->x;
	const uint8_t* vis = view_visible(v, vy);
	int vx, k;

	/* Eight pixels at a time: all of them the picture's (the window's,
	 * picture class, index equal to ref), or none of them. */
	for (vx = vx0; vx + 8 <= vx1; vx += 8) {
		uint64_t diff = load64(ip + vx) ^ load64(rp + vx);
		uint64_t ui = cp != NULL ? load64(cp + vx) & ONES64 : 0;
		uint64_t on = vis != NULL ? load64(vis + vx) : ONES64;

		if (diff == 0 && ui == 0 && on == ONES64) {
			uint32_t* o = op + vx;
			const uint32_t* d = dp + vx;

			o[0] = OPAQUE | d[0];
			o[1] = OPAQUE | d[1];
			o[2] = OPAQUE | d[2];
			o[3] = OPAQUE | d[3];
			o[4] = OPAQUE | d[4];
			o[5] = OPAQUE | d[5];
			o[6] = OPAQUE | d[6];
			o[7] = OPAQUE | d[7];
			continue;
		}
		if (lookup) {
			lookup_span(op, ip, cp, vx, vx + 8);
		}
		if (ui == ONES64 || on == 0 || !HAS_ZERO_BYTE(diff)) {
			continue; /* all UI, all another window's, or all painted */
		}
		for (k = vx; k < vx + 8; k++) {
			VIEW_PIXEL(k);
		}
	}
	if (lookup) {
		lookup_span(op, ip, cp, vx, vx1);
	}
	for (; vx < vx1; vx++) {
		VIEW_PIXEL(vx);
	}
}

/* The rows [*y0, *y1) and columns [*x0, *x1) of v on the frame, in view
 * coordinates; false if none. */
static int view_clip(const Pj_present_view* v, int w, int h, int* x0, int* x1, int* y0, int* y1)
{
	if (v == NULL || v->direct == NULL || v->ref == NULL) {
		return 0;
	}
	*x0 = v->x < 0 ? -v->x : 0;
	*x1 = v->x + v->w > w ? w - v->x : v->w;
	*y0 = v->y < 0 ? -v->y : 0;
	*y1 = v->y + v->h > h ? h - v->y : v->h;
	return *x0 < *x1 && *y0 < *y1;
}

uint32_t pj_present_ring_contrast(uint32_t under)
{
	uint32_t luma = ((under >> 16) & 0xFFu) * 299u + ((under >> 8) & 0xFFu) * 587u +
					(under & 0xFFu) * 114u;

	return luma >= 128u * 1000u ? 0x000000u : 0xFFFFFFu;
}

/* The ring of v, over the picture only. */
static void view_ring(Pj_present_view* v, const Pj_present_frame* f, int x0, int x1, int y0, int y1)
{
	const uint8_t* vis = NULL;
	int i, vis_y = -1;

	for (i = 0; i < v->ring_count; i++) {
		const Pj_present_ring_px* r = &v->ring[i];
		size_t sx, sy;

		if (r->x < x0 || r->x >= x1 || r->y < y0 || r->y >= y1) {
			continue;
		}
		sx = (size_t)(v->x + r->x);
		sy = (size_t)(v->y + r->y);
		/* a ring comes row by row: one visibility row per row */
		if (r->y != vis_y) {
			vis = view_visible(v, r->y);
			vis_y = r->y;
		}
		if ((vis == NULL || vis[r->x]) &&
			(f->cls == NULL || !(f->cls[sy * f->cls_pitch + sx] & 1)) &&
			f->index[sy * f->index_pitch + sx] == v->ref[(size_t)r->y * v->w + r->x]) {
			uint32_t rgb = r->rgb;

			if (rgb & PJ_PRESENT_RING_CONTRAST) {
				rgb = pj_present_ring_contrast(v->direct[(size_t)r->y * v->w + r->x]);
			}
			f->out[sy * f->out_pitch + sx] = OPAQUE | (rgb & 0xFFFFFFu);
		}
	}
}

void pj_present_view_layer(const Pj_present_frame* f, void* data)
{
	Pj_present_view* v = data;
	int x0, x1, y0, y1, vy;

	if (!view_clip(v, f->w, f->h, &x0, &x1, &y0, &y1)) {
		return;
	}
	for (vy = y0; vy < y1; vy++) {
		view_span(v, f, vy, x0, x1, 0);
	}
	view_ring(v, f, x0, x1, y0, y1);
}

int pj_present_add_view(Pj_present_view* view)
{
	return view == NULL ? -1 : pj_present_add_view_layer(pj_present_view_layer, view);
}

void pj_present_remove_view(Pj_present_view* view)
{
	pj_present_remove_view_layer(pj_present_view_layer, view);
}

/* The picture palette index closest to XRGB rgb: squared distance, lowest
 * index on a tie. */
static uint8_t closest_index(uint32_t rgb)
{
	long r = (long)((rgb >> 16) & 0xFF), g = (long)((rgb >> 8) & 0xFF), b = (long)(rgb & 0xFF);
	long best = -1;
	int i, besti = 0;

	for (i = 0; i < 256; i++) {
		long dr = (long)((table[i] >> 16) & 0xFF) - r;
		long dg = (long)((table[i] >> 8) & 0xFF) - g;
		long db = (long)(table[i] & 0xFF) - b;
		long d = dr * dr + dg * dg + db * db;

		if (best < 0 || d < best) {
			best = d;
			besti = i;
		}
	}
	return (uint8_t)besti;
}

void pj_present_flatten_views(uint8_t* buf, const uint8_t* cls, int x, int y, int width)
{
	/* one-entry cache: a picture is mostly runs of one colour */
	uint32_t last_rgb = 0;
	uint8_t last_ix = 0;
	int have_last = 0;
	int i, j;

	for (i = 0; i < layer_count; i++) {
		Pj_present_view* v = layers[i].data;
		const uint8_t* vis;
		const uint8_t* rp;
		const uint32_t* dp;
		int vx0, vx1, vy = y - (v != NULL ? v->y : 0);

		if (layers[i].fn != pj_present_view_layer || v == NULL || v->direct == NULL ||
			v->ref == NULL || vy < 0 || vy >= v->h) {
			continue;
		}
		vx0 = x - v->x < 0 ? 0 : x - v->x;
		vx1 = x + width - v->x > v->w ? v->w : x + width - v->x;
		if (vx0 >= vx1) {
			continue;
		}
		vis = view_visible(v, vy);
		rp = v->ref + (size_t)vy * v->w;
		dp = v->direct + (size_t)vy * v->w;
		for (j = vx0; j < vx1; j++) {
			int bi = v->x + j - x;
			uint32_t rgb = dp[j] & 0xFFFFFFu;

			if ((vis != NULL && !vis[j]) || (cls != NULL && (cls[bi] & 1)) || buf[bi] != rp[j]) {
				continue;
			}
			if ((table[buf[bi]] & 0xFFFFFFu) == rgb) {
				continue; /* already that colour */
			}
			if (!have_last || rgb != last_rgb) {
				last_rgb = rgb;
				last_ix = closest_index(rgb);
				have_last = 1;
			}
			buf[bi] = last_ix;
		}
	}
}

void pj_present_set_cursor_sprite(const uint8_t* image, int w, int h, int hot_x, int hot_y, int x,
								  int y, int visible)
{
	sprite.image = image;
	sprite.w = w;
	sprite.h = h;
	sprite.x = x - hot_x;
	sprite.y = y - hot_y;
	sprite.visible = visible && image != NULL && w > 0 && h > 0;
}

int pj_present_cursor_sprite_visible(void)
{
	return sprite.visible;
}

int pj_present_cursor_sprite_at(int* x, int* y)
{
	if (!sprite.visible) {
		return 0;
	}
	*x = sprite.x;
	*y = sprite.y;
	return 1;
}

/*--------------------------------------------------------------*/
/* Present scheduling.                                          */
/*--------------------------------------------------------------*/

void pj_present_invalidate(void)
{
	stale = 1;
}

void pj_present_screen_written(void)
{
	if (writes_ignored > 0) {
		return;
	}
	stale = 1;
	screen_writes++;
}

void pj_present_ignore_writes(int on)
{
	writes_ignored += on ? 1 : -1;
}

unsigned long pj_present_screen_writes(void)
{
	return screen_writes;
}

static int same_sprite(const Sprite* a, const Sprite* b)
{
	if (a->visible != b->visible) {
		return 0;
	}
	return !a->visible ||
		   (a->image == b->image && a->w == b->w && a->h == b->h && a->x == b->x && a->y == b->y);
}

/* The views' rings, hashed (FNV-1a): a ring cleared and taken again at
 * the same place is the same ring. */
static uint32_t rings_hash(void)
{
	uint32_t h = 2166136261u;
	int i, j;

	for (i = 0; i < layer_count; i++) {
		const Pj_present_view* v = layers[i].data;

		if (layers[i].fn != pj_present_view_layer || v == NULL || v->ring == NULL) {
			continue;
		}
		h = (h ^ (uint32_t)i) * 16777619u;
		for (j = 0; j < v->ring_count; j++) {
			h = (h ^ (uint32_t)v->ring[j].x) * 16777619u;
			h = (h ^ (uint32_t)v->ring[j].y) * 16777619u;
			h = (h ^ v->ring[j].rgb) * 16777619u;
		}
	}
	return h;
}

int pj_present_pending(void)
{
	if (ui_refresh != NULL) {
		ui_refresh();
	}
	return stale || !same_sprite(&sprite, &shown_sprite) || rings_hash() != shown_rings;
}

void pj_present_shown(void)
{
	stale = 0;
	shown_sprite = sprite;
	shown_rings = rings_hash();
}

static void draw_sprite(uint32_t* out, int out_pitch, int w, int h)
{
	const uint32_t* ui = &table[256];
	int x0 = sprite.x < 0 ? -sprite.x : 0;
	int y0 = sprite.y < 0 ? -sprite.y : 0;
	int x1 = sprite.x + sprite.w > w ? w - sprite.x : sprite.w;
	int y1 = sprite.y + sprite.h > h ? h - sprite.y : sprite.h;
	int sx, sy;

	for (sy = y0; sy < y1; sy++) {
		const uint8_t* ip = sprite.image + (size_t)sy * sprite.w;
		uint32_t* op = out + (size_t)(sprite.y + sy) * out_pitch + sprite.x;

		for (sx = x0; sx < x1; sx++) {
			if (ip[sx] != 0) {
				op[sx] = ui[ip[sx]];
			}
		}
	}
}

/*--------------------------------------------------------------*/
/* Compose.                                                     */
/*--------------------------------------------------------------*/

/* The views compose can draw in its own pass, writing each of their pixels
 * once: the leading view layers (no other layer is under them), if no two
 * of them overlap.  Fills fused with them, returns how many. */
static int fused_views(Pj_present_view** fused)
{
	int n = 0, i, j;

	while (n < layer_count && layers[n].fn == pj_present_view_layer && layers[n].data != NULL) {
		fused[n] = layers[n].data;
		n++;
	}
	for (i = 0; i < n; i++) {
		for (j = i + 1; j < n; j++) {
			const Pj_present_view* a = fused[i];
			const Pj_present_view* b = fused[j];

			if (a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h &&
				b->y < a->y + a->h) {
				return 0;
			}
		}
	}
	return n;
}

void pj_present_compose(uint32_t* out, int out_pitch, int w, int h, const uint8_t* index,
						int index_pitch, const uint8_t* cls, int cls_pitch)
{
	Pj_present_view* fused[PJ_PRESENT_MAX_VIEW_LAYERS];
	int vx0[PJ_PRESENT_MAX_VIEW_LAYERS], vx1[PJ_PRESENT_MAX_VIEW_LAYERS];
	int vy0[PJ_PRESENT_MAX_VIEW_LAYERS], vy1[PJ_PRESENT_MAX_VIEW_LAYERS];
	int order[PJ_PRESENT_MAX_VIEW_LAYERS];
	Pj_present_frame f;
	int nfused, nclip, y, i, j;

	if (ui_refresh != NULL) {
		ui_refresh();
	}
	f.out = out;
	f.out_pitch = out_pitch;
	f.w = w;
	f.h = h;
	f.index = index;
	f.index_pitch = index_pitch;
	f.cls = cls;
	f.cls_pitch = cls_pitch;
	f.table = table;

	/* the fused views on the frame, left to right */
	nfused = fused_views(fused);
	nclip = 0;
	for (i = 0; i < nfused; i++) {
		if (view_clip(fused[i], w, h, &vx0[i], &vx1[i], &vy0[i], &vy1[i])) {
			for (j = nclip; j > 0 && fused[order[j - 1]]->x > fused[i]->x; j--) {
				order[j] = order[j - 1];
			}
			order[j] = i;
			nclip++;
		}
	}

	for (y = 0; y < h; y++) {
		const uint8_t* ip = index + (size_t)y * index_pitch;
		const uint8_t* cp = cls != NULL ? cls + (size_t)y * cls_pitch : NULL;
		uint32_t* op = out + (size_t)y * out_pitch;
		int x = 0;

		for (j = 0; j < nclip; j++) {
			Pj_present_view* v;

			i = order[j];
			v = fused[i];
			if (y < v->y + vy0[i] || y >= v->y + vy1[i]) {
				continue;
			}
			lookup_span(op, ip, cp, x, v->x + vx0[i]);
			view_span(v, &f, y - v->y, vx0[i], vx1[i], 1);
			x = v->x + vx1[i];
		}
		lookup_span(op, ip, cp, x, w);
	}
	for (j = 0; j < nclip; j++) {
		i = order[j];
		view_ring(fused[i], &f, vx0[i], vx1[i], vy0[i], vy1[i]);
	}

	for (i = nfused; i < layer_count; i++) {
		layers[i].fn(&f, layers[i].data);
	}

	if (sprite.visible) {
		draw_sprite(out, out_pitch, w, h);
	}
}
