#ifndef CR_STOCK_ROAD_H
#define CR_STOCK_ROAD_H
#include "../../../src/maneuver_render/stock_program.h"
#include "../../../src/maneuver_render/stock_kdk_geometry.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct cr_stock_road cr_stock_road_t;
/* Current GL context only. Strict ColorFadeoutLighting binary interface:
 * five material uniforms, framework MVP and position/normal attributes.
 * Original binary only, without source shader fallback. */
cr_stock_road_t *cr_stock_road_create(const cr_stock_material_t *material,
                                      cr_stock_program_binary_fn loader);
void cr_stock_road_destroy(cr_stock_road_t *pass);
/* Planar zero-level C mesh, normals (0,0,1), colors from each triangle.
 * Validates the complete mesh before GL; adjacent equal colors are batched.
 * Owns program, uniforms and its two attributes. Buffers left at zero,
 * attributes disabled after return. Caller owns viewport/depth/blend/cull. */
int cr_stock_road_draw(cr_stock_road_t *pass, const cr_stock_kdk_mesh_t *mesh,
                       const cr_stock_road_properties_t *properties, const float mvp[16]);
#ifdef __cplusplus
}
#endif
#endif
