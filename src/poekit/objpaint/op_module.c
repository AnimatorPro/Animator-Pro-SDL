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
 * The view ops are stubs for now: render fills the view with the surround,
 * the rest do nothing.  They are plain C and never call into Poco. */
#include "op_module.h"

#include <stddef.h>

#include "errcodes.h"
#include "rastcall.h"
#include "smode.h"

/* One module image serves one VM at a time: the script that loaded it. */
static struct {
	const PocoModuleHost* host; /* valid from initialize until cleanup */
	bool attached;              /* our ops were registered with the service */
} op_mod;

/*----------------------------------------------------------------------------
 * View ops (stubs)
 *--------------------------------------------------------------------------*/

static void op_render(void* ud, int view, int kind, const AniModeDirect* out,
					  const AniModeTexXform* tx, unsigned flags)
{
	int x, y;

	(void)ud;
	(void)view;
	(void)kind;
	(void)tx;
	(void)flags;
	if (out == NULL || out->pixels == NULL) {
		return;
	}
	for (y = 0; y < out->height; y++) {
		uint32_t* row = out->pixels + (size_t)y * (size_t)out->pitch;
		for (x = 0; x < out->width; x++) {
			row[x] = SMODE_SURROUND_RGB;
		}
	}
}

static void op_render_index(void* ud, int view, Rcel* target, Pixel fill)
{
	(void)ud;
	(void)view;
	if (target != NULL) {
		pj_set_rast(target, fill);
	}
}

static bool op_stroke_begin(void* ud, int x, int y, Bitmap* paint_mask)
{
	(void)ud;
	(void)x;
	(void)y;
	(void)paint_mask;
	return false;
}

static int op_stroke_bake(void* ud, Rcel* before, Rcel* after, const Rectangle* rect, Rcel* texture,
						  Bitmap* user_mask, unsigned flags)
{
	(void)ud;
	(void)before;
	(void)after;
	(void)rect;
	(void)texture;
	(void)user_mask;
	(void)flags;
	return 0;
}

static int op_pick_index(void* ud, int view, int x, int y)
{
	(void)ud;
	(void)view;
	(void)x;
	(void)y;
	return -1;
}

static int op_brush_footprint(void* ud, int view, int x, int y, const UBYTE* brush, int bw, int bh,
							  int cx, int cy, Short_xy* out, int capacity)
{
	(void)ud;
	(void)view;
	(void)x;
	(void)y;
	(void)brush;
	(void)bw;
	(void)bh;
	(void)cx;
	(void)cy;
	(void)out;
	(void)capacity;
	return 0;
}

static void op_texture_changed(void* ud, Rcel* texture, const Rectangle* rect)
{
	(void)ud;
	(void)texture;
	(void)rect;
}

static void op_frame_changed(void* ud, int frame_ix, const Cmap* cmap)
{
	(void)ud;
	(void)frame_ix;
	(void)cmap;
}

static const AniModeViewOps op_view_ops = {
	op_render,         op_render_index,    op_stroke_begin,    op_stroke_bake,
	op_pick_index,     op_brush_footprint, op_texture_changed, op_frame_changed,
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
	if (svc->set_ops(&op_view_ops, &op_mod) < Success) {
		return 0;
	}
	op_mod.attached = true;
	return 1;
}

static const PocoBinding op_bindings[] = {
	{"int     ObjModuleVersion(void);", (PocoNativeFunction)obj_module_version},
	{"int     ObjProbePixel(Screen *s, int x, int y);", (PocoNativeFunction)obj_probe_pixel},
	{"Boolean ObjViewAttach(void);", (PocoNativeFunction)obj_view_attach},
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
}

static const PocoModuleDescriptor op_descriptor = {
	POCO_MODULE_ABI_VERSION, OBJPAINT_LIBRARY_NAME, &op_library, op_initialize, op_cleanup,
};

POCO_MODULE_EXPORT const PocoModuleDescriptor* poco_module_get(void)
{
	return &op_descriptor;
}
