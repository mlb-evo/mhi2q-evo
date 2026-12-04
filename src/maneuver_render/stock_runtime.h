#ifndef CR_STOCK_RUNTIME_H
#define CR_STOCK_RUNTIME_H
#include "stock_texture.h"
#include "stock_specular.h"
#include "stock_runtime_math.h"
/* Fixed embedded resources and original binaries; no old lighting fallback. */
int cr_stock_runtime_init(void);
/* Same startup with an explicit current-context loader; used by host receivers. */
int cr_stock_runtime_init_programs(cr_stock_program_binary_fn loader);
void cr_stock_runtime_shutdown(void);
GLuint cr_stock_runtime_arrow_program(void);
int cr_stock_runtime_camera(const float clip[16], const float view[16]);
int cr_stock_runtime_arrow(const float *vertices, const float *coverage, size_t count,
                           int active_route, float r, float g, float b, float alpha);
int cr_stock_runtime_road(GLuint texture, float half_w, float half_h);
uint32_t cr_stock_runtime_road_color(int border);
int cr_stock_runtime_native_arrow(const cr_stock_kdk_arrow_t *,
                                  const cr_stock_specular_uniforms_t *);
int cr_stock_runtime_native_road(GLuint texture, const float positions[18], const float uv[12],
                                 const cr_stock_road_properties_t *, const float mvp[16]);
int cr_stock_runtime_native_road_mesh(GLuint texture, const float *positions, const float *uv,
                                      unsigned vertices, const unsigned short *indices,
                                      unsigned index_count, const cr_stock_road_properties_t *,
                                      const float mvp[16]);
#endif
