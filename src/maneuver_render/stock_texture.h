#ifndef CR_STOCK_TEXTURE_H
#define CR_STOCK_TEXTURE_H
#include "stock_program.h"
#include <stdint.h>
/* Bounded client-side element array; internal draw policy, not a wire limit. */
enum { CR_STOCK_TEXTURE_MAX_INDICES = 6 * UINT16_MAX };
typedef struct cr_stock_texture cr_stock_texture_t;
cr_stock_texture_t *cr_stock_texture_create(const cr_stock_material_t *material,
                                            cr_stock_program_binary_fn loader);
void cr_stock_texture_destroy(cr_stock_texture_t *pass);
/* Original TextureFadeoutLightingBlendingAlphawrite, framework sampler unit 0.
 * Zero-level planar quad; input texture already contains presentation opacity. */
int cr_stock_texture_draw(cr_stock_texture_t *pass, GLuint texture, const float positions[18],
                          const cr_stock_road_properties_t *properties, const float mvp[16]);
/* Mode-resolved planar quad with explicit UVs (including repeated tiles) and
 * explicit marking height. Original program and property preparation unchanged. */
int cr_stock_texture_draw_quad(cr_stock_texture_t *, GLuint texture, const float positions[18],
                               const float uv[12], const cr_stock_road_properties_t *,
                               const float mvp[16]);
/* Indexed source strips preserve native subdivision and per-source UV phase. */
int cr_stock_texture_draw_mesh(cr_stock_texture_t *, GLuint texture, const float *positions,
                               const float *uv, unsigned vertices, const unsigned short *indices,
                               unsigned index_count, const cr_stock_road_properties_t *,
                               const float mvp[16]);
#endif
