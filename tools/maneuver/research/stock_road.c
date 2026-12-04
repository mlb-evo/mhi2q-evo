#include "stock_road.h"
#include "../../../src/common/async_log.h"
#include <math.h>
#include <stdlib.h>
enum {
    ROAD_COLOR,
    ROAD_LIGHT,
    ROAD_AMBIENT,
    ROAD_FOG_START,
    ROAD_FOG_END,
    ROAD_MVP,
    ROAD_UNIFORMS
};
static const char *const names[ROAD_UNIFORMS] = {"u_color",    "u_lightVec", "u_ambient",
                                                 "u_fogStart", "u_fogEnd",   "u_mvpMatrix"};
struct cr_stock_road {
    cr_stock_program_t gpu;
};
cr_stock_road_t *cr_stock_road_create(const cr_stock_material_t *material,
                                      cr_stock_program_binary_fn loader) {
    static const GLenum types[ROAD_UNIFORMS] = {GL_FLOAT_VEC4, GL_FLOAT_VEC3, GL_FLOAT_VEC2,
                                                GL_FLOAT,      GL_FLOAT,      GL_FLOAT_MAT4};
    cr_stock_road_t *pass = calloc(1, sizeof(*pass));
    if (!pass) {
        return NULL;
    }
    if (!cr_stock_program_init(&pass->gpu, material, loader, names, types, ROAD_UNIFORMS,
                               ROAD_MVP)) {
        free(pass);
        return NULL;
    }
    return pass;
}
void cr_stock_road_destroy(cr_stock_road_t *pass) {
    if (pass) {
        cr_stock_program_dispose(&pass->gpu);
        free(pass);
    }
}
int cr_stock_road_draw(cr_stock_road_t *pass, const cr_stock_kdk_mesh_t *mesh,
                       const cr_stock_road_properties_t *p, const float mvp[16]) {
    cr_stock_road_uniforms_t u;
    cr_stock_kdk_point_t vertices[3 * CR_STOCK_KDK_MAX_TRIANGLES];
    size_t i, j, start;
    const unsigned char zero_bgr[3] = {0, 0, 0};
    int valid = 1;
    if (!pass || !mesh || !mesh->count || mesh->count > CR_STOCK_KDK_MAX_TRIANGLES ||
        !cr_stock_road_prepare(p, mvp, zero_bgr, &u)) {
        return 0;
    }
    for (i = 0; i < mesh->count; ++i) {
        if (mesh->triangles[i].color > 0xffffffu) {
            return 0;
        }
        for (j = 0; j < 3; ++j) {
            cr_stock_kdk_point_t v = mesh->triangles[i].p[j];
            if (!isfinite(v.x) || !isfinite(v.y) || v.z != 0) {
                return 0;
            }
            vertices[3 * i + j] = v;
        }
    }
    if (glGetError() != GL_NO_ERROR) {
        return 0;
    }
    glUseProgram(pass->gpu.program);
    if (glGetError() != GL_NO_ERROR) {
        return 0;
    }
    glUniform3fv(pass->gpu.locations[ROAD_LIGHT], 1, u.light);
    glUniform2fv(pass->gpu.locations[ROAD_AMBIENT], 1, u.ambient);
    glUniform1f(pass->gpu.locations[ROAD_FOG_START], u.fog_start);
    glUniform1f(pass->gpu.locations[ROAD_FOG_END], u.fog_end);
    glUniformMatrix4fv(pass->gpu.locations[ROAD_MVP], 1, GL_FALSE, u.mvp);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray((GLuint)pass->gpu.position);
    glDisableVertexAttribArray((GLuint)pass->gpu.normal);
    /* Native planar road normals are constant; use the GLES generic attribute. */
    glVertexAttrib3f((GLuint)pass->gpu.normal, 0, 0, 1);
    glVertexAttribPointer((GLuint)pass->gpu.position, 3, GL_FLOAT, GL_FALSE, sizeof(vertices[0]),
                          vertices);
    if (glGetError() != GL_NO_ERROR) {
        valid = 0;
    }
    for (start = 0; valid && start < mesh->count; start = i) {
        uint32_t color = mesh->triangles[start].color;
        float rgba[4];
        for (i = start + 1; i < mesh->count && mesh->triangles[i].color == color; ++i) {
        }
        rgba[0] = ((color >> 16) & 0xffu) / (float)CR_STOCK_COLOR_CHANNEL_MAX;
        rgba[1] = ((color >> 8) & 0xffu) / (float)CR_STOCK_COLOR_CHANNEL_MAX;
        rgba[2] = (color & 0xffu) / (float)CR_STOCK_COLOR_CHANNEL_MAX;
        rgba[3] = 1;
        glUniform4fv(pass->gpu.locations[ROAD_COLOR], 1, rgba);
        if (glGetError() != GL_NO_ERROR) {
            valid = 0;
            break;
        }
        glDrawArrays(GL_TRIANGLES, (GLint)(3 * start), (GLsizei)(3 * (i - start)));
        if (glGetError() != GL_NO_ERROR) {
            valid = 0;
        }
    }
    glDisableVertexAttribArray((GLuint)pass->gpu.position);
    glDisableVertexAttribArray((GLuint)pass->gpu.normal);
    if (glGetError() != GL_NO_ERROR) {
        valid = 0;
    }
    if (!valid) {
        cp_log_puts("stock-road: uniform, vertex input or draw failed\n");
    }
    return valid;
}
