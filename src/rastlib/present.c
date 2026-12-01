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

static struct {
	const uint8_t* image;
	int w, h;
	int x, y; /* screen position of the image's top left */
	int visible;
} sprite;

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
	return 0;
}

void pj_present_remove_view_layer(Pj_present_layer_fn fn, void* data)
{
	int i;

	for (i = 0; i < layer_count; i++) {
		if (layers[i].fn == fn && layers[i].data == data) {
			memmove(&layers[i], &layers[i + 1], (size_t)(layer_count - i - 1) * sizeof(layers[0]));
			layer_count--;
			return;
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

void pj_present_compose(uint32_t* out, int out_pitch, int w, int h, const uint8_t* index,
						int index_pitch, const uint8_t* cls, int cls_pitch)
{
	const uint32_t* t = table;
	int x, y, i;

	if (ui_refresh != NULL) {
		ui_refresh();
	}
	if (cls == NULL) {
		for (y = 0; y < h; y++) {
			const uint8_t* ip = index + (size_t)y * index_pitch;
			uint32_t* op = out + (size_t)y * out_pitch;

			for (x = 0; x < w; x++) {
				op[x] = t[ip[x]];
			}
		}
	} else {
		for (y = 0; y < h; y++) {
			const uint8_t* ip = index + (size_t)y * index_pitch;
			const uint8_t* cp = cls + (size_t)y * cls_pitch;
			uint32_t* op = out + (size_t)y * out_pitch;

			for (x = 0; x < w; x++) {
				op[x] = t[((unsigned)(cp[x] & 1) << 8) | ip[x]];
			}
		}
	}

	if (layer_count > 0) {
		Pj_present_frame f;

		f.out = out;
		f.out_pitch = out_pitch;
		f.w = w;
		f.h = h;
		f.index = index;
		f.index_pitch = index_pitch;
		f.cls = cls;
		f.cls_pitch = cls_pitch;
		f.table = table;
		for (i = 0; i < layer_count; i++) {
			layers[i].fn(&f, layers[i].data);
		}
	}

	if (sprite.visible) {
		draw_sprite(out, out_pitch, w, h);
	}
}
