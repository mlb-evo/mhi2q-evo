#ifndef CR_STOCK_TEXTURE_H
#define CR_STOCK_TEXTURE_H
#include "stock_program.h"
typedef struct cr_stock_texture cr_stock_texture_t;
cr_stock_texture_t *cr_stock_texture_create(const cr_stock_material_t *material,
                                            cr_stock_program_binary_fn loader);
void cr_stock_texture_destroy(cr_stock_texture_t *pass);
/* Original TextureFadeoutLightingBlendingAlphawrite, framework sampler unit 0.
 * Zero-level planar quad; input texture already contains presentation opacity. */
int cr_stock_texture_draw(cr_stock_texture_t *pass, GLuint texture, const float positions[18],
                          const cr_stock_road_properties_t *properties, const float mvp[16]);
#endif
