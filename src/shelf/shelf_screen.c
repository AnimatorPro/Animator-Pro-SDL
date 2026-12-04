/* shelf_screen.c - the Media Shelf screen.  See shelf_screen.h.
 *
 * Everything is placed in 320x200 coordinates and scaled by one uniform
 * whole-screen scale (the largest that fits, centred), so the layout fills
 * any screen the way the mockup fills 320x200.  Buttons hold the 320x200
 * rectangles in orig_rect and the scaled ones in their RECT fields; the
 * menu is a full-screen panel menu run by do_reqloop.  The menu window is a
 * UI-class window, so everything drawn here is UI pixels and shows through
 * the UI table, which holds the shelf's colours while it is open.
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "jimk.h"
#include "errcodes.h"
#include "input.h"
#include "jfile.h"
#include "menus.h"
#include "rastcurs.h"
#include "rastext.h"
#include "shelf.h"
#include "shelf_screen.h"
#include "shelf_store.h"
#include "shelf_thumb.h"
#include "tagrast.h"
#include "wndo.h"
#include "zoom.h"

/* The 320x200 layout. */
#define TOP_H 14       /* top bar: y 0-13 */
#define GRID_Y 14      /* grid: y 14-151 */
#define GRID_H 138
#define STRIP_Y 152    /* bottom strip: y 152-199 */
#define COLS 5
#define ROWS 3
#define TILE_X0 2
#define TILE_Y0 16
#define TILE_DX 62
#define TILE_DY 45
#define TILE_W 58
#define TILE_H 37
#define LABEL_DY 38    /* label line, below the tile's top; it ends where the next row starts */
#define SCROLL_X 312
#define SCROLL_W 8
#define CHAR_W 6       /* the 6x6 font's advance at 320x200 */
#define TEXT_H 7       /* a line of text: 6 pixels and a descender */
#define STRIP_TEXT_X 73
#define STRIP_TEXT_W 245

#define FOLDERS_X 76   /* the path buttons start here ... */
#define FIND_X 224     /* ... and end before FIND */

#define HISTORY_MAX 32 /* folders Back remembers */

/* The PLACES pull-down: under PLACES, rows of PLACE_ROW_H, separators of
 * PLACE_SEP_H, text indented PLACE_TEXT_X from its left edge. */
#define PLACES_X 30
#define PLACES_MIN_W 117
#define PLACES_MAX_W 288
#define PLACE_ROW_H 9
#define PLACE_SEP_H 4
#define PLACE_PAD_TOP 2
#define PLACE_PAD_BOTTOM 3
#define PLACE_TEXT_X 5
#define PLACES_MAX 24 /* rows and separators: 200 pixels hold no more */

enum shelf_button {
	B_BACK,
	B_UP,
	B_PLACES,
	B_PARENT,
	B_CURRENT,
	B_FIND,
	B_SORT,
	B_GRID,
	B_SCROLL_UP,
	B_SCROLL_DOWN,
	B_SCROLL_BAR,
	B_PREVIEW,
	B_DETAILS,
	B_SCRUB,
	B_PLAY,
	B_AS_CEL,
	B_MORE,
	B_CANCEL,
	B_LOAD,
	B_COUNT
};

typedef struct shelf_screen {
	Shelf shelf;
	Shelf_kind kind;
	Errcode list_err;
	int top_row;  /* first row shown */
	int selected; /* entry index, -1 for none */
	char parent_label[SHELF_NAME_SIZE];
	char current_label[SHELF_NAME_SIZE];
	char* chosen;
	size_t chosen_size;
	/* the last click on a tile, for double-clicks */
	int last_click_ix;
	long last_click_time;
	/* the scale: 320x200 to the screen */
	int num, den, ox, oy;
	Button buttons[B_COUNT];
	bool in_recent; /* showing the recent files, not a folder */
	/* where Back goes: newest last, "" for the recent files */
	int history_count;
	char history[HISTORY_MAX][PATH_SIZE];
	Shelf_store store; /* recents and pins, read when PLACES opens */
} Shelf_screen;

typedef enum place_kind {
	PLACE_RECENT,
	PLACE_FOLDER, /* a user folder, a path line or a pin */
	PLACE_SEPARATOR,
	PLACE_HEADING,
	PLACE_PIN_TOGGLE,
} Place_kind;

typedef struct place {
	Place_kind kind;
	int depth;    /* indent, in characters */
	bool current; /* the folder shown: drawn red */
	char label[SHELF_NAME_SIZE + 2];
	char path[PATH_SIZE];
	int y, h; /* 320x200 */
} Place;

typedef struct places {
	int x, y, w, h; /* the pull-down, 320x200 */
	int count;
	Place item[PLACES_MAX];
} Places;

static Shelf_screen* ss; /* the open shelf */
static int64_t clock_override;

/*--------------------------------------------------------------*/
/* Text rules.                                                  */
/*--------------------------------------------------------------*/

void shelf_screen_set_clock(int64_t now)
{
	clock_override = now;
}

static int64_t shelf_now(void)
{
	return clock_override != 0 ? clock_override : (int64_t)time(NULL);
}

void shelf_format_size(char* dst, size_t dst_size, int64_t size)
{
	static const char* units[] = {"KB", "MB", "GB", "TB"};
	int64_t div = 1024;
	int u = 0;

	if (size < 1024) {
		snprintf(dst, dst_size, "%dB", (int)(size < 0 ? 0 : size));
		return;
	}
	if (size < 1024 * 1024) {
		snprintf(dst, dst_size, "%dKB", (int)((size + 512) / 1024));
		return;
	}
	div = 1024 * 1024;
	u = 1;
	while (u < 3 && size >= div * 1024) {
		div *= 1024;
		u++;
	}
	{
		int64_t tenths = (size * 10 + div / 2) / div;

		snprintf(dst, dst_size, "%d.%d%s", (int)(tenths / 10), (int)(tenths % 10), units[u]);
	}
}

static bool local_time(int64_t t, struct tm* out)
{
	time_t tt = (time_t)t;
#ifdef _MSC_VER
	return localtime_s(out, &tt) == 0;
#else
	return localtime_r(&tt, out) != NULL;
#endif
}

void shelf_format_time(char* dst, size_t dst_size, int64_t mtime, int64_t now)
{
	static const char* months[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
								   "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
	struct tm m, n, y;

	dst[0] = '\0';
	if (mtime == 0 || !local_time(mtime, &m) || !local_time(now, &n) ||
		!local_time(now - 24 * 60 * 60, &y)) {
		return;
	}
	if (m.tm_year == n.tm_year && m.tm_yday == n.tm_yday) {
		snprintf(dst, dst_size, "TODAY %02d:%02d", m.tm_hour, m.tm_min);
	} else if (m.tm_year == y.tm_year && m.tm_yday == y.tm_yday) {
		snprintf(dst, dst_size, "YESTERDAY %02d:%02d", m.tm_hour, m.tm_min);
	} else {
		snprintf(dst, dst_size, "%d %s %d", m.tm_mday, months[m.tm_mon % 12], m.tm_year + 1900);
	}
}

void shelf_detail_lines(const Shelf_entry* e, int64_t now, char* line1, char* line2,
						size_t size)
{
	char when[32], bytes[32];
	size_t n;

	shelf_format_time(when, sizeof(when), e->mtime, now);
	if (e->is_folder) {
		snprintf(line1, size, "FOLDER");
		snprintf(line2, size, when[0] != '\0' ? "MODIFIED %s" : "%s", when);
		return;
	}
	if (e->unreadable) {
		snprintf(line1, size, "CAN'T READ");
	} else {
		n = (size_t)snprintf(line1, size, "%d %s  %dX%d", e->frames,
							 e->frames == 1 ? "FRAME" : "FRAMES", e->width, e->height);
		if (e->speed_ms > 0 && n < size) {
			snprintf(line1 + n, size - n, "  %dMS", e->speed_ms);
		}
	}
	shelf_format_size(bytes, sizeof(bytes), e->size);
	if (when[0] != '\0') {
		snprintf(line2, size, "%s  MODIFIED %s", bytes, when);
	} else {
		snprintf(line2, size, "%s", bytes);
	}
}

/* At most max_chars UTF-8 characters of src into dst; longer, the first
 * max_chars - 2 then "..".  dst may be src. */
static void cut_label(char* dst, size_t dst_size, const char* src, int max_chars)
{
	size_t i = 0, keep = 0, out;
	int chars = 0;

	while (src[i] != '\0') {
		size_t len = 1;
		unsigned char c = (unsigned char)src[i];

		if (c >= 0xF0) {
			len = 4;
		} else if (c >= 0xE0) {
			len = 3;
		} else if (c >= 0xC0) {
			len = 2;
		}
		while (len > 1 && src[i + len - 1] == '\0') {
			len--;
		}
		if (chars == max_chars - 2) {
			keep = i;
		}
		i += len;
		chars++;
	}
	if (chars <= max_chars) {
		out = i < dst_size - 1 ? i : dst_size - 1;
		memmove(dst, src, out);
		dst[out] = '\0';
		return;
	}
	out = keep < dst_size - 3 ? keep : dst_size - 3;
	memmove(dst, src, out);
	strcpy(dst + out, "..");
}

/*--------------------------------------------------------------*/
/* Colours.                                                     */
/*--------------------------------------------------------------*/

void shelf_ui_base(uint32_t out[256])
{
	int r, g, b, i = 0;

	memset(out, 0, 256 * sizeof(out[0]));
	for (r = 0; r < 6; r++) {
		for (g = 0; g < 6; g++) {
			for (b = 0; b < 6; b++) {
				out[i++] = ((uint32_t)(RGB_MAX * r / 6) << 16) |
						   ((uint32_t)(RGB_MAX * g / 6) << 8) | (uint32_t)(RGB_MAX * b / 6);
			}
		}
	}
	out[SHELF_C_TILE] = 0x2A2A2Au;
	out[SHELF_C_FOLDER] = 0x9C9C9Cu;
	out[SHELF_C_FOLDER_LINE] = 0xD6D6D6u;
	out[SHELF_C_CHECK_DARK] = 0x1A1A1Au;
	out[SHELF_C_CHECK_LIGHT] = 0x3C3C3Cu;
}

/*--------------------------------------------------------------*/
/* Scaled drawing.                                              */
/*--------------------------------------------------------------*/

static int scx(int x)
{
	return ss->ox + x * ss->num / ss->den;
}

static int scy(int y)
{
	return ss->oy + y * ss->num / ss->den;
}

/* A 320x200 rectangle on the screen; edges scale, so neighbours meet. */
static void scale_box(int x, int y, int w, int h, Rectangle* out)
{
	out->x = (SHORT)scx(x);
	out->y = (SHORT)scy(y);
	out->width = (SHORT)(scx(x + w) - out->x);
	out->height = (SHORT)(scy(y + h) - out->y);
}

static Pixel mc(Raster* r, int which)
{
	return ((Menuwndo*)r)->w.W_screen->mc_colors[which];
}

static void fill(Raster* r, int x, int y, int w, int h, Pixel c)
{
	Rectangle b;

	scale_box(x, y, w, h, &b);
	pj_set_rect(r, c, b.x, b.y, b.width, b.height);
}

/* A one-pixel frame round a 320x200 rectangle, one pixel thick at any
 * scale, as menu frames are. */
static void frame(Raster* r, int x, int y, int w, int h, Pixel c)
{
	Rectangle b;

	scale_box(x, y, w, h, &b);
	draw_quad(r, c, b.x, b.y, b.width, b.height);
}

/* A selection outline: the 320x200 rectangle and the one just outside it,
 * and every screen pixel between them at larger scales. */
static void thick_frame(Raster* r, int x, int y, int w, int h, Pixel c)
{
	Rectangle in, out;
	int i, t;

	scale_box(x, y, w, h, &in);
	scale_box(x - 1, y - 1, w + 2, h + 2, &out);
	t = in.x - out.x + 1;
	for (i = 0; i < t; i++) {
		draw_quad(r, c, out.x + i, out.y + i, out.width - 2 * i, out.height - 2 * i);
	}
}

/* The menu fonts are 8-bit with no UTF-8: UTF-8 text becomes one
 * character per character, accented Latin letters as their base letter and
 * anything else as '?'.  dst has room for strlen(src) + 1. */
void shelf_display_text(char* dst, size_t dst_size, const char* src)
{
	/* U+00C0 to U+00FF */
	static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"
								 "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
	const unsigned char* s = (const unsigned char*)src;
	size_t n = 0;

	while (*s != '\0' && n + 1 < dst_size) {
		unsigned int c = *s++;

		if (c >= 0x80) {
			unsigned int code = 0;
			int more = 0;

			if (c >= 0xF0) {
				code = c & 0x07;
				more = 3;
			} else if (c >= 0xE0) {
				code = c & 0x0F;
				more = 2;
			} else if (c >= 0xC0) {
				code = c & 0x1F;
				more = 1;
			}
			while (more > 0 && (*s & 0xC0) == 0x80) {
				code = (code << 6) | (*s++ & 0x3F);
				more--;
			}
			c = (code >= 0xC0 && code <= 0xFF) ? (unsigned char)latin1[code - 0xC0] : '?';
		}
		dst[n++] = (char)c;
	}
	dst[n] = '\0';
}

/* Text in the screen font, left aligned in the 320x200 box x,y,w (one
 * line high), clipped to the box so it never draws past it. */
static void text_in(Raster* r, Vfont* f, const char* s, int x, int y, int w, Pixel c)
{
	Rectangle b;
	Clipbox cb;
	char shown[SHELF_NAME_SIZE];

	shelf_display_text(shown, sizeof(shown), s);
	scale_box(x, y, w, TEXT_H, &b);
	pj_clipbox_make(&cb, r, b.x, b.y, b.width, b.height);
	gftext(&cb, f, shown, 0, font_ycent_oset(f, b.height), c, TM_MASK1, 0);
}

/*--------------------------------------------------------------*/
/* Buttons.                                                     */
/*--------------------------------------------------------------*/

static Raster* broot(Button* b)
{
	return (Raster*)b->root;
}

static Vfont* bfont(Button* b)
{
	return b->root->font;
}

static void see_top_slash(Raster* r, Vfont* f)
{
	Button* p = &ss->buttons[B_PARENT];

	if (p->datme == NULL) {
		return;
	}
	text_in(r, f, "/", p->orig_rect.x + p->orig_rect.width + 1, 4, CHAR_W, mc(r, MC_GREY));
}

static void see_bg(Menuwndo* mw)
{
	Raster* r = (Raster*)mw;
	Pixel black = mc(r, MC_BLACK), dark = mc(r, MC_GREY), bar = mc(r, MC_WHITE);

	pj_set_rect(r, black, 0, 0, mw->w.width, mw->w.height);
	fill(r, 0, 0, 320, TOP_H, bar);
	fill(r, 0, TOP_H - 1, 320, 1, dark);
	fill(r, 0, STRIP_Y, 320, 200 - STRIP_Y, bar);
	fill(r, 0, STRIP_Y, 320, 1, dark);
	see_top_slash(r, mw->font);
}

static Pixel tile_text_colour(Raster* r, bool selected)
{
	return mc(r, selected ? MC_RED : MC_BRIGHT);
}

static void draw_folder_icon(Raster* r, int x, int y, int w, int h)
{
	fill(r, x + w / 2 - 12, y + h / 2 - 9, 10, 3, SHELF_C_FOLDER);
	fill(r, x + w / 2 - 12, y + h / 2 - 7, 24, 16, SHELF_C_FOLDER);
	fill(r, x + w / 2 - 11, y + h / 2 - 4, 22, 1, SHELF_C_FOLDER_LINE);
}

/* Lines of text centred in the screen rectangle b. */
static void text_centred(Raster* r, Vfont* f, const char* const* lines, int n, const Rectangle* b,
						 Pixel c)
{
	Clipbox cb;
	int i, line_h = tallest_char(f) + 1, y;

	pj_clipbox_make(&cb, r, b->x, b->y, b->width, b->height);
	y = (b->height - n * line_h) / 2;
	for (i = 0; i < n; i++) {
		gftext(&cb, f, (char*)lines[i], font_xcent_oset(f, (char*)lines[i], b->width), y, c,
			   TM_MASK1, 0);
		y += line_h;
	}
}

/* The first frame of entry e, shrunk to fit the 320x200 box x,y,w,h at the
 * screen's scale and centred in it, as UI pixels; "CAN'T READ!" in red when
 * the file cannot be read. */
static void draw_thumb(Raster* r, Vfont* f, const Shelf_entry* e, int x, int y, int w, int h)
{
	static const char* const cant_read[] = {"CAN'T", "READ!"};
	Rectangle b;
	const Rcel* stamp = NULL;
	int check;

	scale_box(x, y, w, h, &b);
	if (!e->unreadable) {
		check = 4 * ss->num / ss->den;
		stamp = shelf_thumb_get(e->path, e->mtime, b.width, b.height, e->kind == SHELF_KIND_CEL,
								check, NULL);
	}
	if (stamp == NULL) {
		text_centred(r, f, cant_read, 2, &b, mc(r, MC_RED));
		return;
	}
	pj_class_push(PJ_CLASS_UI);
	pj_blitrect((Raster*)stamp, 0, 0, r, b.x + (b.width - stamp->width) / 2,
				b.y + (b.height - stamp->height) / 2, stamp->width, stamp->height);
	pj_class_pop();
}

static void draw_tile(Raster* r, Vfont* f, int slot, int ix)
{
	const Shelf_entry* e = &ss->shelf.entries[ix];
	int x = TILE_X0 + (slot % COLS) * TILE_DX;
	int y = TILE_Y0 + (slot / COLS) * TILE_DY;
	bool selected = ix == ss->selected;
	char label[SHELF_LABEL_SIZE];
	Pixel red = mc(r, MC_RED);

	fill(r, x + 1, y + 1, TILE_W - 2, TILE_H - 2, SHELF_C_TILE);
	if (e->is_folder) {
		draw_folder_icon(r, x + 1, y + 1, TILE_W - 2, TILE_H - 2);
	} else {
		draw_thumb(r, f, e, x + 1, y + 1, TILE_W - 2, TILE_H - 2);
	}
	if (selected) {
		thick_frame(r, x, y, TILE_W, TILE_H, red);
	} else {
		frame(r, x, y, TILE_W, TILE_H, mc(r, MC_GREY));
	}
	shelf_tile_label(label, e->name, e->is_folder);
	text_in(r, f, label, x + 1, y + LABEL_DY, TILE_W, tile_text_colour(r, selected));
}

static void see_grid(Button* b)
{
	Raster* r = broot(b);
	Vfont* f = bfont(b);
	int i, ix;

	a_block(b, mc(r, MC_BLACK));
	if (ss->list_err < Success) {
		text_in(r, f, "CAN'T READ THIS FOLDER.", 8, 60, 296, mc(r, MC_RED));
		text_in(r, f, ss->shelf.folder, 8, 70, 296, mc(r, MC_GREY));
		return;
	}
	if (ss->shelf.count == 0) {
		text_in(r, f, "NO FLICS OR CELS HERE.", 8, 60, 296, mc(r, MC_GREY));
		return;
	}
	for (i = 0; i < COLS * ROWS; i++) {
		ix = ss->top_row * COLS + i;
		if (ix >= ss->shelf.count) {
			break;
		}
		draw_tile(r, f, i, ix);
	}
}

static int total_rows(void)
{
	return (ss->shelf.count + COLS - 1) / COLS;
}

static void see_scroll_bar(Button* b)
{
	Raster* r = broot(b);
	int track = b->orig_rect.height;
	int rows = total_rows();
	int thumb_h = track, thumb_y = 0;

	fill(r, SCROLL_X, b->orig_rect.y - 1, SCROLL_W, track + 2, mc(r, MC_WHITE));
	fill(r, SCROLL_X + 1, b->orig_rect.y, SCROLL_W - 2, track, mc(r, MC_GREY));
	if (rows > ROWS) {
		thumb_h = track * ROWS / rows;
		if (thumb_h < 4) {
			thumb_h = 4;
		}
		thumb_y = (track - thumb_h) * ss->top_row / (rows - ROWS);
	}
	fill(r, SCROLL_X + 1, b->orig_rect.y + thumb_y, SCROLL_W - 2, thumb_h, mc(r, MC_BRIGHT));
}

static void see_preview(Button* b)
{
	Raster* r = broot(b);
	const Rectangle* o = &b->orig_rect;

	frame(r, o->x, o->y, o->width, o->height, mc(r, MC_GREY));
	fill(r, o->x + 1, o->y + 1, o->width - 2, o->height - 2, SHELF_C_TILE);
	if (ss->selected < 0) {
		return;
	}
	if (ss->shelf.entries[ss->selected].is_folder) {
		draw_folder_icon(r, o->x + 1, o->y + 1, o->width - 2, o->height - 2);
	} else {
		draw_thumb(r, bfont(b), &ss->shelf.entries[ss->selected], o->x + 1, o->y + 1,
				   o->width - 2, o->height - 2);
	}
}

static void see_details(Button* b)
{
	Raster* r = broot(b);
	Vfont* f = bfont(b);
	const Rectangle* o = &b->orig_rect;
	char l1[128], l2[128];
	const Shelf_entry* e;

	a_block(b, mc(r, MC_WHITE));
	if (ss->selected < 0) {
		return;
	}
	e = &ss->shelf.entries[ss->selected];
	shelf_detail_lines(e, shelf_now(), l1, l2, sizeof(l1));
	text_in(r, f, e->name, o->x, o->y, o->width, mc(r, MC_BLACK));
	text_in(r, f, l1, o->x, o->y + 8, o->width, mc(r, MC_BLACK));
	text_in(r, f, l2, o->x, o->y + 16, o->width, mc(r, MC_BLACK));
}

static void see_scrub(Button* b)
{
	Raster* r = broot(b);
	const Rectangle* o = &b->orig_rect;

	fill(r, o->x, o->y, o->width, o->height, mc(r, MC_WHITE));
	fill(r, o->x, o->y + 1, o->width, o->height - 2, mc(r, MC_BLACK));
	if (ss->selected >= 0 && !ss->shelf.entries[ss->selected].is_folder) {
		fill(r, o->x, o->y, 2, o->height, mc(r, MC_RED));
	}
}

static int last_top_row(void)
{
	int last = total_rows() - ROWS;

	return last > 0 ? last : 0;
}

/* Move the grid by rows, keeping a screenful in view. */
static void scroll_rows(int rows)
{
	int top = ss->top_row + rows, last = last_top_row();

	if (top > last) {
		top = last;
	}
	if (top < 0) {
		top = 0;
	}
	if (top == ss->top_row) {
		return;
	}
	ss->top_row = top;
	draw_buttontop(&ss->buttons[B_GRID]);
	draw_buttontop(&ss->buttons[B_SCROLL_BAR]);
}

static void feel_scroll_up(Button* b)
{
	(void)b;
	scroll_rows(-1);
}

static void feel_scroll_down(Button* b)
{
	(void)b;
	scroll_rows(1);
}

/* The mouse in 320x200 coordinates. */
static void mouse_320(Button* b, int* x, int* y)
{
	Menuwndo* mw = b->root;

	*x = (icb.cx - mw->w.x - ss->ox) * ss->den / ss->num;
	*y = (icb.cy - mw->w.y - ss->oy) * ss->den / ss->num;
}

/* A click in the scroll bar above the thumb scrolls up a screenful of rows,
 * below it down a screenful. */
static void feel_scroll_bar(Button* b)
{
	int x, y, track = b->orig_rect.height, rows = total_rows(), thumb_h, thumb_y;

	if (rows <= ROWS) {
		return;
	}
	mouse_320(b, &x, &y);
	thumb_h = track * ROWS / rows;
	if (thumb_h < 4) {
		thumb_h = 4;
	}
	thumb_y = b->orig_rect.y + (track - thumb_h) * ss->top_row / (rows - ROWS);
	if (y < thumb_y) {
		scroll_rows(-ROWS);
	} else if (y >= thumb_y + thumb_h) {
		scroll_rows(ROWS);
	}
}

static void redraw_selection(void)
{
	draw_buttontop(&ss->buttons[B_GRID]);
	draw_buttontop(&ss->buttons[B_SCROLL_BAR]);
	draw_buttontop(&ss->buttons[B_PREVIEW]);
	draw_buttontop(&ss->buttons[B_DETAILS]);
	draw_buttontop(&ss->buttons[B_SCRUB]);
}

/* Select entry ix (clamped to the list), scrolling so it shows. */
static void select_entry(int ix)
{
	int row;

	if (ss->shelf.count == 0) {
		return;
	}
	if (ix < 0) {
		ix = 0;
	}
	if (ix >= ss->shelf.count) {
		ix = ss->shelf.count - 1;
	}
	row = ix / COLS;
	if (row < ss->top_row) {
		ss->top_row = row;
	} else if (row >= ss->top_row + ROWS) {
		ss->top_row = row - ROWS + 1;
	}
	ss->selected = ix;
	redraw_selection();
}

/* The entry to select in a new listing: the one named name, else the first
 * file, else the first entry; -1 for an empty list. */
static int initial_selection(const char* name)
{
	int i;

	if (name != NULL && name[0] != '\0') {
		for (i = 0; i < ss->shelf.count; i++) {
			if (!ss->shelf.entries[i].is_folder && strcmp(ss->shelf.entries[i].name, name) == 0) {
				return i;
			}
		}
	}
	for (i = 0; i < ss->shelf.count; i++) {
		if (!ss->shelf.entries[i].is_folder) {
			return i;
		}
	}
	return ss->shelf.count > 0 ? 0 : -1;
}

/* List folder into the shelf; a folder that cannot be read keeps its path
 * so the grid can say so. */
static void list_folder(const char* folder)
{
	char path[PATH_SIZE];

	snprintf(path, sizeof(path), "%s", folder); /* folder may be in the shelf */
	ss->list_err = shelf_list(&ss->shelf, path);
	if (ss->list_err < Success) {
		snprintf(ss->shelf.folder, sizeof(ss->shelf.folder), "%s", path);
	}
}

/* The recent files that still exist, newest first, as a virtual folder. */
static void list_recent(void)
{
	const char* paths[SHELF_RECENT_MAX];
	int n;

	if (shelf_store_load(&ss->store, NULL) < Success) {
		shelf_store_clear(&ss->store);
	}
	n = shelf_store_recent_list(&ss->store, paths, SHELF_RECENT_MAX);
	ss->list_err = shelf_list_files(&ss->shelf, paths, n);
}

static void layout_path_buttons(void);
static void see_bg(Menuwndo* mw);

/* Remember what is shown, for Back, dropping the oldest when full. */
static void push_history(void)
{
	if (ss->history_count == HISTORY_MAX) {
		memmove(ss->history[0], ss->history[1], sizeof(ss->history[0]) * (HISTORY_MAX - 1));
		ss->history_count--;
	}
	snprintf(ss->history[ss->history_count++], PATH_SIZE, "%s",
			 ss->in_recent ? "" : ss->shelf.folder);
}

/* Redraw the whole screen. */
static void redraw_all(Menuwndo* mw)
{
	see_bg(mw);
	draw_buttonlist(&ss->buttons[0]);
}

/* Show folder (NULL: the recent files) in place of what is shown, first
 * remembering that for Back when remember is set. */
static void show_place(Menuwndo* mw, const char* folder, bool remember)
{
	if (remember) {
		push_history();
	}
	ss->in_recent = folder == NULL;
	if (folder == NULL) {
		list_recent();
	} else {
		list_folder(folder);
	}
	ss->top_row = 0;
	ss->selected = initial_selection(NULL);
	ss->last_click_ix = -1;
	layout_path_buttons(); /* new path buttons: link them in again */
	ss->buttons[B_PARENT].root = mw;
	ss->buttons[B_PARENT].next = &ss->buttons[B_PARENT + 1];
	ss->buttons[B_CURRENT].root = mw;
	ss->buttons[B_CURRENT].next = &ss->buttons[B_CURRENT + 1];
	redraw_all(mw);
}

/* Show folder, remembering what was shown for Back. */
static void enter_folder(Menuwndo* mw, const char* folder)
{
	show_place(mw, folder, true);
}

/* Back: what was shown before the last move. */
static void go_back(Menuwndo* mw)
{
	char folder[PATH_SIZE];

	if (ss->history_count == 0) {
		return;
	}
	strcpy(folder, ss->history[--ss->history_count]);
	show_place(mw, folder[0] != '\0' ? folder : NULL, false);
}

/* Up: the folder holding the one shown. */
static void go_up(Menuwndo* mw)
{
	char parent[PATH_SIZE];

	if (ss->in_recent || !shelf_path_parent(parent, sizeof(parent), ss->shelf.folder) ||
		strcmp(parent, ss->shelf.folder) == 0) {
		return;
	}
	enter_folder(mw, parent);
}

static void feel_back(Button* b)
{
	go_back(b->root);
}

static void feel_up(Button* b)
{
	go_up(b->root);
}

/* The current folder's path button shows it again, read afresh. */
static void feel_current(Button* b)
{
	if (!ss->in_recent) {
		show_place(b->root, ss->shelf.folder, false);
	}
}

/*--------------------------------------------------------------*/
/* PLACES.                                                      */
/*--------------------------------------------------------------*/

static Places places;

static const char* user_folder_label(Shelf_user_folder_kind kind)
{
	switch (kind) {
		case SHELF_FOLDER_HOME:
			return "HOME";
		case SHELF_FOLDER_DESKTOP:
			return "DESKTOP";
		case SHELF_FOLDER_DOCUMENTS:
			return "DOCUMENTS";
		default:
			return "";
	}
}

/* Append a row (or separator) to p; NULL when p is full. */
static Place* add_place(Places* p, Place_kind kind, const char* label, const char* path)
{
	Place* it;

	if (p->count == PLACES_MAX) {
		return NULL;
	}
	it = &p->item[p->count++];
	memset(it, 0, sizeof(*it));
	it->kind = kind;
	snprintf(it->label, sizeof(it->label), "%s", label);
	snprintf(it->path, sizeof(it->path), "%s", path);
	it->h = kind == PLACE_SEPARATOR ? PLACE_SEP_H : PLACE_ROW_H;
	return it;
}

/* Fill p: Recent and the user folders, the path lines (the folder shown
 * last, red), the pins under PINNED, and pinning the folder shown.  Path
 * lines then pins are cut, from the top and the end, to fit the screen. */
static void build_places(Places* p)
{
	Shelf_user_folder folders[SHELF_FOLDER_COUNT];
	Shelf_path_line* lines = NULL;
	const char* home = NULL;
	char name[SHELF_NAME_SIZE];
	int i, n, nlines = 0, room, show_lines, show_pins, chars, longest = 0;
	bool pinned;
	Place* it;

	memset(p, 0, sizeof(*p));
	n = shelf_user_folders(folders);
	add_place(p, PLACE_RECENT, "RECENT", "");
	for (i = 0; i < n; i++) {
		add_place(p, PLACE_FOLDER, user_folder_label(folders[i].kind), folders[i].path);
		if (folders[i].kind == SHELF_FOLDER_HOME) {
			home = folders[i].path;
		}
	}

	room = 200 - TOP_H - PLACE_PAD_TOP - PLACE_PAD_BOTTOM - (1 + n) * PLACE_ROW_H;
	if (!ss->in_recent) {
		nlines = shelf_path_lines(ss->shelf.folder, home, &lines);
		if (nlines < 0) {
			nlines = 0;
		}
		room -= 2 * PLACE_SEP_H + PLACE_ROW_H; /* the separators and pinning */
	}
	show_lines = nlines < room / PLACE_ROW_H ? nlines : room / PLACE_ROW_H;
	room -= show_lines * PLACE_ROW_H;
	show_pins = 0;
	if (ss->store.pin_count > 0 && room >= PLACE_SEP_H + 2 * PLACE_ROW_H) {
		show_pins = (room - PLACE_SEP_H - PLACE_ROW_H) / PLACE_ROW_H;
		if (show_pins > ss->store.pin_count) {
			show_pins = ss->store.pin_count;
		}
	}

	if (show_lines > 0) {
		add_place(p, PLACE_SEPARATOR, "", "");
		for (i = nlines - show_lines; i < nlines; i++) {
			it = add_place(p, PLACE_FOLDER, lines[i].label, lines[i].path);
			it->depth = lines[i].depth;
			it->current = i == nlines - 1;
		}
	}
	shelf_path_lines_free(lines);
	if (show_pins > 0) {
		add_place(p, PLACE_SEPARATOR, "", "");
		add_place(p, PLACE_HEADING, "PINNED", "");
		for (i = 0; i < show_pins; i++) {
			if (shelf_path_last(name, sizeof(name), ss->store.pin[i]) < Success) {
				name[0] = '\0';
			}
			add_place(p, PLACE_FOLDER, name, ss->store.pin[i]);
		}
	}
	if (!ss->in_recent) {
		pinned = shelf_store_is_pinned(&ss->store, ss->shelf.folder);
		add_place(p, PLACE_SEPARATOR, "", "");
		add_place(p, PLACE_PIN_TOGGLE, pinned ? "- UNPIN THIS FOLDER" : "+ PIN THIS FOLDER", "");
	}

	/* as wide as the longest row, within limits; rows too long are cut */
	for (i = 0; i < p->count; i++) {
		it = &p->item[i];
		shelf_display_text(it->label, sizeof(it->label), it->label);
		chars = it->depth + (int)strlen(it->label);
		if (chars > longest) {
			longest = chars;
		}
	}
	p->x = PLACES_X;
	p->y = TOP_H;
	p->w = longest * CHAR_W + 2 * PLACE_TEXT_X;
	if (p->w < PLACES_MIN_W) {
		p->w = PLACES_MIN_W;
	}
	if (p->w > PLACES_MAX_W) {
		p->w = PLACES_MAX_W;
	}
	p->h = PLACE_PAD_TOP;
	for (i = 0; i < p->count; i++) {
		it = &p->item[i];
		chars = (p->w - 2 * PLACE_TEXT_X) / CHAR_W - it->depth;
		if (chars < 3) {
			chars = 3;
		}
		cut_label(it->label, sizeof(it->label), it->label, chars);
		it->y = p->y + p->h;
		p->h += it->h;
	}
	p->h += PLACE_PAD_BOTTOM;
}

/* Drawn like Animator's pull-downs: a grey box framed in dark grey, black
 * text, the hovered row red, headings and separators dark grey. */
static void draw_places(Raster* r, Vfont* f, const Places* p, int hover)
{
	Pixel black = mc(r, MC_BLACK), grey = mc(r, MC_GREY), red = mc(r, MC_RED);
	const Place* it;
	Pixel c;
	int i, x;

	fill(r, p->x, p->y, p->w, p->h, mc(r, MC_WHITE));
	frame(r, p->x, p->y, p->w, p->h, grey);
	for (i = 0; i < p->count; i++) {
		it = &p->item[i];
		if (it->kind == PLACE_SEPARATOR) {
			fill(r, p->x + 1, it->y + it->h / 2, p->w - 2, 1, grey);
			continue;
		}
		if (it->kind == PLACE_HEADING) {
			c = grey;
		} else {
			c = (i == hover || it->current) ? red : black;
		}
		x = p->x + PLACE_TEXT_X + it->depth * CHAR_W;
		text_in(r, f, it->label, x, it->y + 1, p->x + p->w - 1 - x, c);
	}
}

/* The row of p under 320x200 x,y that can be chosen, or -1. */
static int place_at(const Places* p, int x, int y)
{
	int i;

	if (x < p->x || x >= p->x + p->w) {
		return -1;
	}
	for (i = 0; i < p->count; i++) {
		const Place* it = &p->item[i];

		if (y >= it->y && y < it->y + it->h) {
			return (it->kind == PLACE_SEPARATOR || it->kind == PLACE_HEADING) ? -1 : i;
		}
	}
	return -1;
}

/* Pin the folder shown, or unpin it when it is pinned, and save. */
static void toggle_pin(void)
{
	if (!shelf_store_remove_pin(&ss->store, ss->shelf.folder)) {
		shelf_store_add_pin(&ss->store, ss->shelf.folder);
	}
	shelf_store_save(&ss->store, NULL);
}

/* PLACES: the pull-down follows the mouse until a click chooses a row; a
 * click elsewhere, the right button or Escape closes it. */
static void feel_places(Button* b)
{
	Menuwndo* mw = b->root;
	Raster* r = (Raster*)mw;
	Places* p = &places;
	int hover = -1, now, pick = -1, x, y;

	if (shelf_store_load(&ss->store, NULL) < Success) {
		shelf_store_clear(&ss->store);
	}
	build_places(p);
	b->flags |= MB_HILIT;
	draw_buttontop(b);
	draw_places(r, mw->font, p, hover);
	for (;;) {
		wait_input(MMOVE | MBPEN | MBRIGHT | KEYHIT);
		mouse_320(b, &x, &y);
		now = place_at(p, x, y);
		if (now != hover) {
			hover = now;
			draw_places(r, mw->font, p, hover);
		}
		if (JSTHIT(KEYHIT)) {
			if ((USHORT)icb.inkey == QUITKEY) {
				reuse_input();
				break;
			}
			if (icb.inkey == ESCKEY) {
				break;
			}
			continue;
		}
		if (JSTHIT(MBRIGHT)) {
			break;
		}
		if (JSTHIT(MBPEN)) {
			if (x >= p->x && x < p->x + p->w && y >= p->y && y < p->y + p->h) {
				if (hover < 0) {
					continue;
				}
				pick = hover;
			}
			break;
		}
	}
	b->flags &= ~MB_HILIT;
	if (pick < 0) {
		redraw_all(mw);
		return;
	}
	switch (p->item[pick].kind) {
		case PLACE_RECENT:
			show_place(mw, NULL, !ss->in_recent);
			break;
		case PLACE_FOLDER:
			enter_folder(mw, p->item[pick].path);
			break;
		case PLACE_PIN_TOGGLE:
			toggle_pin();
			redraw_all(mw);
			break;
		default:
			redraw_all(mw);
			break;
	}
}

const Shelf* shelf_screen_shelf(void)
{
	return ss != NULL ? &ss->shelf : NULL;
}

bool shelf_screen_in_recent(void)
{
	return ss != NULL && ss->in_recent;
}

/* Open entry ix: enter a folder, or choose a file and close. */
static void activate(Button* b, int ix)
{
	const Shelf_entry* e;

	if (ix < 0 || ix >= ss->shelf.count) {
		return;
	}
	e = &ss->shelf.entries[ix];
	if (e->is_folder) {
		enter_folder(b->root, e->path);
		return;
	}
	if (strlen(e->path) >= ss->chosen_size) {
		return;
	}
	strcpy(ss->chosen, e->path);
	mb_close_ok(b);
}

/* A click on a tile selects it; a second click on it soon after opens it. */
static void feel_grid(Button* b)
{
	int x, y, col, row, ix;
	long now = pj_clock_1000();

	mouse_320(b, &x, &y);
	if (x < TILE_X0 || y < TILE_Y0) {
		return;
	}
	col = (x - TILE_X0) / TILE_DX;
	row = (y - TILE_Y0) / TILE_DY;
	if (col >= COLS || row >= ROWS || (x - TILE_X0) % TILE_DX >= TILE_W ||
		(y - TILE_Y0) % TILE_DY > LABEL_DY + TEXT_H) {
		return;
	}
	ix = (ss->top_row + row) * COLS + col;
	if (ix >= ss->shelf.count) {
		return;
	}
	if (ix == ss->selected && ix == ss->last_click_ix &&
		now - ss->last_click_time < DHIT_MICROS) {
		ss->last_click_ix = -1;
		activate(b, ix);
		return;
	}
	ss->last_click_ix = ix;
	ss->last_click_time = now;
	if (ix != ss->selected) {
		select_entry(ix);
	}
}

static void feel_cancel(Button* b)
{
	mb_close_cancel(b);
}

static void feel_load(Button* b)
{
	activate(b, ss->selected);
}

/* Arrows move the selection, Page Up and Down by a screenful, Home and End
 * to the ends.  Returns true when the key was one of them. */
static bool shelf_key(SHORT key)
{
	int sel = ss->selected, page = ROWS * COLS;

	if (ss->shelf.count == 0) {
		return key == LARROW || key == RARROW || key == UARROW || key == DARROW ||
			   key == PAGEUP || key == PAGEDN || key == HOMEKEY || key == ENDKEY;
	}
	switch ((USHORT)key) {
		case LARROW:
			sel = sel < 0 ? 0 : sel - 1;
			break;
		case RARROW:
			sel = sel < 0 ? 0 : sel + 1;
			break;
		case UARROW:
			sel = sel < 0 ? 0 : (sel >= COLS ? sel - COLS : sel);
			break;
		case DARROW:
			sel = sel < 0 ? 0 : (sel + COLS < ss->shelf.count ? sel + COLS : sel);
			break;
		case PAGEUP:
			sel = sel < 0 ? 0 : (sel >= page ? sel - page : sel % COLS);
			ss->top_row -= ROWS;
			if (ss->top_row < 0) {
				ss->top_row = 0;
			}
			break;
		case PAGEDN:
			sel = sel < 0 ? 0 : sel + page;
			if (sel >= ss->shelf.count) {
				sel = ss->shelf.count - 1;
			}
			ss->top_row += ROWS;
			if (ss->top_row > last_top_row()) {
				ss->top_row = last_top_row();
			}
			break;
		case HOMEKEY:
			sel = 0;
			break;
		case ENDKEY:
			sel = ss->shelf.count - 1;
			break;
		default:
			return false;
	}
	select_entry(sel);
	return true;
}

static int shelf_domenu(Menuhdr* mh)
{
	if (JSTHIT(KEYHIT) && icb.inkey == '\b') {
		go_up(mh->mw);
		return 2;
	}
	if (JSTHIT(KEYHIT) && shelf_key(icb.inkey)) {
		return 2;
	}
	return do_menubuttons(mh);
}

/* Set up one button at 320x200 x,y,w,h. */
static Button* button(int which, int x, int y, int w, int h, const char* text, BFUNC see,
					  BFUNC feel, bool on)
{
	Button* b = &ss->buttons[which];
	Rectangle s;

	memset(b, 0, sizeof(*b));
	b->orig_rect.x = (SHORT)x;
	b->orig_rect.y = (SHORT)y;
	b->orig_rect.width = (SHORT)w;
	b->orig_rect.height = (SHORT)h;
	b->datme = (void*)text;
	b->seeme = see;
	b->feelme = feel;
	b->flags = MB_NORESCALE | (on ? MB_HILIT : 0);
	scale_box(x, y, w, h, &s);
	b->x = s.x;
	b->y = s.y;
	b->width = s.width;
	b->height = s.height;
	return b;
}

/* The path buttons: the folder above and the folder shown, each cut to fit
 * the room between PLACES and FIND. */
static void layout_path_buttons(void)
{
	char parent[PATH_SIZE], name[SHELF_NAME_SIZE];
	int x = FOLDERS_X, w, chars;
	bool has_parent;

	if (ss->in_recent) {
		has_parent = false;
		strcpy(name, "RECENT");
	} else {
		has_parent = shelf_path_parent(parent, sizeof(parent), ss->shelf.folder);
		if (shelf_path_last(name, sizeof(name), ss->shelf.folder) < Success) {
			name[0] = '\0';
		}
	}
	if (has_parent && shelf_path_root_len(parent) != strlen(parent) &&
		shelf_path_last(ss->parent_label, sizeof(ss->parent_label), parent) >= Success) {
		cut_label(ss->parent_label, sizeof(ss->parent_label), ss->parent_label, 10);
		shelf_display_text(ss->parent_label, sizeof(ss->parent_label), ss->parent_label);
		chars = (int)strlen(ss->parent_label);
		w = (chars > 10 ? 10 : chars) * CHAR_W + 8;
		button(B_PARENT, x, 2, w, 10, ss->parent_label, ccorner_text, feel_up, false);
		x += w + CHAR_W + 2;
	} else {
		button(B_PARENT, x, 2, 0, 0, NULL, NULL, NULL, false);
	}
	chars = (FIND_X - 4 - x - 8) / CHAR_W;
	cut_label(ss->current_label, sizeof(ss->current_label), name, chars);
	shelf_display_text(ss->current_label, sizeof(ss->current_label), ss->current_label);
	chars = (int)strlen(ss->current_label);
	if (chars > (FIND_X - 4 - x - 8) / CHAR_W) {
		chars = (FIND_X - 4 - x - 8) / CHAR_W;
	}
	w = chars * CHAR_W + 8;
	button(B_CURRENT, x, 2, w, 10, ss->current_label, ccorner_text, feel_current, true);
}

static void layout(void)
{
	int i;

	button(B_BACK, 2, 2, 12, 10, "<", ccorner_text, feel_back, false);
	button(B_UP, 16, 2, 12, 10, "^", ccorner_text, feel_up, false);
	button(B_PLACES, PLACES_X, 2, 42, 10, "PLACES", ccorner_text, feel_places, false);
	layout_path_buttons();
	button(B_FIND, FIND_X, 2, 30, 10, "FIND", ccorner_text, NULL, false);
	button(B_SORT, 258, 2, 60, 10, "SORT:NAME", ccorner_text, NULL, false);

	button(B_GRID, 0, GRID_Y, SCROLL_X, GRID_H, NULL, see_grid, feel_grid, false);
	button(B_SCROLL_UP, SCROLL_X, GRID_Y + 1, SCROLL_W, 8, "^", ccorner_text,
		   feel_scroll_up, false);
	button(B_SCROLL_DOWN, SCROLL_X, STRIP_Y - 9, SCROLL_W, 8, "V", ccorner_text,
		   feel_scroll_down, false);
	button(B_SCROLL_BAR, SCROLL_X, GRID_Y + 10, SCROLL_W, GRID_H - 20, NULL, see_scroll_bar,
		   feel_scroll_bar, false);

	button(B_PREVIEW, 3, 155, 66, 42, NULL, see_preview, NULL, false);
	button(B_DETAILS, STRIP_TEXT_X, 156, STRIP_TEXT_W, 23, NULL, see_details, NULL, false);
	button(B_SCRUB, STRIP_TEXT_X, 179, STRIP_TEXT_W, 6, NULL, see_scrub, NULL, false);
	button(B_PLAY, 73, 187, 30, 11, "PLAY", ccorner_text, NULL, false);
	button(B_AS_CEL, 106, 187, 42, 11, "AS CEL", ccorner_text, NULL, false);
	button(B_MORE, 151, 187, 36, 11, "MORE", ccorner_text, NULL, false);
	button(B_CANCEL, 236, 187, 44, 11, "CANCEL", ccorner_text, feel_cancel, false);
	button(B_LOAD, 283, 187, 35, 11, "LOAD", ccorner_text, feel_load, true);
	ss->buttons[B_LOAD].key_equiv = '\r';

	for (i = 0; i < B_COUNT - 1; i++) {
		ss->buttons[i].next = &ss->buttons[i + 1];
	}
}

static void set_scale(void)
{
	int w = vb.screen->wndo.width, h = vb.screen->wndo.height;

	if ((long)w * 200 <= (long)h * 320) {
		ss->num = w;
		ss->den = 320;
	} else {
		ss->num = h;
		ss->den = 200;
	}
	ss->ox = (w - 320 * ss->num / ss->den) / 2;
	ss->oy = (h - 200 * ss->num / ss->den) / 2;
}

Errcode shelf_start_folder(char* dst, size_t dst_size, const char* stored)
{
	char path[PATH_SIZE], up[PATH_SIZE];
	Shelf_user_folder folders[SHELF_FOLDER_COUNT];
	int i, n;

	if (stored != NULL && stored[0] != '\0') {
		snprintf(path, sizeof(path), "%s", stored);
		/* a stored folder is the folder; a stored file names its folder */
		while (!pj_folder_exists(path)) {
			if (!shelf_path_parent(up, sizeof(up), path) || strcmp(up, path) == 0) {
				path[0] = '\0';
				break;
			}
			strcpy(path, up);
		}
		if (path[0] != '\0' && pj_folder_exists(path)) {
			if (strlen(path) >= dst_size) {
				return Err_too_big;
			}
			strcpy(dst, path);
			return Success;
		}
	}
	n = shelf_user_folders(folders);
	for (i = 0; i < n; i++) {
		if (folders[i].kind == SHELF_FOLDER_HOME && strlen(folders[i].path) < dst_size) {
			strcpy(dst, folders[i].path);
			return Success;
		}
	}
	if (dst_size < 2) {
		return Err_too_big;
	}
	strcpy(dst, ".");
	return Success;
}

static Errcode run_shelf(const char* folder, const char* select_name, Shelf_kind kind,
						 char* chosen, size_t size, SHORT* top_row)
{
	static Shelf_screen screen;
	Menuhdr menu;
	uint32_t base[256];
	Errcode err;

	if (ss != NULL || folder == NULL || chosen == NULL || size == 0) {
		return Err_bad_input;
	}
	memset(&screen, 0, sizeof(screen));
	ss = &screen;
	ss->kind = kind;
	ss->chosen = chosen;
	ss->chosen_size = size;
	ss->last_click_ix = -1;
	shelf_init(&ss->shelf);
	list_folder(folder);
	ss->selected = initial_selection(select_name);
	if (top_row != NULL && *top_row > 0) {
		ss->top_row = *top_row < last_top_row() ? *top_row : last_top_row();
	}

	set_scale();
	layout();

	memset(&menu, 0, sizeof(menu));
	menu.orig_rect.width = vb.screen->wndo.width;
	menu.orig_rect.height = vb.screen->wndo.height;
	menu.width = vb.screen->wndo.width;
	menu.height = vb.screen->wndo.height;
	menu.wndoid = BROWSE_MUID;
	menu.type = PANELMENU;
	menu.mbs = &ss->buttons[0];
	menu.font = SCREEN_FONT;
	menu.cursor = &menu_cursor.hdr;
	menu.seebg = see_bg;
	menu.domenu = shelf_domenu;
	menu.ioflags = MBPEN | MBRIGHT | KEYHIT;
	menu.flags = MENU_NORESCALE | MENU_NOMB_RESCALE;

	shelf_ui_base(base);
	unzoom();
	mc_set_ui_base(base);
	err = do_reqloop(vb.screen, &menu, NULL, NULL, NULL);
	mc_set_ui_base(NULL);
	rezoom();

	if (top_row != NULL) {
		*top_row = (SHORT)ss->top_row;
	}
	shelf_thumb_free_all();
	shelf_free(&ss->shelf);
	ss = NULL;
	return err >= Success ? Success : (Errcode)err;
}

Errcode shelf_open(const char* folder, Shelf_kind kind, char* chosen, size_t size)
{
	return run_shelf(folder, NULL, kind, chosen, size, NULL);
}

Errcode shelf_browse(const char* stored, Shelf_kind kind, char* chosen, size_t size,
					 SHORT* top_row)
{
	char folder[PATH_SIZE], name[SHELF_NAME_SIZE];
	Errcode err;

	if (chosen == NULL || size == 0) {
		return Err_bad_input;
	}
	if ((err = shelf_start_folder(folder, sizeof(folder), stored)) < Success) {
		return err;
	}
	name[0] = '\0';
	if (stored != NULL && stored[0] != '\0' && !pj_folder_exists(stored) &&
		shelf_path_last(name, sizeof(name), stored) < Success) {
		name[0] = '\0';
	}
	return run_shelf(folder, name, kind, chosen, size, top_row);
}
