/* mask.c - Routines to maintain and select our screen-sized bitplane
   used mostly for write-protecting pixels.  */

#include "mask.h"

#include "auto.h"
#include "broadcas.h"
#include "errcodes.h"
#include "filemenu.h"
#include "flx.h"
#include "jimk.h"
#include "menus.h"
#include "palmenu.h"
#include "render.h"
#include "softmenu.h"
#include "tagrast.h"
#include "zoom.h"
#include "undo_redo/undo_redo.h"

void free_mask(Bitmap* mask)
{
	pj_rast_free((Raster*)mask);
}

/* allocates a single bit plane mask of width and height.
 * if either w or h is 0 it will use the the size of the penwndo */
Errcode alloc_mask(Bitmap** mask, USHORT width, USHORT height)
{
	Errcode err;
	Rasthdr bmspec;

	copy_rasthdr(vb.pencel, &bmspec);
	bmspec.pdepth = 1; /* only one plane wanted */

	if (width) {
		bmspec.width = width;
	}
	if (height) {
		bmspec.height = height;
	}

	if ((err = pj_alloc_bitmap(&bmspec, mask)) < 0) {
		*mask = NULL;
		return (softerr(err, "mask_alloc"));
	}
	return (0);
}

void free_the_mask(void)
{
	pj_rast_free((Raster*)mask_rast);
	mask_rast = NULL;
}

int alloc_the_mask(void)
{
	return (alloc_mask(&mask_rast, 0, 0));
}

/* Free up old PJ mask plane and  allocate a new,  empty one */
static int newmask(void)
{
	Errcode err;
	free_the_mask();
	if ((err = alloc_the_mask()) >= 0) {
		pj_clear_rast(mask_rast);
	}
	return (err);
}

int save_the_mask(char* name)
{
	/* note even though mask has no cmap save pic will work since
	 * save_colors is FALSE */

	if (mask_rast != NULL) {
		return (save_pic(name, (Rcel*)mask_rast, 0, false));
	}
	return (Err_nogood);
}

/* Load a mask file.  The old mask is replaced only if the load works. */
int load_the_mask(char* name)
{
	Errcode err;
	Bitmap* mask;

	/* note even though mask has no cmap save pic will work since
	 * load_colors is FALSE */

	if ((err = alloc_mask(&mask, 0, 0)) < 0) {
		return (err);
	}
	pj_clear_rast(mask);
	if ((err = load_pic(name, (Rcel*)mask, 0, false)) < 0) {
		free_mask(mask);
		return (err);
	}
	free_the_mask();
	mask_rast = mask;
	return (err);
}

Errcode load_mask_undoable(char* name)
{
	bool pushed = undo_push(UNDO_MASK) == Success;
	Errcode err = load_the_mask(name);

	if (err < Success && pushed) {
		undo_pop();
	}
	return err;
}

void qcreate_mask(void)
{
	if (vs.make_mask) {
		vs.make_mask = 0;
		return;
	}
	undo_push(UNDO_MASK); /* before make_mask changes: undo returns it */
	vs.make_mask = 1;
	if (newmask() >= 0) {
		vs.use_mask = 0;
	}
}

static bool tog_mask(void)
{
	vs.use_mask = !vs.use_mask;
	if (vs.use_mask) {
		vs.make_mask = 0;
		if (mask_rast == NULL) {
			vs.use_mask = 0;
			return (0);
		}
	}
	do_rmode_redraw(RSTAT_MASK);
	return (1);
}

void mb_toggle_mask(Button* b)
{
	tog_mask();
	draw_button(b);
}

static Errcode paste1_mask(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	Errcode err;
	(void)data;
	(void)ix;
	(void)intween;
	(void)scale;
	(void)aa;

	if (mask_rast == NULL) {
		return (Err_nogood);
	}

	set_full_gradrect();
	if ((err = make_render_cashes()) >= 0) {
		render_mask_blit(mask_rast->bm.bp[0], mask_rast->bm.bpr, 0, 0, vb.pencel, 0, 0,
						 mask_rast->width, mask_rast->height);
		free_render_cashes();
	}
	return (err);
}

/* The mask's dots inside the zoom window's source rectangle, in color. */
static void zoom_mask(Pixel color)
{
	UBYTE* row;
	Coor x, y, x1, y1;

	if (!(vs.zoom_open && vl.zoomwndo)) {
		return;
	}
	x1 = vl.zrect.x + vl.zrect.width;
	y1 = vl.zrect.y + vl.zrect.height;
	if (x1 > mask_rast->width) {
		x1 = mask_rast->width;
	}
	if (y1 > mask_rast->height) {
		y1 = mask_rast->height;
	}
	for (y = vl.zrect.y; y < y1; y++) {
		row = mask_rast->bm.bp[0] + (LONG)y * mask_rast->bm.bpr;
		for (x = vl.zrect.x; x < x1; x++) {
			if (row[x >> 3] & (0x80 >> (x & 7))) {
				upd_zoom_dot(color, x, y);
			}
		}
	}
}

/* Show the mask over the picture in menu colour color: UI-class pixels,
 * so the picture's palette entry at that index is left alone. */
static void blitmask(Pixel color)
{
	zoom_it();
	pj_class_push(PJ_CLASS_UI);
	pj_mask1blit(mask_rast->bm.bp[0], mask_rast->bm.bpr, 0, 0, vb.pencel, 0, 0, mask_rast->width,
				 mask_rast->height, color);
	zoom_mask(color);
	pj_class_pop();
}

void qshow_mask(void)
{
	Errcode err;
	int twocolor;
	Cmap* cmap;
	Rgb3* white;

	if (mask_rast == NULL) {
		return;
	}

	if ((err = pj_cmap_alloc(&cmap, vb.pencel->cmap->num_colors)) < Success) {
		errline(err, NULL);
		return;
	}

	white = &vb.screen->mc_ideals[MC_WHITE];

	save_undo();
	hide_mouse();

	/* build a little cmap with all colors white; the mask is drawn in menu
	 * grey, which the picture's colours do not change */

	stuff_cmap(cmap, white);
	blitmask(sgrey);

	/* on pen clicks toggle cmaps to reveal of hide the picture around the
	 * mask right click or key breaks loop */

	twocolor = true;
	for (;;) {
		if (twocolor) {
			pj_cmap_load(vb.pencel, cmap);
		} else {
			pj_cmap_load(vb.pencel, vb.pencel->cmap);
		}

		wait_click();
		if (!JSTHIT(MBPEN)) {
			break;
		}
		twocolor = !twocolor;
	}
	pj_cmap_free(cmap);
	zoom_unundo();
	pj_cmap_load(vb.pencel, vb.pencel->cmap);
	show_mouse();
}

/* this assumes the mask is the same dimension as the vb.pencel */
/* Build the mask from the picture (everything but ink 0); undoable. */
bool mask_grab_picture(void)
{
	UBYTE* hline;
	UBYTE* hbyte;
	int numpix;
	SHORT liney;
	UBYTE mbit;
	UBYTE mbits;
	UBYTE* mbyte;
	UBYTE* mplane;

	undo_push(UNDO_MASK);
	if (newmask() < 0) {
		return false;
	}

	if ((hline = pj_malloc(vb.pencel->width)) == NULL) {
		goto error;
	}

	mplane = mask_rast->bm.bp[0];

	for (liney = 0; liney < vb.pencel->height; ++liney) {
		pj__get_hseg(vb.pencel, hline, 0, liney, vb.pencel->width);
		mbit = 0x80;
		mbits = 0;
		mbyte = mplane;
		mplane += mask_rast->bm.bpr;
		hbyte = hline;

		for (numpix = vb.pencel->width; numpix > 0; --numpix) {
			if (*hbyte++ != vs.inks[0]) {
				mbits |= mbit;
			}

			if ((mbit >>= 1) == 0) {
				*mbyte++ = mbits;
				mbits = 0;
				mbit = 0x80;
			}
		}
	}
	pj_free(hline);
	return true;
error:
	free_the_mask();
	return false;
}

static void qgrab_mask(void)
{
	if (mask_grab_picture()) {
		qshow_mask();
	}
}

void qdelete_mask(void)
{
	undo_push(UNDO_MASK);
	free_the_mask();
	set_trd_maxmem();
	vs.make_mask = vs.use_mask = 0;
}

static void do_qfunc(void (*gfunc)(void), bool keep_undo)
{
	Rcel_save undosave;

	if (keep_undo) {
		if (report_temp_save_rcel(&undosave, undof) < Success) {
			return;
		}
	}
	(*gfunc)();
	if (keep_undo) {
		report_temp_restore_rcel(&undosave, undof);
	}
}

void mask_invert(void)
{
	undo_push(UNDO_MASK);
	pj_xor_rect(mask_rast, 1, /* xor plane [0] or mask with color 1 */
				0, 0, mask_rast->width, mask_rast->height);
}

static void qinvert_mask(void)
{
	mask_invert();
	qshow_mask();
}

static void do_qmask(bool keep_undo)
{
	int choice;
	USHORT mdis[9];

	hide_mp();
	flx_clear_olays();

	for (;;) {
		/* set up asterisks and disables */
		clear_mem(mdis, sizeof(mdis));

		if (mask_rast == NULL) {
			mdis[0] = mdis[3] = mdis[4] = mdis[5] = mdis[6] = QCF_DISABLED;
		}
		if (keep_undo || flxtime_data.draw_overlays != NULL) {
			mdis[5] |= QCF_DISABLED; /* no pasting !! */
		}
		if (vs.use_mask) {
			mdis[0] |= QCF_ASTERISK;
		}
		if (vs.make_mask) {
			mdis[1] |= QCF_ASTERISK;
		}
		choice = soft_qchoice(mdis, "mask");
		switch (choice) {
			case 0:
				tog_mask();
				break;
			case 1:
				qcreate_mask();
				break;
			case 2:
				do_qfunc(qgrab_mask, keep_undo);
				break;
			case 3:
				do_qfunc(qinvert_mask, keep_undo);
				break;
			case 4:
				do_qfunc(qshow_mask, keep_undo);
				break;
			case 5:
				uzauto(paste1_mask, NULL);
				break;
			case 6:
				if (soft_yes_no_box("mask_del")) {
					qdelete_mask();
				}
				break;
			case 7:
				go_files(FTP_MASK);
				break;
			default:
				goto OUT;
		}
	}
OUT:
	flx_draw_olays();
	show_mp();
}

void qmask(void)
{
	/* this is a kludge. all the things that
	 * use overlays also need the undo buffer and pasting or altering the
	 * undo will make it out of sync */

	do_qmask(flxtime_data.draw_overlays != NULL);
}

void qmask_keep_undo(void)
{
	do_qmask(true);
}
