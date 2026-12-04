#ifndef CR_MESH_PREVIEW_H
#define CR_MESH_PREVIEW_H
#include "../../src/maneuver_render/route_path.h"
/* Current CGL context required. Pass a road centerline for the earlier shape
 * experiment, or NULL to inspect only the supplied mesh. Does not run native
 * stock camera/material code; the diagnostic lighting is intentionally separate. */
int cr_mesh_preview(const route_mesh_t *mesh, const route_path_t *road, const char *output,
                    int width, int height);
#endif
