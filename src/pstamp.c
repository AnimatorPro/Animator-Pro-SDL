/* pstamp.c - routine to read the first frame of a FLIC into a buffer
   1/5 the size of a screen.  (4 out of 5 lines are discarded here).
   Then do an x dimension shrink by 5 and put result on screen somewhere.
   */

#include "jimk.h"
#include "browse.h"
#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "rastcomp.h"
#include "tagrast.h"
#include "unchunk.h"

#pragma pack(push, 1)

typedef struct frame_rec {
	Fli_frame ff;
	Pstamp_chunk ps;
} Frame_rec;

#pragma pack(pop)
STATIC_ASSERT(pstamp, sizeof(Frame_rec) == 34);

bool pj_frame_has_pstamp(Fli_frame* frame)
{
	return (frame[1].type == FLI_PSTAMP);
}
static int shrink_uncompfli(Rcel* f, Chunk_id* chunk, int count, int sw, int sh, int dw, int dh,
							bool do_colors)

/* returns compression type of frame found and decompressed. does not do
 * anything for a FLI_COLOR_0 record */
{
	int type = 0;

	while (count-- > 0) {
		switch (chunk->type) {
			case FLI_COLOR:
				if (do_colors) {
					pj_fcuncomp64((const UBYTE*)(chunk + 1), f->cmap->ctab);
				}
				break;
			case FLI_COLOR256:
				if (do_colors) {
					pj_fcuncomp((const UBYTE*)(chunk + 1), f->cmap->ctab);
				}
				break;
				/*		case FPS_BRUN: note value is FPS_BRUN */
			case FLI_BRUN: {
				type = chunk->type;
				pj_unbrun_scale_rect(f, chunk + 1, sw, sh, 0, 0, dw, dh);
				break;
			}
				/*		case FPS_COPY: note value is FLI_COPY */
			case FLI_COPY: {
				Bytemap bm;
				Rasthdr spec;

				type = chunk->type;
				spec.width = sw;
				spec.height = sh;
				spec.pdepth = 8;

				pj_build_bytemap(&spec, (Raster*)&bm, (UBYTE*)(chunk + 1));
				pj_scale_blit(&bm, 0, 0, sw, sh, f, 0, 0, dw, dh, NULL);
				break;
			}
			case FLI_COLOR_0: /* note that this does nothing but set type */
				type = chunk->type;
			default:
				break;
		}
		chunk = (Chunk_id*)OPTR(chunk, chunk->size);
	}
	return (type);
}

static Errcode get_fli_pstamp(Rcel* pscel, Flifile* flif, SHORT stampw, SHORT stamph, int clear)

/* reads in pstamp or fli first frame and puts inmage into "pscel" at
 * 0,0,stampw,stamph it will use the pscels cmap to read the cmap of the
 * fli into for making a translation table.  A stored stamp smaller than
 * stampw x stamph is not used: the frame is shrunk instead, so the stamp
 * is as sharp as its size allows.  With clear >= 0 the frame is always
 * shrunk and its pixels of colour clear become PSTAMP_CLEAR. */
{
	Errcode err;
	UBYTE tctab[256];
	UBYTE* xlat;
	LONG size;
	bool has_pstamp, use_frame, own_xlat;
	int ctype;

	/* first chunck struct for fli frame record */
	Frame_rec frec;
	Frame_rec* psframe;

	psframe = &frec;

	if ((size = flif->hdr.frame2_oset - flif->hdr.frame1_oset) > sizeof(frec)) {
		size = sizeof(frec);
	}

	err = xffreadoset(flif->xf, &frec, flif->hdr.frame1_oset, size);
	if (err < Success) {
		goto error;
	}

	if (frec.ff.type != FCID_FRAME) {
		err = Err_bad_magic;
		goto error;
	}

	/* figure out what size to read in */

	has_pstamp = frec.ps.type == FLI_PSTAMP && clear < 0;

	/* the stored stamp, when there is one at least as big as the stamp */
	use_frame = !(has_pstamp && frec.ps.data.type != FPS_XLAT256 && frec.ps.width >= stampw &&
				  frec.ps.height >= stamph);

	/* the stored translation table for the frame */
	own_xlat = !(has_pstamp && frec.ps.data.type == FPS_XLAT256);

	if (use_frame) {
		size = frec.ff.size;
	} else {
		size = sizeof(frec.ff) + frec.ps.size;
	}

	/* If bigger than what we read alloc a big buffer and read the thing */

	if (size > sizeof(frec)) {
		if ((psframe = pj_malloc(size)) == NULL) {
			err = Err_no_memory;
			goto error;
		}
		*psframe = frec;

		err = xffread(flif->xf, psframe + 1, size - sizeof(*psframe));
		if (err < Success) {
			goto error;
		}
	}

	/* if not a pstamp record or just a translation table we need the actual
	 * first frame chunk */

	if (use_frame) {
		ctype = shrink_uncompfli(pscel, (Chunk_id*)&(psframe->ps), frec.ff.chunks, flif->hdr.width,
								 flif->hdr.height, stampw, stamph, own_xlat);

		if (own_xlat) /* if we don't have a translation record, make one */
		{
			/* only one color needed for a one color frame */

			pj_make_pstamp_xlat(pscel->cmap->ctab, tctab, ctype == FLI_COLOR_0 ? 1 : COLORS);
			if (clear >= 0 && clear < COLORS) {
				tctab[clear] = PSTAMP_CLEAR;
			}

			xlat = tctab;
		} else /* just set the pointer */
		{
			xlat = (UBYTE*)(psframe + 1);
		}

		/* color 0 needs only simple treatment */

		if (ctype == FLI_COLOR_0) {
			pj_set_rast(pscel, xlat[0]);
		} else {
			xlat_rast(pscel, xlat, 1);
		}
	} else /* we have a pstamp record, no transltion needed only one chunk */
	{
		if ((err = shrink_uncompfli(pscel, (Chunk_id*)&(psframe->ps.data), 1, frec.ps.width,
									frec.ps.height, stampw, stamph, false)) < Success) {
			goto error;
		}
	}


	err = Success;

error:

	if (psframe != &frec) {
		pj_gentle_free(psframe);
	}

	return (err);
}

/* Function: get_pic_pstamp
 *
 *  This is here to handle the old obsolete animator 1.0 cel type files.
 */
static Errcode get_pic_pstamp(Rcel* smallcel, XFILE* xf, Pic_header* pic, SHORT stampw,
							  SHORT stamph, int clear)
{
	Errcode err;
	Rcel* pcel;
	UBYTE xlat[256];

	if ((err = valloc_ramcel(&pcel, pic->width, pic->height)) < Success) {
		goto error;
	}

	err = pj_read_picbody(xf, pic, (Raster*)pcel, pcel->cmap);
	if (err < Success) {
		goto error;
	}

	pj_scale_blit(pcel, 0, 0, pic->width, pic->height, smallcel, 0, 0, stampw, stamph, NULL);

	pj_make_pstamp_xlat(pcel->cmap->ctab, xlat, COLORS);
	if (clear >= 0 && clear < COLORS) {
		xlat[clear] = PSTAMP_CLEAR;
	}
	xlat_rast(smallcel, xlat, 1);
	err = Success;
error:
	pj_rcel_free(pcel);
	return (err);
}

/* The colour an Animator Pro cel's flic is clear in: its cel chunk's
 * tcolor, 0 without one. */
static int cel_clear_colour(Flifile* flif)
{
	Chunkparse_data pd;
	Celdata cd;

	init_chunkparse(&pd, flif->xf, FCID_PREFIX, sizeof(Fli_head), 0, 0);
	while (get_next_chunk(&pd)) {
		if (pd.type == FP_CELDATA && pd.fchunk.size == sizeof(Celdata)) {
			if (read_parsed_chunk(&pd, &cd, -1) >= Success && cd.tcolor >= 0 &&
				cd.tcolor < COLORS) {
				return cd.tcolor;
			}
			break;
		}
	}
	return 0;
}

Errcode make_postage_stamp(const char* name, USHORT width, USHORT height, bool cel, Rcel** stamp)
{
	Errcode err;
	XFILE* xf = NULL;

	union picfile {
		Flifile flif;
		Pic_header pic;
	} pf;

	bool isafli;
	SHORT stampw, stamph;
	Rcel* ramcel = NULL;
	int clear = -1;

	*stamp = NULL;
	if (width == 0 || height == 0) {
		return Err_bad_input;
	}
	err = pj_fli_open((char*)name, &pf.flif, XREADONLY);
	if (err >= Success) {
		isafli = true;
		stampw = pf.flif.hdr.width;
		stamph = pf.flif.hdr.height;
		if (cel) {
			clear = cel_clear_colour(&pf.flif);
		}
	} else {
		isafli = false;

		err = xffopen(name, &xf, XREADONLY);
		if (err < Success) {
			return err;
		}

		/* note we return error for fli open above on failure */
		if (pj_read_pichead(xf, &pf.pic) < Success) {
			goto error;
		}

		stampw = pf.pic.width;
		stamph = pf.pic.height;
		if (cel) {
			clear = 0;
		}
	}
	if (stampw <= 0 || stamph <= 0) {
		err = Err_corrupted;
		goto error;
	}

	pj_get_stampsize(width, height, stampw, stamph, &stampw, &stamph);

	if ((err = valloc_ramcel(&ramcel, stampw, stamph)) < Success) {
		goto error;
	}

	if (isafli) {
		err = get_fli_pstamp(ramcel, &pf.flif, stampw, stamph, clear);
	} else {
		err = get_pic_pstamp(ramcel, xf, &pf.pic, stampw, stamph, clear);
	}

	if (err < Success) {
		goto error;
	}
	*stamp = ramcel;
	ramcel = NULL;

error:
	if (isafli) {
		pj_fli_close(&pf.flif);
	} else {
		xffclose(&xf);
	}

	pj_rcel_free(ramcel);
	return err;
}

Errcode postage_stamp(Raster* r, char* name, SHORT x, SHORT y, USHORT width, USHORT height,
					  Rectangle* actual)
{
	Errcode err;
	Rcel* stamp;

	if ((err = make_postage_stamp(name, width, height, false, &stamp)) < Success) {
		return err;
	}
	stamp->x = x + ((width - stamp->width) >> 1);
	stamp->y = y + ((height - stamp->height) >> 1);

	/* The stamp is picture colours, also when r is a menu. */
	pj_class_push(PJ_CLASS_PIC);
	pj_blitrect(stamp, 0, 0, r, stamp->x, stamp->y, stamp->width, stamp->height);
	pj_class_pop();

	if (actual) {
		copy_rectfields(stamp, actual);
	}
	pj_rcel_free(stamp);
	return Success;
}
