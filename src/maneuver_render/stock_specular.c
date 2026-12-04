#include "stock_specular.h"
#include "../common/async_log.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    STOCK_COLOR,
    STOCK_LIGHT,
    STOCK_AMBIENT,
    STOCK_MODEL_VIEW,
    STOCK_NORMAL,
    STOCK_SHININESS,
    STOCK_SPECULAR_COLOR,
    STOCK_SPECULAR_DIRECTION,
    STOCK_MVP,
    STOCK_UNIFORM_COUNT
};
/* The file lists only the eight material parameters. RenderSystem resolves
 * its built-in u_mvpMatrix separately (native 0xfef90). */
enum { STOCK_MATERIAL_UNIFORM_COUNT = STOCK_MVP };
static const char *const names[STOCK_UNIFORM_COUNT] = {
    "u_color",        "u_lightVec",  "u_ambient",       "u_modelViewMatrix",
    "u_normalMatrix", "u_shininess", "u_specularColor", "u_specularLightDirection",
    "u_mvpMatrix"};
struct cr_stock_specular {
    cr_stock_program_t gpu;
};
cr_stock_specular_t *cr_stock_specular_create(const cr_stock_material_t *m,
                                              cr_stock_program_binary_fn loader) {
    static const GLenum types[STOCK_UNIFORM_COUNT] = {GL_FLOAT_VEC4, GL_FLOAT_VEC3, GL_FLOAT_VEC2,
                                                      GL_FLOAT_MAT4, GL_FLOAT_MAT4, GL_FLOAT,
                                                      GL_FLOAT_VEC3, GL_FLOAT_VEC3, GL_FLOAT_MAT4};
    cr_stock_specular_t *pass = calloc(1, sizeof(*pass));
    if (!pass) {
        return NULL;
    }
    if (!cr_stock_program_init(&pass->gpu, m, loader, names, types, STOCK_UNIFORM_COUNT,
                               STOCK_MATERIAL_UNIFORM_COUNT)) {
        free(pass);
        return NULL;
    }
    return pass;
}
void cr_stock_specular_destroy(cr_stock_specular_t *pass) {
    if (pass) {
        cr_stock_program_dispose(&pass->gpu);
        free(pass);
    }
}
GLuint cr_stock_specular_program(const cr_stock_specular_t *pass) {
    return pass ? pass->gpu.program : 0;
}
static int finite_values(const float *v, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        if (!isfinite(v[i])) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_specular_apply(cr_stock_specular_t *pass, const cr_stock_specular_uniforms_t *u) {
    const GLint *locations;
    if (!pass || !u || !finite_values(u->model_view, 16) || !finite_values(u->normal, 16) ||
        !finite_values(u->mvp, 16) || !finite_values(u->light, 3) ||
        !finite_values(u->specular_direction, 3) || !finite_values(u->ambient, 2) ||
        !finite_values(u->specular_color, 3) || !finite_values(u->color, 4) ||
        !isfinite(u->shininess)) {
        return 0;
    }
    if (glGetError() != GL_NO_ERROR) {
        cp_log_puts("stock-specular: prior GL error before uniform upload\n");
        return 0;
    }
    locations = pass->gpu.locations;
    glUseProgram(pass->gpu.program);
    if (glGetError() != GL_NO_ERROR) {
        cp_log_puts("stock-specular: program binding failed\n");
        return 0;
    }
    glUniform4fv(locations[STOCK_COLOR], 1, u->color);
    glUniform3fv(locations[STOCK_LIGHT], 1, u->light);
    glUniform2fv(locations[STOCK_AMBIENT], 1, u->ambient);
    glUniformMatrix4fv(locations[STOCK_MODEL_VIEW], 1, GL_FALSE, u->model_view);
    glUniformMatrix4fv(locations[STOCK_NORMAL], 1, GL_FALSE, u->normal);
    glUniform1f(locations[STOCK_SHININESS], u->shininess);
    glUniform3fv(locations[STOCK_SPECULAR_COLOR], 1, u->specular_color);
    glUniform3fv(locations[STOCK_SPECULAR_DIRECTION], 1, u->specular_direction);
    glUniformMatrix4fv(locations[STOCK_MVP], 1, GL_FALSE, u->mvp);
    if (glGetError() != GL_NO_ERROR) {
        cp_log_puts("stock-specular: uniform upload failed\n");
        return 0;
    }
    return 1;
}

int cr_stock_specular_draw_arrow(cr_stock_specular_t *pass, const cr_stock_kdk_arrow_t *arrow,
                                 const cr_stock_specular_uniforms_t *u) {
    size_t i;
    int valid;
    if (!pass || !arrow || !arrow->vertex_count ||
        arrow->vertex_count > CR_STOCK_KDK_ARROW_VERTICES || !arrow->index_count ||
        arrow->index_count > 3 * CR_STOCK_KDK_ARROW_TRIANGLES || arrow->index_count % 3) {
        return 0;
    }
    for (i = 0; i < arrow->vertex_count; ++i) {
        const cr_stock_kdk_point_t p = arrow->vertices[i], n = arrow->normals[i];
        if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) || !isfinite(n.x) ||
            !isfinite(n.y) || !isfinite(n.z)) {
            return 0;
        }
    }
    for (i = 0; i < arrow->index_count; ++i) {
        if (arrow->indices[i] >= arrow->vertex_count) {
            return 0;
        }
    }
    if (!cr_stock_specular_apply(pass, u)) {
        return 0;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray((GLuint)pass->gpu.position);
    glEnableVertexAttribArray((GLuint)pass->gpu.normal);
    glVertexAttribPointer((GLuint)pass->gpu.position, 3, GL_FLOAT, GL_FALSE,
                          sizeof(cr_stock_kdk_point_t), arrow->vertices);
    glVertexAttribPointer((GLuint)pass->gpu.normal, 3, GL_FLOAT, GL_FALSE,
                          sizeof(cr_stock_kdk_point_t), arrow->normals);
    valid = glGetError() == GL_NO_ERROR;
    if (valid) {
        glDrawElements(GL_TRIANGLES, (GLsizei)arrow->index_count, GL_UNSIGNED_SHORT,
                       arrow->indices);
    }
    glDisableVertexAttribArray((GLuint)pass->gpu.position);
    glDisableVertexAttribArray((GLuint)pass->gpu.normal);
    if (glGetError() != GL_NO_ERROR) {
        valid = 0;
    }
    if (!valid) {
        cp_log_puts("stock-specular: arrow input binding or draw failed\n");
    }
    return valid;
}

int cr_stock_specular_draw_triangles(cr_stock_specular_t *pass, const float *v, size_t count,
                                     const float *colors, const cr_stock_specular_uniforms_t *u) {
    size_t at, end;
    int valid = 1;
    if (!pass || !v || !count || count > CR_STOCK_SPECULAR_BATCH_VERTICES || count % 3 ||
        !finite_values(v, count * 6) || (colors && !finite_values(colors, count / 3 * 4)) ||
        !cr_stock_specular_apply(pass, u)) {
        return 0;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray((GLuint)pass->gpu.position);
    glEnableVertexAttribArray((GLuint)pass->gpu.normal);
    glVertexAttribPointer((GLuint)pass->gpu.position, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), v);
    glVertexAttribPointer((GLuint)pass->gpu.normal, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                          v + 3);
    if (glGetError() != GL_NO_ERROR) {
        valid = 0;
    }
    for (at = 0; valid && at < count / 3; at = end) {
        end = at + 1;
        if (colors) {
            while (end < count / 3 &&
                   !memcmp(colors + 4 * at, colors + 4 * end, 4 * sizeof(float))) {
                ++end;
            }
            glUniform4fv(pass->gpu.locations[STOCK_COLOR], 1, colors + 4 * at);
        } else {
            end = count / 3;
        }
        if (glGetError() != GL_NO_ERROR) {
            valid = 0;
            break;
        }
        glDrawArrays(GL_TRIANGLES, (GLint)(3 * at), (GLsizei)(3 * (end - at)));
        if (glGetError() != GL_NO_ERROR) {
            valid = 0;
        }
    }
    glDisableVertexAttribArray((GLuint)pass->gpu.position);
    glDisableVertexAttribArray((GLuint)pass->gpu.normal);
    return glGetError() == GL_NO_ERROR && valid;
}
