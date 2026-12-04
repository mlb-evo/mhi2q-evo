#ifndef CR_STOCK_PROGRAM_H
#define CR_STOCK_PROGRAM_H
#include "stock_material.h"
#include "gl_compat.h"
#ifndef GL_APIENTRY
#define GL_APIENTRY
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* Current-context owner supplies the original binary loader ABI. */
typedef void(GL_APIENTRY *cr_stock_program_binary_fn)(GLuint, GLenum, const void *, GLint);
/* Shared internal mechanism; schemas are fixed by the two material passes. */
typedef struct {
    GLuint program;
    GLint locations[CR_STOCK_MATERIAL_MAX_UNIFORMS];
    GLint position, normal;
} cr_stock_program_t;
int cr_stock_program_init(cr_stock_program_t *out, const cr_stock_material_t *material,
                          cr_stock_program_binary_fn loader, const char *const *names,
                          const GLenum *types, int uniform_count, size_t material_count);
void cr_stock_program_dispose(cr_stock_program_t *program);
#ifdef __cplusplus
}
#endif
#endif
