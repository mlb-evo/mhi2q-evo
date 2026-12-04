#ifndef CR_STOCK_SPECULAR_H
#define CR_STOCK_SPECULAR_H
#include "stock_material.h"
#include "stock_kdk_arrow.h"
#include "stock_program.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { CR_STOCK_SPECULAR_BATCH_VERTICES = 4096 };
typedef struct cr_stock_specular cr_stock_specular_t;
/* GL thread/current context only. Checks advertised format, link status and
 * eight material uniforms plus typed framework u_mvpMatrix and both vertex attributes.
 * Copies no resource ownership; program
 * bytes can be freed after creation. No source shader or approximate fallback.
 * Resolves original a_position/a_normal names; locations come from the driver. */
cr_stock_specular_t *cr_stock_specular_create(const cr_stock_material_t *material,
                                              cr_stock_program_binary_fn load_binary);
void cr_stock_specular_destroy(cr_stock_specular_t *pass);
GLuint cr_stock_specular_program(const cr_stock_specular_t *pass);
/* Binds this program and writes all nine uniforms. Owns program/uniform state;
 * caller sets vertex buffers/attributes, viewport, depth and blend state.
 * Accepts finite values from prepare; failure must skip the draw. */
int cr_stock_specular_apply(cr_stock_specular_t *pass, const cr_stock_specular_uniforms_t *u);
/* Draw one existing C arrow with original position/normal inputs. CPU arrays,
 * float3 XYZ and float3 normals, native unsigned-short triangle indices.
 * Validates bounds/finiteness before GL. Binds array/index buffers to zero,
 * leaves its two attributes disabled and its program bound afterwards.
 * Caller owns viewport, depth/blend/cull state and restores its next pass.
 * No projection/lighting default is guessed; supply prepared uniforms. */
int cr_stock_specular_draw_arrow(cr_stock_specular_t *pass, const cr_stock_kdk_arrow_t *arrow,
                                 const cr_stock_specular_uniforms_t *u);
/* Interleaved position/normal float3 triangle stream in stock XYZ units.
 * Optional RGBA per triangle carries edge coverage and presentation alpha without
 * replacing the original lighting program. All inputs validated before GL. */
int cr_stock_specular_draw_triangles(cr_stock_specular_t *pass, const float *vertices, size_t count,
                                     const float *triangle_colors,
                                     const cr_stock_specular_uniforms_t *uniforms);
#ifdef __cplusplus
}
#endif
#endif
