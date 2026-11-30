/* overlay.c - handle requests off the "composite..." menu.  Stuff to
   mix two FLICS onto the same screen and eventually same file.  */

#include "commonst.h"
#include "errcodes.h"
#include "flx.h"
#include "inks.h"
#include "jimk.h"
#include "pj_sdl.h"
#include "render.h"
#include "softmenu.h"
#include "undo_redo/undo_redo.h"
#include "zoom.h"
#include <string.h>

static void load_overlay(int how);
static int load_fli_overlay(char* title, int how);

/* The user has accepted the overlay: record the flic as it was before the
 * first frame is written. */
void overlay_commit_undo(void)
{
	undo_push(UNDO_TIME_SEGMENT);
}

/* Make the colours of the overlay fit the current picture.  On the first
 * frame the pending edits are flushed to the flic first, so the undo snapshot
 * taken at commit sees the frame as it was before the colour fit. */
void overlay_fit_cmap(int frame, int fit_option, Cmap* loadcmap, Cmap* cmap)
{
	switch (fit_option) {
		case 0: /* both are same.  yea! */
		case 2: /* keep current */
		case 4: /* No Fit */
			pj_cmap_copy(vb.pencel->cmap, cmap);
			break;
		case 3: /*use overlay cmap */
		case 1: /* compromise cmap */
			if (frame == 0) {
				scrub_cur_frame();
			}
			if (fit_option == 3) {
				pj_cmap_copy(loadcmap, cmap);
			} else {
				compromise_cmap(vb.pencel->cmap, loadcmap, cmap);
			}
			cfit_rcel(vb.pencel, cmap);
			pj_cmap_copy(cmap, vb.pencel->cmap);
			see_cmap();
			break;
	}
}

void qload_overlay(void)
{
	int how;

	how = soft_qchoice(NULL, "!%s", "composit_mu", vl.ink->ot.name);

	if (how >= 0) {
		unzoom();
		push_inks();
		ink_push_cel();
		load_overlay(how);
		ink_pop_cel();
		pop_inks();
		rezoom();
	}
}

static char* overl_msgs[3] = {
	"load_comp_over",
	"load_comp_under",
	"load_comp_cross",
};

static void load_overlay(int how)
{
	char* title;
	SHORT ounder;
	char sbuf[50];
	char patterns[32];
	char filter_name[32];
	Vset_path cpath;

	vset_get_pathinfo(FLI_PATH, &cpath);

	if (pj_dialog_suffi_to_patterns(".FLC;.CEL;.FLI", patterns, sizeof(patterns)) < Success
		|| pj_dialog_filter_name(".FLC;.CEL;.FLI", filter_name, sizeof(filter_name)) < Success) {
		return;
	}
	title = pj_dialog_file(PJ_DIALOG_OPEN, stack_string(overl_msgs[how], sbuf), ok_str,
						   filter_name, patterns, cpath.path);
	if (title != NULL && strlen(title) < sizeof(cpath.path)) {
		strcpy(cpath.path, title);
		title = cpath.path;
	} else {
		title = NULL;
	}

	if (title != NULL) {
		ounder = vs.render_under;
		if (how == 1) /* underlay */
		{
			how = 0;
			vs.render_under = 1;
		} else {
			vs.render_under = 0;
		}
		draw_flibord();
		load_fli_overlay(title, how);
		vs.render_under = ounder;
	}
}

static int may_cfit_blit_cel(Rcel* cel, int fit)
{
	Tcolxldat txd;
	Pixel fitab[256];

	txd.tcolor = vs.inks[0];

	if (fit == 0 || fit == 4 || fit == 3) {
		txd.xlat = NULL;
	} else {
		fitting_ctable(cel->cmap->ctab, vb.pencel->cmap->ctab, fitab);
		txd.xlat = fitab;
	}
	return (rblit_cel(cel, &txd));
}

typedef struct abtdat {
	int* frame;
	USHORT* totframes;
} Vabortdat;

static bool olay_abort_verify(void* vabortdat)
{
	Vabortdat* vd = vabortdat;
	return (soft_yes_no_box("!%d%d", "olay_abort", *vd->frame + 1, *vd->totframes));
}

/* returns ecode if can't do. This reports errors.*/
static int load_fli_overlay(char* title, int how)
{
	Errcode err;
	Rcel* loadcel = NULL;
	Cmap* cmap = NULL;
	int usr_fit = 0; /* start off not knowing how to fit colors */
	Flifile flif;
	int i = 0;
	int fit_option;
	int fcount;
	Vabortdat vd;
	bool overlay_fit;

	clear_struct(&flif);

	vd.totframes = &flif.hdr.frame_count;
	vd.frame = &i;
	set_abort_verify(olay_abort_verify, &vd);

	if ((err = save_pic(screen_name, vb.pencel, 0, true)) < 0) {
		goto error;
	}

	err = pj_fli_open(title, &flif, XREADONLY);
	if (err < Success) {
		goto error;
	}

	/* allocate fli size cel to hold fli frame(s) */
	if ((err = valloc_ramcel(&loadcel, flif.hdr.width, flif.hdr.height)) < 0) {
		goto error;
	}
	if ((err = pj_cmap_alloc(&cmap, COLORS)) < Success) {
		goto error;
	}
	if ((err = pj_fli_seek_first(&flif)) < 0) {
		goto error;
	}

	for (i = 0; i < flif.hdr.frame_count; i++) {
		if (i != 0 && vs.frame_ix == 0) {
			if (soft_qchoice(NULL, "comp_past") != 0) {
				goto aborted;
			}
		}
		if ((err = pj_fli_read_next(title, &flif, loadcel, 0)) < 0) {
			goto error;
		}
		if (!cmaps_same(loadcel->cmap, vb.pencel->cmap)) {
			if (!usr_fit) {
				if ((usr_fit = 1 + soft_qchoice(NULL, "comp_cmap")) <= 0) {
					goto aborted;
				}
			}
			fit_option = usr_fit;
		} else {
			fit_option = 0;
		}

		overlay_fit_cmap(i, fit_option, loadcel->cmap, cmap);

		if (i == 0) /* let user position first frame */
		{
			save_undo();
			switch (fit_option) /* figure out whether to fit cel to display
								 * for user to position. */
			{
				case 0: /* both are same.  yea! */
				case 3: /*use overlay cmap */
				case 4: /* No Fit */
					overlay_fit = false;
					break;
				case 1: /* compromise cmap */
				case 2: /* keep current */
					overlay_fit = true;
					break;
			}
			move_rcel(loadcel, overlay_fit, false);

			if (!soft_yes_no_box("olay_start")) {
				load_pic(screen_name, vb.pencel, 0, true);
				goto aborted;
			}
			/* we're committed now */
			pj_delete(screen_name);
			overlay_commit_undo();
			dirties();
		}
		switch (how) {
			case 0: /* over/under */
				if (i != 0) {
					save_undo();
				}
				if ((err = may_cfit_blit_cel(loadcel, fit_option)) < 0) {
					goto error;
				}
				break;
			case 2: /* crossfade */
				if ((fcount = flif.hdr.frame_count - 1) == 0) {
					fcount = 1;
				}
				pj_rcel_copy(vb.pencel, undof);
				if ((err = transpblit(loadcel, 0, false,
									  (i * (long)100 + flif.hdr.frame_count / 2) / fcount)) <
					Success) {
					goto error;
				}
				break;
		}
		if ((err = sub_cur_frame()) < Success) {
			goto error;
		}
		if (poll_abort() < Success) {
			goto aborted;
		}
		vs.frame_ix++;
		check_loop();
		if ((err = unfli(vb.pencel, vs.frame_ix, 1)) < 0) {
			goto error;
		}
	}
	err = 0;
	goto OUT;

aborted:
	err = Err_abort;
error:
	err = softerr(err, "!%s", "comp_load", title);
OUT:
	pj_cmap_free(cmap);
	pj_rcel_free(loadcel);
	pj_fli_close(&flif);
	set_abort_verify(NULL, NULL);
	return err;
}
