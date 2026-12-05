/* qsizemenu.c - a width and height requester in the style of the flic
 * format menu: three preset sizes stacked on the left, number fields with
 * sliders beside them, Set Size and Cancel.  Scripts reach it as Qsize (pocosmode.c). */

#include "jimk.h"
#include "errcodes.h"
#include "ftextf.h"
#include "menus.h"
#include "rastcurs.h"
#include "softmenu.h"
#include "vpmenus.h"

static Rectangle qsize;
static SHORT qsize_min, qsize_max;

static void clamp_dim(SHORT* v)
{
	if (*v < qsize_min) {
		*v = qsize_min;
	} else if (*v > qsize_max) {
		*v = qsize_max;
	}
}

static void see_preset(Button* b)
{
	SHORT d = b->identity; /* the preset's width and height */
	char buf[40];
	void* odat;

	/* the flag alone: enable_button and disable_button redraw */
	if (d < qsize_min || d > qsize_max) {
		b->flags |= MB_DISABLED;
	} else {
		b->flags &= ~MB_DISABLED;
	}
	odat = b->datme;
	snftextf(buf, sizeof(buf), "!%d%d", b->datme, d, d);
	b->datme = buf;
	if (b->flags & MB_DISABLED) {
		white_block(b);
	} else {
		dcorner_text(b);
	}
	b->datme = odat;
}

static void set_preset(Button* b)
{
	if (b->flags & MB_DISABLED) {
		return;
	}
	qsize.width = qsize.height = b->identity;
	mb_gclose_ok(b);
}

static Button qs_wslider_sel, qs_hslider_sel;

static Button qs_ok_sel = MB_INIT1(NONEXT, NOCHILD, 113, 11, 87, 43, /* w,h,x,y */
								   NODATA,                           /* "Set Size" */
								   dcorner_text, mb_gclose_ok, NOOPT, NOGROUP, 0, NOKEY, 0);
static Button qs_large_sel = MB_INIT1(&qs_ok_sel, NOCHILD, 77, 11, 5, 43, /* w,h,x,y */
									  NODATA,                             /* "![1] X ![2]" */
									  see_preset, set_preset, NOOPT, NOGROUP, 1024, NOKEY, 0);
static Button qs_cancel_sel = MB_INIT1(&qs_large_sel, NOCHILD, 113, 11, 202, 43, /* w,h,x,y */
									   NODATA,                                   /* "Cancel" */
									   dcorner_text, mb_gclose_cancel, NOOPT, NOGROUP, 0, NOKEY, 0);
static Button qs_medium_sel = MB_INIT1(&qs_cancel_sel, NOCHILD, 77, 11, 5, 27, /* w,h,x,y */
									   NODATA,                                 /* "![1] X ![2]" */
									   see_preset, set_preset, NOOPT, NOGROUP, 512, NOKEY, 0);
static Button qs_small_sel = MB_INIT1(&qs_medium_sel, NOCHILD, 77, 11, 5, 14, /* w,h,x,y */
									  NODATA,                                 /* "![1] X ![2]" */
									  see_preset, set_preset, NOOPT, NOGROUP, 256, NOKEY, 0);

static void update_slgroup(void* dat, Button* b)
{
	(void)dat;
	draw_buttontop(b->group);
}

/* The sliders' ranges are set from min and max when the menu opens. */
static Qslider qs_wslider =
	QSL_INIT1(1, 4096, (SHORT*)&qsize.width, 0, update_slgroup, leftright_arrs);
static Qslider qs_hslider =
	QSL_INIT1(1, 4096, (SHORT*)&qsize.height, 0, update_slgroup, leftright_arrs);

/* A typed width or height is kept inside min .. max. */
static void feel_numq_dim(Button* b)
{
	SHORT* val = (SHORT*)((Numq*)(b->datme))->val;

	feel_numq(b);
	if (*val < qsize_min || *val > qsize_max) {
		clamp_dim(val);
		draw_buttontop(b);
	}
	draw_button(b->children->group);
}

static Numq qs_wnumq = NUMQ_INIT(&qsize.width);
static Numq qs_hnumq = NUMQ_INIT(&qsize.height);

static Button qs_height_lab = MB_INIT1(NONEXT, NOCHILD, 42, 11, 87, 27, /* w,h,x,y */
									   NODATA,                          /* "Height" */
									   black_label, NOFEEL, NOOPT, &qs_hslider_sel, 0, NOKEY, 0);
static Button qs_height_sel =
	MB_INIT1(&qs_small_sel, &qs_height_lab, 42, 11, 129, 27, /* w,h,x,y */
			 &qs_hnumq, see_numq, feel_numq_dim, NOOPT, NOGROUP, 0, NOKEY, 0);
static Button qs_hslider_sel =
	MB_INIT1(&qs_height_sel, NOCHILD, 140, 11, 175, 27, /* w,h,x,y */
			 &qs_hslider, see_qslider, feel_qslider, NOOPT, &qs_height_sel, 0, NOKEY, 0);
static Button qs_width_lab = MB_INIT1(NONEXT, NOCHILD, 42, 11, 87, 14, /* w,h,x,y */
									  NODATA,                          /* "Width" */
									  black_label, NOFEEL, NOOPT, &qs_wslider_sel, 0, NOKEY, 0);
static Button qs_width_sel =
	MB_INIT1(&qs_hslider_sel, &qs_width_lab, 42, 11, 129, 14, /* w,h,x,y */
			 &qs_wnumq, see_numq, feel_numq_dim, NOOPT, &qs_height_sel, 0, '\t', 0);
static Button qs_wslider_sel =
	MB_INIT1(&qs_width_sel, NOCHILD, 140, 11, 175, 14, /* w,h,x,y */
			 &qs_wslider, see_qslider, feel_qslider, NOOPT, &qs_width_sel, 0, NOKEY, 0);
static Button qs_title_sel =
	MB_INIT1(&qs_wslider_sel, NOCHILD, 320, 10, 0, 0, /* w,h,x,y */
			 NODATA,                                  /* the caller's title */
			 see_titlebar, feel_titlebar, NOOPT, &tbg_moveclose, 0, NOKEY, 0);

static Menuhdr qsize_menu = {
	{320, 60, 0, 0},
	QSIZE_MUID,                 /* id */
	PANELMENU,                  /* type */
	&qs_title_sel,              /* buttons */
	SCREEN_FONT,                /* font */
	&menu_cursor.hdr,           /* cursor */
	seebg_white,                /* seebg */
	NULL,                       /* data */
	NULL,                       /* domenu */
	(MBPEN | MBRIGHT | KEYHIT), /* ioflags */
	0,                          /* flags */
	NULL,                       /* mw */
	NULL,                       /* group */
	{NULL, NULL},               /* node */
	NULL,                       /* procmouse */
	NULL,                       /* on_showhide */
	NULL,                       /* cleanup */
	0,
	0,
	0,
	0 /* scaled width, height, x, y */
};

static Smu_button_list qs_smblist[] = {
	{"title", {&qs_title_sel}}, {"ok", {&qs_ok_sel}},         {"cancel", {&qs_cancel_sel}},
	{"small", {&qs_small_sel}}, {"medium", {&qs_medium_sel}}, {"large", {&qs_large_sel}},
	{"hgt", {&qs_height_lab}},  {"wid", {&qs_width_lab}},
};

Errcode go_qsize_menu(SHORT* width, SHORT* height, SHORT min, SHORT max, char* title)
{
	Errcode err;
	void* ss;

	if (width == NULL || height == NULL || min < 1 || min > max) {
		return Err_parameter_range;
	}
	qsize_min = min;
	qsize_max = max;
	qs_wslider.min = qs_hslider.min = min;
	qs_wslider.max = qs_hslider.max = max;
	qsize.x = qsize.y = 0;
	qsize.width = *width;
	qsize.height = *height;
	clamp_dim(&qsize.width);
	clamp_dim(&qsize.height);

	hide_mp();
	if ((err = soft_buttons("qsize_panel", qs_smblist, Array_els(qs_smblist), &ss)) < Success) {
		goto error;
	}
	if (title != NULL && title[0] != '\0') {
		qs_title_sel.datme = title;
	}
	if ((err = do_reqloop(vb.screen, &qsize_menu, &qs_width_sel, NULL, NULL)) >= Success) {
		clamp_dim(&qsize.width);
		clamp_dim(&qsize.height);
		*width = qsize.width;
		*height = qsize.height;
	}
	smu_free_scatters(&ss);
error:
	show_mp();
	return err;
}
