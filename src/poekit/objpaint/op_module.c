/* op_module.c - objpaint.poe: the module descriptor, the "OBJ Painter"
 * library and the hookup to the script mode's native view service.
 *
 * initialize runs when the script that loads the module is compiled, before
 * main and so before any script-mode session; the view service exists only
 * while a session is open.  initialize therefore only keeps the
 * PocoModuleHost, and ObjViewAttach() (called from the script's mode_enter)
 * asks for the service and registers the ops table.  The host forgets the
 * ops when the session ends; cleanup withdraws them if a session is somehow
 * still open when the module goes away.
 *
 * The builtins load a model (op_obj.c) and move its textures in and out of
 * the FLIC's frames (op_texture.c): one frame per texture, all of one size.
 *
 * The view ops draw the texture view and the 3D view (op_view.c,
 * op_raster.c), give the brush ring's footprint, and the 3D view's index
 * image, a stroke's paint mask and its bake, the index under a pixel for
 * a colour pick and the pixels per texel for the texel-size brush
 * (op_paint.c).  They are plain C and never call into Poco. */
#include "op_module.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "errcodes.h"
#include "op_camera.h"
#include "op_file.h"
#include "op_model.h"
#include "op_paint.h"
#include "op_view.h"
#include "rastcall.h"
#include "smode.h"

/* One module image serves one VM at a time: the script that loaded it. */
static struct {
	const PocoModuleHost* host; /* valid from initialize until cleanup */
	bool attached;              /* our ops were registered with the service */
	OpModel model;              /* the loaded model, empty when there is none */
	OpView view;                /* the active texture and the view options */
	OpRaster raster;            /* the 3D view's buffers */
} op_mod;

struct OpModel* op_module_model(void)
{
	return &op_mod.model;
}

struct OpView* op_module_view(void)
{
	return &op_mod.view;
}

/*----------------------------------------------------------------------------
 * View ops
 *
 * render, texture_changed, frame_changed and brush_footprint keep, draw
 * and read the views (op_view.c); render_index, stroke_begin and
 * stroke_bake make the index image and the paint mask and bake a stroke,
 * pick_index and pixels_per_texel read the 3D view's last render
 * (op_paint.c).
 *--------------------------------------------------------------------------*/

static void op_render(void* ud, int view, int kind, const AniModeDirect* out,
					  const AniModeTexXform* tx, unsigned flags)
{
	(void)ud;
	(void)view;
	op_view_render(&op_mod.view, &op_mod.model, kind, out, tx, flags);
}

static void op_render_index(void* ud, int view, Rcel* target, Pixel fill)
{
	(void)ud;
	if (view != SMODE_VIEW_PROXY) {
		if (target != NULL) {
			pj_set_rast(target, fill);
		}
		return;
	}
	op_view_flush(&op_mod.view, &op_mod.model);
	op_paint_render_index(&op_mod.view, &op_mod.model, target, fill);
}

static bool op_stroke_begin(void* ud, int x, int y, Bitmap* paint_mask)
{
	(void)ud;
	return op_paint_stroke_begin(&op_mod.view, &op_mod.model, x, y, paint_mask);
}

static int op_stroke_bake(void* ud, Rcel* before, Rcel* after, const Rectangle* rect, Rcel* texture,
						  Bitmap* user_mask, unsigned flags)
{
	(void)ud;
	op_view_flush(&op_mod.view, &op_mod.model);
	return op_paint_stroke_bake(&op_mod.view, &op_mod.model, before, after, rect, texture,
								user_mask, flags);
}

static int op_pick_index(void* ud, int view, int x, int y)
{
	(void)ud;
	if (view != SMODE_VIEW_PROXY) {
		return -1;
	}
	op_view_flush(&op_mod.view, &op_mod.model);
	return op_paint_pick_index(&op_mod.view, &op_mod.model, x, y);
}

static double op_pixels_per_texel(void* ud, int view, int x, int y)
{
	(void)ud;
	if (view != SMODE_VIEW_PROXY) {
		return 0.0;
	}
	return op_paint_pixels_per_texel(&op_mod.view, &op_mod.model, x, y);
}

static int op_brush_footprint(void* ud, int view, int x, int y, const UBYTE* brush, int bw, int bh,
							  int cx, int cy, Short_xy* out, int capacity)
{
	(void)ud;
	if (view != SMODE_VIEW_PROXY) {
		return 0;
	}
	return op_view_brush_footprint(&op_mod.view, &op_mod.model, x, y, brush, bw, bh, cx, cy, out,
								   capacity);
}

static void op_texture_changed(void* ud, Rcel* texture, const Rectangle* rect)
{
	(void)ud;
	op_view_texture_changed(&op_mod.view, texture, rect);
}

static void op_frame_changed(void* ud, int frame_ix, const Cmap* cmap)
{
	(void)ud;
	op_view_frame_changed(&op_mod.view, &op_mod.model, frame_ix, cmap);
}

static const AniModeViewOps op_view_ops = {
	op_render,          op_render_index,    op_stroke_begin,  op_stroke_bake,      op_pick_index,
	op_brush_footprint, op_texture_changed, op_frame_changed, op_pixels_per_texel,
};

/* The view service, NULL when no session is open (or there is no host). */
static const AniModeViewService* view_service(void)
{
	const AniModeViewService* svc;

	if (op_mod.host == NULL || op_mod.host->get_service == NULL) {
		return NULL;
	}
	svc = (const AniModeViewService*)op_mod.host->get_service(
		op_mod.host, SMODE_VIEW_SERVICE_NAME, SMODE_VIEW_SERVICE_ABI);
	if (svc == NULL || svc->abi_version != SMODE_VIEW_SERVICE_ABI || svc->set_ops == NULL) {
		return NULL;
	}
	return svc;
}

/*----------------------------------------------------------------------------
 * Builtins
 *--------------------------------------------------------------------------*/

/* int ObjModuleVersion(void); */
static int obj_module_version(void)
{
	return OBJPAINT_MODULE_VERSION;
}

/* int ObjProbePixel(Screen *s, int x, int y);  -1 for no screen. */
static int obj_probe_pixel(void* screen, int x, int y)
{
	if (screen == NULL) {
		return -1;
	}
	return (int)pj_get_dot((Raster*)screen, x, y);
}

/* Boolean ObjViewAttach(void);  Register the view ops with the service.
 * TRUE if they are registered; FALSE with no session open, which is not an
 * error: the module works without views. */
static int obj_view_attach(void)
{
	const AniModeViewService* svc = view_service();

	if (svc == NULL) {
		return 0;
	}
	/* the host reports the whole pencel and the frame after set_ops */
	op_mod.view.pending_src = NULL;
	op_mod.view.active = -1;
	if (svc->set_ops(&op_view_ops, &op_mod) < Success) {
		return 0;
	}
	op_mod.attached = true;
	return 1;
}

/*----------------------------------------------------------------------------
 * Model and texture builtins
 *
 * The model lives in the module from ObjLoad until ObjFree, the next ObjLoad
 * or cleanup.  A frame is a Screen: an Rcel, pixels through the raster calls
 * and its palette in cmap.  Writing a frame is like any drawing builtin: the
 * script marks it dirty (PicDirtied, ModeInvalidate) and, inside a session,
 * takes the undo step first (ModeUndoStep).
 *--------------------------------------------------------------------------*/

static OpModel* model(void)
{
	return &op_mod.model;
}

/* Copy s into buf of size bytes, cut short if need be. */
static Errcode copy_out(const char* s, char* buf, int size)
{
	size_t n;

	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	n = strlen(s);
	if (n > (size_t)size - 1) {
		n = (size_t)size - 1;
	}
	memcpy(buf, s, n);
	buf[n] = '\0';
	return Success;
}

static bool texture_ix_ok(int ix)
{
	return ix >= 0 && ix < model()->texture_count;
}

/* ErrCode ObjLoad(char *path);  The OBJ and its MTLs, replacing any model;
 * then each texture's size from its file.  Err_no_file, Err_read,
 * Err_too_big, Err_no_memory; Err_format for a model with no faces,
 * Err_wrong_type for one with no UVs.  ObjWarning has the rest. */
static int obj_load(char* path)
{
	OpModel* m = model();
	Errcode err;

	op_view_set_active_part(&op_mod.view, m, OBJ_PART_GROUP, -1);
	if (path == NULL) {
		op_model_free(m);
		return Err_bad_input;
	}
	err = op_model_load(m, path);
	if (err < Success) {
		return m->load_error == OP_LOAD_NO_UVS ? Err_wrong_type : err;
	}
	err = op_model_probe_textures(m);
	if (err < Success) {
		op_model_free(m);
	}
	return err;
}

/* void ObjFree(void); */
static void obj_free(void)
{
	op_view_set_active_part(&op_mod.view, model(), OBJ_PART_GROUP, -1);
	op_model_free(model());
}

/* int ObjWarningCount(void); */
static int obj_warning_count(void)
{
	return op_model_warning_count(model());
}

/* ErrCode ObjWarning(int ix, char *buf, int size); */
static int obj_warning(int ix, char* buf, int size)
{
	const char* w = op_model_warning(model(), ix);

	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	if (w == NULL) {
		buf[0] = '\0';
		return Err_range;
	}
	return copy_out(w, buf, size);
}

/* int ObjPartCount(int kind);  -1 for an unknown kind. */
static int obj_part_count(int kind)
{
	switch (kind) {
		case OBJ_PART_GROUP:
			return model()->part_count;
		case OBJ_PART_MATERIAL:
			return model()->material_count;
		default:
			return -1;
	}
}

/* ErrCode ObjPartName(int kind, int ix, char *buf, int size); */
static int obj_part_name(int kind, int ix, char* buf, int size)
{
	const OpModel* m = model();

	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	buf[0] = '\0';
	if (kind == OBJ_PART_GROUP && ix >= 0 && ix < m->part_count) {
		return copy_out(m->parts[ix].name, buf, size);
	}
	if (kind == OBJ_PART_MATERIAL && ix >= 0 && ix < m->material_count) {
		return copy_out(m->materials[ix].name, buf, size);
	}
	return Err_range;
}

/* int ObjTextureCount(void);  One FLIC frame per texture. */
static int obj_texture_count(void)
{
	return model()->texture_count;
}

/* ErrCode ObjTextureInfo(int ix, char *path, int psize, int *slot, int *w,
 *                        int *h);
 * The texture's file ("" for a blank one), the slot of its first use and its
 * size on disk, which is more than the texture size when it is cropped. */
static int obj_texture_info(int ix, char* path, int psize, int* slot, int* w, int* h)
{
	const OpTexture* tex;
	Errcode err;

	if (path == NULL || psize < 1 || slot == NULL || w == NULL || h == NULL) {
		return Err_bad_input;
	}
	if (!texture_ix_ok(ix)) {
		path[0] = '\0';
		return Err_range;
	}
	tex = &model()->textures[ix];
	err = copy_out(tex->path != NULL ? tex->path : "", path, psize);
	*slot = tex->slot;
	*w = tex->orig_w;
	*h = tex->orig_h;
	return err;
}

/* int ObjTexturePlanSizes(int *w, int *h);
 * The texture size, the least width and least height of the textures (0, 0
 * with none), and how many textures are cropped to it.  The size is then
 * fixed and the island map built at it. */
static int obj_texture_plan_sizes(int* w, int* h)
{
	OpModel* m = model();
	int cropped;
	Errcode err;

	if (w == NULL || h == NULL) {
		return Err_bad_input;
	}
	cropped = op_model_plan_texture_sizes(m, w, h);
	if (*w > 0 && *h > 0) {
		err = op_model_settle_texture_size(m);
		if (err < Success) {
			return err;
		}
		*w = m->tex_w;
		*h = m->tex_h;
	}
	return cropped;
}

/* Boolean ObjTextureIsCropped(int ix); */
static int obj_texture_is_cropped(int ix)
{
	return op_model_texture_is_cropped(model(), ix) ? 1 : 0;
}

/* ErrCode ObjTextureAddFile(char *path);  A model with no textures: the
 * image file becomes every material's map_Kd. */
static int obj_texture_add_file(char* path)
{
	char msg[OP_IMAGE_MSG_SIZE];
	OpModel* m = model();
	Errcode err;

	if (path == NULL) {
		return Err_bad_input;
	}
	msg[0] = '\0';
	err = op_model_add_texture(m, path, 0, 0, msg, sizeof(msg));
	if (err < Success && msg[0] != '\0') {
		op_model_warn(m, "%s", msg);
	}
	return err;
}

/* ErrCode ObjTextureAddBlank(int w, int h);  A model with no textures: a
 * blank w x h texture becomes every material's map_Kd. */
static int obj_texture_add_blank(int w, int h)
{
	return op_model_add_texture(model(), NULL, w, h, NULL, 0);
}

/* Screen size check: the frame must be the texture size. */
static Errcode frame_fits(const Rcel* screen)
{
	const OpModel* m = model();

	if (screen->width != m->tex_w || screen->height != m->tex_h) {
		return Err_wrong_res;
	}
	return Success;
}

/* ErrCode ObjTextureImport(int ix, Screen *dest, int *cmap768, int flags);
 * Decode texture ix, crop it to the texture size and reduce it to 256
 * colours (flags: 1 key alpha to index 0, 2 dither), write the pixels into
 * dest, keep a shadow copy, and return the palette as 768 ints for
 * SetScreenColorMap.  dest must be the texture size (Err_wrong_res); a
 * message about the file is added to the warnings. */
static int obj_texture_import(int ix, void* dest, int* cmap768, int flags)
{
	char msg[OP_IMAGE_MSG_SIZE];
	OpModel* m = model();
	Rcel* screen = (Rcel*)dest;
	OpIndexed out;
	Errcode err;
	int y, i;

	if (screen == NULL || cmap768 == NULL) {
		return Err_bad_input;
	}
	if (!texture_ix_ok(ix)) {
		return Err_range;
	}
	err = op_model_settle_texture_size(m);
	if (err >= Success) {
		err = frame_fits(screen);
	}
	if (err < Success) {
		return err;
	}
	op_indexed_init(&out);
	msg[0] = '\0';
	err = op_model_import_texture(m, ix, flags & (OP_IMPORT_ALPHA | OP_IMPORT_DITHER), &out, msg,
								  sizeof(msg));
	if (msg[0] != '\0') {
		op_model_warn(m, "%s", msg);
	}
	if (err < Success) {
		return err;
	}
	for (y = 0; y < out.h; y++) {
		pj_put_hseg((Raster*)screen, out.pixels + (size_t)y * (size_t)out.w, 0, y, (Ucoor)out.w);
	}
	for (i = 0; i < 256; i++) {
		cmap768[i * 3] = out.pal[i][0];
		cmap768[i * 3 + 1] = out.pal[i][1];
		cmap768[i * 3 + 2] = out.pal[i][2];
	}
	op_indexed_free(&out);
	return Success;
}

/* ErrCode ObjTextureSync(int ix, Screen *src);  Refill texture ix's shadow
 * copy and colours from a frame as painted (resuming a session). */
static int obj_texture_sync(int ix, void* src)
{
	OpModel* m = model();
	Rcel* screen = (Rcel*)src;
	uint8_t pal[256][3];
	uint8_t* px;
	Errcode err;
	int y, i;

	if (screen == NULL || screen->cmap == NULL) {
		return Err_bad_input;
	}
	if (!texture_ix_ok(ix)) {
		return Err_range;
	}
	err = op_model_settle_texture_size(m);
	if (err >= Success) {
		err = frame_fits(screen);
	}
	if (err < Success) {
		return err;
	}
	px = (uint8_t*)malloc((size_t)m->tex_w * (size_t)m->tex_h);
	if (px == NULL) {
		return Err_no_memory;
	}
	for (y = 0; y < m->tex_h; y++) {
		pj_get_hseg((Raster*)screen, px + (size_t)y * (size_t)m->tex_w, 0, y, (Ucoor)m->tex_w);
	}
	memset(pal, 0, sizeof(pal));
	for (i = 0; i < 256 && i < screen->cmap->num_colors; i++) {
		pal[i][0] = screen->cmap->ctab[i].r;
		pal[i][1] = screen->cmap->ctab[i].g;
		pal[i][2] = screen->cmap->ctab[i].b;
	}
	err = op_model_sync_texture(m, ix, px, m->tex_w, m->tex_h, (const uint8_t (*)[3])pal);
	free(px);
	return err;
}

/* Boolean ObjTextureGetAlpha(int ix);  Index 0 is transparent. */
static int obj_texture_get_alpha(int ix)
{
	return texture_ix_ok(ix) && model()->textures[ix].alpha ? 1 : 0;
}

/* void ObjTextureSetAlpha(int ix, Boolean on); */
static void obj_texture_set_alpha(int ix, int on)
{
	if (texture_ix_ok(ix)) {
		model()->textures[ix].alpha = on != 0;
	}
}

/*----------------------------------------------------------------------------
 * Export builtins
 *
 * The script writes each frame with the host's PicSave to a temporary name
 * beside the target and puts it in place with ObjFileReplace, so a failed
 * write never leaves a target half written; then it records the file with
 * ObjTextureSetExportPath and has the MTLs rewritten (op_export.c).  The
 * file builtins take UTF-8 paths on every platform.
 *--------------------------------------------------------------------------*/

/* Copy a path into buf, or nothing (buf "") with Err_too_big when it does
 * not fit: a path is never cut short. */
static Errcode copy_path_out(const char* s, char* buf, int size)
{
	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	if (strlen(s) > (size_t)size - 1) {
		buf[0] = '\0';
		return Err_too_big;
	}
	memcpy(buf, s, strlen(s) + 1);
	return Success;
}

/* ErrCode ObjTextureExportName(int ix, char *dir, char *buf, int size);
 * Where export writes texture ix: dir "" beside its file, else into dir;
 * its own name and format when a writer exists for it, else PNG; never a
 * name another texture uses. */
static int obj_texture_export_name(int ix, char* dir, char* buf, int size)
{
	char* path = NULL;
	Errcode err;

	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	buf[0] = '\0';
	err = op_model_export_name(model(), ix, dir, &path);
	if (err >= Success) {
		err = copy_path_out(path, buf, size);
	}
	free(path);
	return err;
}

/* ErrCode ObjTextureSetExportPath(int ix, char *path);  Where export wrote
 * texture ix; the next ObjMtlRewrite names it. */
static int obj_texture_set_export_path(int ix, char* path)
{
	return op_model_set_export_path(model(), ix, path);
}

/* int ObjMtlTargets(char *dest, char *buf, int size);  The files
 * ObjMtlRewrite(dest) would write, one per line, for the confirmation; how
 * many, or an error. */
static int obj_mtl_targets(char* dest, char* buf, int size)
{
	char* list = NULL;
	Errcode err;

	if (buf == NULL || size < 1) {
		return Err_bad_input;
	}
	buf[0] = '\0';
	err = op_mtl_targets(model(), dest, &list);
	if (err >= Success) {
		Errcode copied = copy_path_out(list, buf, size);

		if (copied < Success) {
			err = copied;
		}
	}
	free(list);
	return err;
}

/* int ObjMtlRewrite(char *dest);  "" in place, a directory, or an MTL path
 * (op_mtl_rewrite); replaces files with no backup.  How many files were
 * written, or an error. */
static int obj_mtl_rewrite(char* dest)
{
	return op_mtl_rewrite(model(), dest);
}

/* ErrCode ObjFileReplace(char *from, char *to);  Rename, replacing to. */
static int obj_file_replace(char* from, char* to)
{
	return op_file_replace(from, to);
}

/* ErrCode ObjFileRemove(char *path); */
static int obj_file_remove(char* path)
{
	return op_file_remove(path);
}

/* Boolean ObjFileExists(char *path);  A file (not a directory) is there. */
static int obj_file_exists(char* path)
{
	return op_file_exists(path) ? 1 : 0;
}

/* void ObjSetOption(int option, double value);  OBJ_OPT_* (op_view.h);
 * an unknown option or a bad value changes nothing.  The script redraws
 * (ModeInvalidate). */
static void obj_set_option(int option, double value)
{
	op_view_set_option(&op_mod.view, option, value);
}

/* double ObjGetOption(int option);  -1 for an unknown option. */
static double obj_get_option(int option)
{
	return op_view_get_option(&op_mod.view, option);
}

/* ErrCode ObjGetState(char *buf, int size);  The view options and the
 * camera as one string (op_view_get_state) for the script to keep between runs. */
static int obj_get_state(char* buf, int size)
{
	return op_view_get_state(&op_mod.view, buf, size);
}

/* ErrCode ObjSetState(char *state);  What ObjGetState gave; unknown words
 * are skipped, a bad value changes nothing (Err_bad_input). */
static int obj_set_state(char* state)
{
	return op_view_set_state(&op_mod.view, state);
}

/* void ObjSetActivePart(int kind, int ix);  Part ix of kind
 * (OBJ_PART_GROUP, OBJ_PART_MATERIAL) is drawn in the highlight wire
 * colour, and alone with isolate on; -1, or a part the model does not
 * have, for none.  Loading or freeing the model sets none.  The script
 * redraws (ModeInvalidate). */
static void obj_set_active_part(int kind, int ix)
{
	op_view_set_active_part(&op_mod.view, model(), kind, ix);
}

/* int ObjPick(int view, int x, int y, int kind);  The part of kind under
 * pixel (x, y) of the 3D view's picture as last rendered (its item
 * buffer): wires and dots are not in it, nor, with isolate on, the other
 * parts.  Kind OBJ_PICK_TEXTURE (2) gives the texture the face there
 * shows, which is its frame, -1 for a face with none.  -1 on the
 * background or for any other view.  x, y are relative
 * to the rendered picture (the service's get_view_rect), which in the
 * split layout starts right of the divider: mode_click's x less 2 there. */
static int obj_pick(int view, int x, int y, int kind)
{
	if (view != SMODE_VIEW_PROXY) {
		return -1;
	}
	return op_view_pick(&op_mod.view, model(), x, y, kind);
}

/*----------------------------------------------------------------------------
 * Camera builtins (op_camera.c)
 *
 * One camera, the proxy view's: a view that is not SMODE_VIEW_PROXY is
 * ignored.  The scene is the whole model's box, a unit box at the origin
 * with no model, turned with the model for Up Axis Y.
 *--------------------------------------------------------------------------*/

static void scene_sphere(OpSphere* s)
{
	op_view_scene_sphere(&op_mod.view, model(), s);
}

/* The view's size from the service, 0 x 0 without one or a session: the
 * rectangle render draws (the split layout's divider left out), so framing
 * fits the aspect the picture has. */
static void view_size(int view, int* w, int* h)
{
	const AniModeViewService* svc = view_service();
	Rectangle r;

	*w = 0;
	*h = 0;
	if (svc != NULL && svc->get_view_rect != NULL) {
		memset(&r, 0, sizeof(r));
		svc->get_view_rect(view, &r);
		*w = r.width;
		*h = r.height;
	}
}

/* void ObjFrame(int view, int kind, int ix);  Fit part ix of kind
 * (OBJ_PART_GROUP, OBJ_PART_MATERIAL), or the whole model for ix -1, in
 * the view, keeping the camera's angles.  A part with no triangles, or one
 * out of range, changes nothing. */
static void obj_frame(int view, int kind, int ix)
{
	const OpModel* m = model();
	OpSphere scene, s;
	int w, h;
	bool ok;

	if (view != SMODE_VIEW_PROXY) {
		return;
	}
	scene_sphere(&scene);
	if (ix == -1) {
		s = scene;
		ok = true;
	} else if (kind == OBJ_PART_GROUP && ix >= 0 && ix < m->part_count &&
			   m->parts[ix].tri_count > 0) {
		ok = op_camera_box_sphere(m->parts[ix].bmin, m->parts[ix].bmax, op_mod.view.up_y, &s);
	} else if (kind == OBJ_PART_MATERIAL && ix >= 0 && ix < m->material_count &&
			   m->materials[ix].tri_count > 0) {
		ok = op_camera_box_sphere(m->materials[ix].bmin, m->materials[ix].bmax, op_mod.view.up_y,
								  &s);
	} else {
		ok = false;
	}
	if (ok) {
		view_size(view, &w, &h);
		op_camera_frame(&op_mod.view.camera, &s, scene.r, w, h);
	}
}

/* void ObjNavBegin(int view, int nav, int x, int y);  OBJ_NAV_ORBIT, PAN or
 * DOLLY from point x, y; the script then calls ObjNavDrag for each mouse
 * sample and ObjNavEnd on release. */
static void obj_nav_begin(int view, int nav, int x, int y)
{
	OpSphere scene;
	int w, h;

	if (view != SMODE_VIEW_PROXY) {
		return;
	}
	scene_sphere(&scene);
	view_size(view, &w, &h);
	op_camera_nav_begin(&op_mod.view.camera, nav, x, y, scene.r, h);
}

/* void ObjNavDrag(int x, int y);  Nothing without ObjNavBegin. */
static void obj_nav_drag(int x, int y)
{
	op_camera_nav_drag(&op_mod.view.camera, x, y);
}

/* void ObjNavEnd(void); */
static void obj_nav_end(void)
{
	op_camera_nav_end(&op_mod.view.camera);
}

/*----------------------------------------------------------------------------
 * Pointer contracts: what each pointer argument must reach
 *--------------------------------------------------------------------------*/

#define NO_PARAM POCO_BINDING_PARAMETER_NONE
#define WRITE POCO_POINTER_PERMISSION_WRITE
#define BYTES POCO_BINDING_SPAN_BYTES

/* A path read as a C string; a buffer of size bytes written, size being the
 * argument after it; single ints and the 768-int palette written. */
static const PocoBindingPointerContract path_spans[] = {
	{0, POCO_POINTER_PERMISSION_READ, 1, POCO_BINDING_SPAN_C_STRING, 0, NO_PARAM, NO_PARAM,
	 NO_PARAM},
};
static const PocoBindingPointerContract warning_spans[] = {
	{1, WRITE, 1, BYTES, 1, 2, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract part_name_spans[] = {
	{2, WRITE, 1, BYTES, 1, 3, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract info_spans[] = {
	{1, WRITE, 1, BYTES, 1, 2, NO_PARAM, NO_PARAM},
	{3, WRITE, 1, BYTES, sizeof(int), NO_PARAM, NO_PARAM, NO_PARAM},
	{4, WRITE, 1, BYTES, sizeof(int), NO_PARAM, NO_PARAM, NO_PARAM},
	{5, WRITE, 1, BYTES, sizeof(int), NO_PARAM, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract plan_spans[] = {
	{0, WRITE, 1, BYTES, sizeof(int), NO_PARAM, NO_PARAM, NO_PARAM},
	{1, WRITE, 1, BYTES, sizeof(int), NO_PARAM, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract ix_path_spans[] = {
	{1, POCO_POINTER_PERMISSION_READ, 1, POCO_BINDING_SPAN_C_STRING, 0, NO_PARAM, NO_PARAM,
	 NO_PARAM},
};
static const PocoBindingPointerContract two_path_spans[] = {
	{0, POCO_POINTER_PERMISSION_READ, 1, POCO_BINDING_SPAN_C_STRING, 0, NO_PARAM, NO_PARAM,
	 NO_PARAM},
	{1, POCO_POINTER_PERMISSION_READ, 1, POCO_BINDING_SPAN_C_STRING, 0, NO_PARAM, NO_PARAM,
	 NO_PARAM},
};
static const PocoBindingPointerContract export_name_spans[] = {
	{1, POCO_POINTER_PERMISSION_READ, 1, POCO_BINDING_SPAN_C_STRING, 0, NO_PARAM, NO_PARAM,
	 NO_PARAM},
	{2, WRITE, 1, BYTES, 1, 3, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract targets_spans[] = {
	{0, POCO_POINTER_PERMISSION_READ, 1, POCO_BINDING_SPAN_C_STRING, 0, NO_PARAM, NO_PARAM,
	 NO_PARAM},
	{1, WRITE, 1, BYTES, 1, 2, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract state_buf_spans[] = {
	{0, WRITE, 1, BYTES, 1, 1, NO_PARAM, NO_PARAM},
};
static const PocoBindingPointerContract import_spans[] = {
	{2, WRITE, 1, BYTES, 768 * sizeof(int), NO_PARAM, NO_PARAM, NO_PARAM},
};

#define SPANS(a) (a), sizeof(a) / sizeof((a)[0])

static const PocoBindingContract path_contract = {SPANS(path_spans), {0}};
static const PocoBindingContract warning_contract = {SPANS(warning_spans), {0}};
static const PocoBindingContract part_name_contract = {SPANS(part_name_spans), {0}};
static const PocoBindingContract info_contract = {SPANS(info_spans), {0}};
static const PocoBindingContract plan_contract = {SPANS(plan_spans), {0}};
static const PocoBindingContract import_contract = {SPANS(import_spans), {0}};
static const PocoBindingContract ix_path_contract = {SPANS(ix_path_spans), {0}};
static const PocoBindingContract two_path_contract = {SPANS(two_path_spans), {0}};
static const PocoBindingContract export_name_contract = {SPANS(export_name_spans), {0}};
static const PocoBindingContract targets_contract = {SPANS(targets_spans), {0}};
static const PocoBindingContract state_buf_contract = {SPANS(state_buf_spans), {0}};

static const PocoBinding op_bindings[] = {
	{"int     ObjModuleVersion(void);", (PocoNativeFunction)obj_module_version},
	{"int     ObjProbePixel(Screen *s, int x, int y);", (PocoNativeFunction)obj_probe_pixel},
	{"Boolean ObjViewAttach(void);", (PocoNativeFunction)obj_view_attach},
	/* model */
	{"ErrCode ObjLoad(char *path);", (PocoNativeFunction)obj_load, &path_contract},
	{"void    ObjFree(void);", (PocoNativeFunction)obj_free},
	{"int     ObjWarningCount(void);", (PocoNativeFunction)obj_warning_count},
	{"ErrCode ObjWarning(int ix, char *buf, int size);", (PocoNativeFunction)obj_warning,
	 &warning_contract},
	{"int     ObjPartCount(int kind);", (PocoNativeFunction)obj_part_count},
	{"ErrCode ObjPartName(int kind, int ix, char *buf, int size);",
	 (PocoNativeFunction)obj_part_name, &part_name_contract},
	/* textures */
	{"int     ObjTextureCount(void);", (PocoNativeFunction)obj_texture_count},
	{"ErrCode ObjTextureInfo(int ix, char *path, int psize, int *slot, int *w, int *h);",
	 (PocoNativeFunction)obj_texture_info, &info_contract},
	{"int     ObjTexturePlanSizes(int *w, int *h);", (PocoNativeFunction)obj_texture_plan_sizes,
	 &plan_contract},
	{"Boolean ObjTextureIsCropped(int ix);", (PocoNativeFunction)obj_texture_is_cropped},
	{"ErrCode ObjTextureAddFile(char *path);", (PocoNativeFunction)obj_texture_add_file,
	 &path_contract},
	{"ErrCode ObjTextureAddBlank(int w, int h);", (PocoNativeFunction)obj_texture_add_blank},
	{"ErrCode ObjTextureImport(int ix, Screen *dest, int *cmap768, int flags);",
	 (PocoNativeFunction)obj_texture_import, &import_contract},
	{"ErrCode ObjTextureSync(int ix, Screen *src);", (PocoNativeFunction)obj_texture_sync},
	{"Boolean ObjTextureGetAlpha(int ix);", (PocoNativeFunction)obj_texture_get_alpha},
	{"void    ObjTextureSetAlpha(int ix, Boolean on);", (PocoNativeFunction)obj_texture_set_alpha},
	/* export */
	{"ErrCode ObjTextureExportName(int ix, char *dir, char *buf, int size);",
	 (PocoNativeFunction)obj_texture_export_name, &export_name_contract},
	{"ErrCode ObjTextureSetExportPath(int ix, char *path);",
	 (PocoNativeFunction)obj_texture_set_export_path, &ix_path_contract},
	{"int     ObjMtlTargets(char *dest, char *buf, int size);", (PocoNativeFunction)obj_mtl_targets,
	 &targets_contract},
	{"int     ObjMtlRewrite(char *dest);", (PocoNativeFunction)obj_mtl_rewrite, &path_contract},
	{"ErrCode ObjFileReplace(char *from, char *to);", (PocoNativeFunction)obj_file_replace,
	 &two_path_contract},
	{"ErrCode ObjFileRemove(char *path);", (PocoNativeFunction)obj_file_remove, &path_contract},
	{"Boolean ObjFileExists(char *path);", (PocoNativeFunction)obj_file_exists, &path_contract},
	/* view */
	{"void    ObjSetOption(int option, double value);", (PocoNativeFunction)obj_set_option},
	{"double  ObjGetOption(int option);", (PocoNativeFunction)obj_get_option},
	{"void    ObjSetActivePart(int kind, int ix);", (PocoNativeFunction)obj_set_active_part},
	{"int     ObjPick(int view, int x, int y, int kind);", (PocoNativeFunction)obj_pick},
	{"void    ObjFrame(int view, int kind, int ix);", (PocoNativeFunction)obj_frame},
	{"void    ObjNavBegin(int view, int nav, int x, int y);", (PocoNativeFunction)obj_nav_begin},
	{"void    ObjNavDrag(int x, int y);", (PocoNativeFunction)obj_nav_drag},
	{"void    ObjNavEnd(void);", (PocoNativeFunction)obj_nav_end},
	/* persistence */
	{"ErrCode ObjGetState(char *buf, int size);", (PocoNativeFunction)obj_get_state,
	 &state_buf_contract},
	{"ErrCode ObjSetState(char *state);", (PocoNativeFunction)obj_set_state, &path_contract},
};

static const PocoLibrary op_library = {
	OBJPAINT_LIBRARY_NAME,
	op_bindings,
	sizeof(op_bindings) / sizeof(op_bindings[0]),
	NULL,
	NULL,
	NULL,
};

/*----------------------------------------------------------------------------
 * Module lifecycle
 *--------------------------------------------------------------------------*/

static PocoStatus op_initialize(const PocoModuleHost* host, void** out_module_data)
{
	op_mod.host = host;
	op_mod.attached = false;
	op_view_free(&op_mod.view);
	op_raster_init(&op_mod.raster);
	op_mod.view.raster = &op_mod.raster;
	if (out_module_data != NULL) {
		*out_module_data = &op_mod;
	}
	return POCO_STATUS_OK;
}

static void op_cleanup(void* module_data)
{
	const AniModeViewService* svc;

	(void)module_data;
	if (op_mod.attached && (svc = view_service()) != NULL) {
		svc->set_ops(NULL, NULL);
	}
	op_mod.attached = false;
	op_mod.host = NULL;
	op_model_free(&op_mod.model);
	op_raster_free(&op_mod.raster);
	op_view_free(&op_mod.view);
}

static const PocoModuleDescriptor op_descriptor = {
	POCO_MODULE_ABI_VERSION, OBJPAINT_LIBRARY_NAME, &op_library, op_initialize, op_cleanup,
};

POCO_MODULE_EXPORT const PocoModuleDescriptor* poco_module_get(void)
{
	return &op_descriptor;
}
