/* op_module.h - objpaint.poe: the module descriptor and its view-service
 * hookup.
 *
 * The module is a generic Poco module (PocoModuleDescriptor), the first
 * Animator-native one that is not a legacy direct-table POE.  It reaches
 * Animator only through the host services it asks for by name: the script
 * mode's native view service, "ani.mode.view" (smode.h), exists only while a
 * session is open, so the module keeps the PocoModuleHost initialize was
 * given and asks for the service when the script's mode_enter calls
 * ObjViewAttach(). */
#ifndef OP_MODULE_H
#define OP_MODULE_H

#include <poco/poco.h>

/* What ObjModuleVersion() returns; raised when the builtins change. */
#define OBJPAINT_MODULE_VERSION 10

/* The library's identity, which scripts and diagnostics see. */
#define OBJPAINT_LIBRARY_NAME "OBJ Painter"

POCO_MODULE_EXPORT const PocoModuleDescriptor* poco_module_get(void);

/* The model the builtins work on, for the module's own tests. */
struct OpModel* op_module_model(void);

/* The view options and the camera the builtins work on, for the same. */
struct OpView* op_module_view(void);

#endif /* OP_MODULE_H */
