/* smodedat.c - the script mode's panel.
 *
 * Tween's panel (tweendat.c) with a third row: the title bar, Tools, the
 * frame header bound to flxtime_data, the ink button, then Zoom, C (colour
 * cycling) and Palette (the palette editor), the mini palette, Mask and
 * Grid; below them up to SMODE_PANEL_BUTTONS buttons the script names in its
 * companion .mu, and a status line.  There is no Pan: it moves the picture
 * under views it does not redraw, and the views have their own panning. */

#include <stdio.h>
#include <string.h>

#include "broadcas.h"
#include "errcodes.h"
#include "grid.h"
#include "inks.h"
#include "jimk.h"
#include "mask.h"
#include "menus.h"
#include "palmenu.h"
#include "pentools.h"
#include "rastcurs.h"
#include "smode.h"
#include "softmenu.h"
#include "timesels.h"
#include "zoom.h"

#define TITLE_SIZE 32
#define STATUS_SIZE 80

/* Where the third row is (menu coordinates, before scaling). */
#define ROW3_Y 25
#define ROW_H 9
#define ROW_LEFT 5
#define ROW_RIGHT 315
#define BUTTON_GAP 2
#define CHAR_W 6
#define TEXT_MARGIN 8

static void smode_go_tool(Button* b);
static void script_button_feel(Button* b);
static void see_title(Button* b);
static void see_status(Button* b);

static char panel_title[TITLE_SIZE];
static char title_shown[TITLE_SIZE + 4];   /* as last drawn: fitted to the bar */
static char status_shown[STATUS_SIZE + 4]; /* as last drawn: fitted to its slot */
static char panel_status[STATUS_SIZE];

/* The script's buttons, by id - 1. */
static struct {
	char* label;   /* as loaded, '*' and all; NULL: hidden */
	bool toggle;   /* label started with '*' */
	BYTE on;       /* toggle state, the button's hilite group */
	bool disabled; /* ModeSetButtonDisabled */
} script_buttons[SMODE_PANEL_BUTTONS];

static void* panel_strings; /* what smu_name_scatters allocated */
static void* stock_strings; /* labels of the standard buttons */

// clang-format off
static Button smode_status_sel = MB_INIT1(
	NONEXT,
	NOCHILD,
	0, ROW_H, ROW_LEFT, ROW3_Y, /* w,h,x,y: laid out by smode_panel_load */
	panel_status,
	see_status,
	NOFEEL,
	NOOPT,
	NOGROUP,0,
	NOKEY,
	0 /* flags */
	);

#define SCRIPT_BUTTON(ix) MB_INIT1( \
	NONEXT, \
	NOCHILD, \
	0, ROW_H, ROW_LEFT, ROW3_Y, /* w,h,x,y: laid out by smode_panel_load */ \
	NODATA, \
	ncorner_text, \
	script_button_feel, \
	NOOPT, \
	&script_buttons[ix].on, 1, \
	NOKEY, \
	MB_B_GHILITE \
	)

static Button script_sels[SMODE_PANEL_BUTTONS] = {
	SCRIPT_BUTTON(0), SCRIPT_BUTTON(1), SCRIPT_BUTTON(2), SCRIPT_BUTTON(3),
	SCRIPT_BUTTON(4), SCRIPT_BUTTON(5), SCRIPT_BUTTON(6), SCRIPT_BUTTON(7),
};

static Button smode_grid_sel = MB_INIT1(
	NONEXT, /* the script's buttons are linked on by smode_panel_load */
	NOCHILD, /* children */
	44, 9, 267, 14, /* w,h,x,y */
	NODATA,		/* Read in from menu file */
	ncorner_text,
	toggle_bgroup,
	qgrid_keep_undo,
	&vs.use_grid,1,
	NOKEY,
	MB_B_GHILITE /* flags */
	);

static Button smode_mask_sel = MB_INIT1(
	&smode_grid_sel, /* next */
	NOCHILD,
	44, 9, 219, 14, /* w,h,x,y */
	NODATA,		/* Read in from menu file */
	see_mask_button,
	mb_toggle_mask,
	qmask_keep_undo,
	&vs.use_mask,1,
	NOKEY,
	MB_B_GHILITE
	);

static void see_smode_zoom(Button* b)
{
	set_button_disable(b, zoom_disabled());
	ncorner_text(b);
}

static void see_smode_ccycle(Button* b)
{
	mb_set_hilite(b, vs.cycle_draw);
	ncorner_text(b);
}

static void smode_palette(Button* b)
{
	(void)b;
	ppalette();
}

static Button smode_pal_sel = MB_INIT1(
	NONEXT,
	NOCHILD,
	48, 9, 67, 14, /* w,h,x,y */
	NODATA,		/* Read in from menu file */
	ncorner_text,
	smode_palette,
	smode_palette,
	NOGROUP,0,
	NOKEY,
	0
	);

static Button smode_ccycle_sel = MB_INIT1(
	&smode_pal_sel,
	NOCHILD,
	11, 9, 54, 14, /* w,h,x,y */
	NODATA,		/* Read in from menu file */
	see_smode_ccycle,
	mb_toggle_ccycle,
	shortcut_ccycle,
	NOGROUP,0,
	NOKEY,
	MB_GHANG
	);

static Button smode_zoom_sel = MB_INIT1(
	&smode_ccycle_sel,
	NOCHILD,
	39, 9, 13, 14, /* w,h,x,y */
	NODATA,		/* Read in from menu file */
	see_smode_zoom,
	toggle_zoom,
	go_zoom_settings,
	&vs.zoom_open,1,
	'z',
	MB_B_GHILITE
	);

/* Zoom, C and Palette, where the other panels have Zoom, C and Pan. */
static Button smode_zpan_sel = MB_INIT1(
	&smode_mask_sel,
	&smode_zoom_sel,
	39, 9, 13, 14, /* w,h,x,y */
	NODATA,
	hang_children,
	NOFEEL,
	NOOPT,
	NULL,0,
	NOKEY,
	0
	);

static Button smode_minipal_sel = MB_INIT1(
	&smode_zpan_sel,
	&minipal_sel,
	93, 9, 119, 14, /* w,h,x,y */
	NOTEXT,
	hang_children,
	NOFEEL,
	NOOPT,
	NOGROUP,0,
	NOKEY,
	0
	);

static Button smode_goinks_sel = MB_INIT1(
	&smode_minipal_sel,
	NOCHILD,
	53,9,238,3,
	NOTEXT,
	see_cur_ink,
	qinks,
	qinks,
	&vs.ink_id,opq_INKID,
	NOKEY,
	MB_GHILITE
	);

static Sgroup1_data smode_sh1dat = {
	&flxtime_data,
	};

static Button smode_std1_sel = MB_INIT1(
	&smode_goinks_sel,
	&std_head1_sel,
	0, 0, 129, 3, /* w,h,x,y */
	NOTEXT,
	hang_children,
	NOFEEL,
	NOOPT,
	&smode_sh1dat,0,
	NOKEY,
	0 /* flags */
	);

static Button smode_tool_sel = MB_INIT1(
	&smode_std1_sel,
	NOCHILD,
	41, 9, 86, 3, /* w,h,x,y: Tween's, narrowed for a longer title */
	NODATA,		/* Read in from menu file */
	dcorner_text,
	smode_go_tool,
	smode_go_tool,
	NOGROUP,0,
	NOKEY,
	0 /* flags */
	);

static Button smode_title_sel = MB_INIT1(
	&smode_tool_sel,
	NOCHILD,
	78, 9, 5, 3, 	/* w,h,x,y */
	panel_title,
	see_title,
	feel_titlebar,
	mb_menu_to_bottom,
	&tbg_moveclose,0,
	NOKEY,
	0 /* flags */
	);
// clang-format on

static void smode_menu_credraw(void* dat, USHORT why)
{
	(void)dat;
	(void)why;

	redraw_head1_ccolor(&smode_std1_sel);
	draw_button(&smode_ccycle_sel);
	draw_button(&smode_minipal_sel);
}

static Redraw_node smode_menu_rn = {{NULL, NULL}, /* node */
									smode_menu_credraw,
									NULL,
									NEW_CCOLOR};

static void smode_menu_on_showhide(Menuhdr* mh, bool showing)
{
	(void)mh;

	if (showing) {
		add_color_redraw(&smode_menu_rn);
	} else {
		rem_color_redraw(&smode_menu_rn);
	}
}

Menuhdr smode_menu = MENU_INIT0(320, 36, 0, 0,              /* width, height, x, y */
								SMODE_MUID,                 /* id */
								PANELMENU,                  /* type */
								&smode_title_sel,           /* buttons */
								SCREEN_FONT,                /* font */
								&menu_cursor.hdr,           /* cursor */
								seebg_white,                /* seebg */
								NULL,                       /* dodata */
								NULL,                       /* domenu */
								(MBPEN | MBRIGHT | KEYHIT), /* ioflags */
								0,                          /* flags */
								NULL,                       /* procmouse */
								smode_menu_on_showhide,     /* on_showhide */
								NULL                        /* cleanup */
);

static Smu_button_list stock_blist[] = {
	{"grid", {/* butn */ &smode_grid_sel}},
	{"mask", {/* butn */ &smode_mask_sel}},
	{"tool", {/* butn */ &smode_tool_sel}},
	{"zoom", {/* butn */ &smode_zoom_sel}},
	{"ccycle", {/* butn */ &smode_ccycle_sel}},
	{"pal", {/* butn */ &smode_pal_sel}},
};

/* Tools: as Tween's, with the time slider's overlays off around it. */
static void smode_go_tool(Button* b)
{
	(void)b;

	hide_mp();
	mini_clear_overlays(&flxtime_data);
	qtools();
	mini_draw_overlays(&flxtime_data);
	show_mp();
}

/* The widest title text that stays clear of the close box: see_titlebar
 * centres the text in the bar shifted right by half its height, and the
 * box, two pixels in, is up to one and a half heights wide. */
static int title_room(const Button* b)
{
	int closer = b->height + b->height / 2;

	return b->width + b->height - 5 - 2 * closer;
}

/* text, or as much of it as fits followed by "...", into out. */
static void fit_text(Vfont* f, int room, const char* title, char* out, size_t size)
{
	size_t len;

	snprintf(out, size, "%s", title);
	if (f == NULL || fstring_width(f, out) <= room) {
		return;
	}
	for (len = strlen(title); len > 0; --len) {
		snprintf(out, size, "%.*s...", (int)len, title);
		if (fstring_width(f, out) <= room) {
			return;
		}
	}
	snprintf(out, size, "...");
}

/* The title bar, with a title too long for it cut short visibly. */
static void see_title(Button* b)
{
	char* full = b->datme;

	fit_text(b->root->font, title_room(b), panel_title, title_shown, sizeof(title_shown));
	b->datme = title_shown;
	see_titlebar(b);
	b->datme = full;
}

/* The status line, left-aligned as black_ltext draws it, with text too
 * long for its slot cut short visibly. */
static void see_status(Button* b)
{
	char* full = b->datme;
	int room = b->width - (fchar_spacing(b->root->font, " ") >> 1) - 2;

	fit_text(b->root->font, room, panel_status, status_shown, sizeof(status_shown));
	b->datme = status_shown;
	black_ltext(b);
	b->datme = full;
}

static void redraw(Button* b)
{
	if (MENU_ISUP(&smode_menu)) {
		draw_button(b);
	}
}

static void script_button_feel(Button* b)
{
	smode_panel_press((int)(b - script_sels) + 1);
}

static bool valid_id(int id)
{
	return id >= 1 && id <= SMODE_PANEL_BUTTONS;
}

/* Link the visible script buttons and the status line after the standard
 * row, left to right, each as wide as its label. */
static void layout_row3(void)
{
	Button* last = &smode_grid_sel;
	int x = ROW_LEFT;
	int w;
	int i;

	for (i = 0; i < SMODE_PANEL_BUTTONS; ++i) {
		Button* b = &script_sels[i];
		char* label = script_buttons[i].label;

		b->next = NULL;
		if (label == NULL) {
			b->datme = NULL;
			continue;
		}
		b->datme = label + (script_buttons[i].toggle ? 1 : 0);
		w = (int)strlen(b->datme) * CHAR_W + TEXT_MARGIN;
		if (x + w > ROW_RIGHT) {
			w = ROW_RIGHT - x;
		}
		b->orig_rect.x = (SHORT)x;
		b->orig_rect.y = ROW3_Y;
		b->orig_rect.width = (SHORT)(w > 0 ? w : 0);
		b->orig_rect.height = ROW_H;
		b->flags =
			(USHORT)((b->flags & ~MB_DISABLED) | (script_buttons[i].disabled ? MB_DISABLED : 0));
		last->next = b;
		last = b;
		x += b->orig_rect.width + BUTTON_GAP;
	}
	if (x > ROW_RIGHT) {
		x = ROW_RIGHT;
	}
	smode_status_sel.orig_rect.x = (SHORT)x;
	smode_status_sel.orig_rect.y = ROW3_Y;
	smode_status_sel.orig_rect.width = (SHORT)(ROW_RIGHT - x);
	smode_status_sel.orig_rect.height = ROW_H;
	smode_status_sel.next = NULL;
	last->next = &smode_status_sel;
}

Errcode smode_panel_load(Softmenu* sm, const char* name)
{
	static char* const keys[SMODE_PANEL_BUTTONS] = {"b1", "b2", "b3", "b4", "b5", "b6", "b7", "b8"};
	Smu_name_scats scats[SMODE_PANEL_BUTTONS + 1];
	char* title = NULL;
	char symname[SMODE_NAME_SIZE + 8];
	Smu_symbol* sym;
	Errcode err;
	int i;

	smode_panel_free();
	if ((err = soft_buttons("smode_panel", stock_blist, Array_els(stock_blist), &stock_strings)) <
		Success) {
		return err;
	}
	for (i = 0; i < SMODE_PANEL_BUTTONS; ++i) {
		scats[i].name = keys[i];
		scats[i].toload.ps = &script_buttons[i].label;
	}
	scats[i].name = "title";
	scats[i].toload.ps = &title;

	snprintf(symname, sizeof(symname), "%s_panel", name);
	if (smu_lookup(sm, &sym, SMU_NAMESTRING_CLASS, symname) < Success) {
		/* No panel strings at all: no buttons, the mode's name as title. */
		err = Success;
	} else {
		/* Reports its own errors. */
		err = smu_name_scatters(sm, symname, scats, Array_els(scats), &panel_strings, SCT_OPTIONAL);
	}
	if (err < Success) {
		smode_panel_free();
		return err;
	}

	strncpy(panel_title, title != NULL ? title : name, sizeof(panel_title) - 1);
	panel_title[sizeof(panel_title) - 1] = '\0';
	for (i = 0; i < SMODE_PANEL_BUTTONS; ++i) {
		script_buttons[i].toggle =
			script_buttons[i].label != NULL && script_buttons[i].label[0] == '*';
	}
	layout_row3();
	return Success;
}

void smode_panel_free(void)
{
	memset(script_buttons, 0, sizeof(script_buttons));
	smu_free_scatters(&panel_strings);
	smu_free_scatters(&stock_strings);
	panel_title[0] = '\0';
	title_shown[0] = '\0';
	panel_status[0] = '\0';
	status_shown[0] = '\0';
	layout_row3();
}

Button* smode_panel_button(int id)
{
	if (!valid_id(id) || script_buttons[id - 1].label == NULL) {
		return NULL;
	}
	return &script_sels[id - 1];
}

bool smode_panel_button_is_toggle(int id)
{
	return smode_panel_button(id) != NULL && script_buttons[id - 1].toggle;
}

bool smode_panel_button_on(int id)
{
	return smode_panel_button(id) != NULL && script_buttons[id - 1].on != 0;
}

void smode_panel_set_button(int id, bool on)
{
	Button* b = smode_panel_button(id);

	if (b == NULL) {
		return;
	}
	script_buttons[id - 1].on = on ? 1 : 0;
	redraw(b);
}

void smode_panel_set_button_disabled(int id, bool off)
{
	Button* b = smode_panel_button(id);

	if (b == NULL) {
		return;
	}
	script_buttons[id - 1].disabled = off;
	if (off) {
		b->flags |= MB_DISABLED;
	} else {
		b->flags &= ~MB_DISABLED;
	}
	redraw(b);
}

void smode_panel_press(int id)
{
	Button* b = smode_panel_button(id);

	if (b == NULL || script_buttons[id - 1].disabled || !smode_active()) {
		return;
	}
	if (script_buttons[id - 1].toggle) {
		script_buttons[id - 1].on = !script_buttons[id - 1].on;
		redraw(b);
	}
	smode_dispatch_button(id);
}

void smode_panel_set_status(const char* text)
{
	strncpy(panel_status, text != NULL ? text : "", sizeof(panel_status) - 1);
	panel_status[sizeof(panel_status) - 1] = '\0';
	redraw(&smode_status_sel);
}

const char* smode_panel_status(void)
{
	return panel_status;
}

const char* smode_panel_title(void)
{
	return panel_title;
}

const char* smode_panel_title_shown(void)
{
	return title_shown;
}

const char* smode_panel_status_shown(void)
{
	return status_shown;
}
