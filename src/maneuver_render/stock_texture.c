#include "stock_texture.h"
#include <math.h>
#include <stdlib.h>
enum { TEX_LIGHT, TEX_AMBIENT, TEX_FOG_START, TEX_FOG_END, TEX_MVP, TEX_SAMPLER, TEX_UNIFORMS };
static const char *const names[] = {"u_lightVec", "u_ambient",   "u_fogStart",
                                    "u_fogEnd",   "u_mvpMatrix", "s_texture0"};
struct cr_stock_texture {
    cr_stock_program_t gpu;
    GLint uv;
};
cr_stock_texture_t *cr_stock_texture_create(const cr_stock_material_t *m,
                                            cr_stock_program_binary_fn loader) {
    static const GLenum types[] = {GL_FLOAT_VEC3, GL_FLOAT_VEC2, GL_FLOAT,
                                   GL_FLOAT,      GL_FLOAT_MAT4, GL_SAMPLER_2D};
    cr_stock_texture_t *pass = calloc(1, sizeof(*pass));
    if (!pass) {
        return NULL;
    }
    if (!cr_stock_program_init(&pass->gpu, m, loader, names, types, TEX_UNIFORMS, TEX_MVP)) {
        free(pass);
        return NULL;
    }
    pass->uv = glGetAttribLocation(pass->gpu.program, "a_texCoord");
    if (pass->uv < 0 || pass->uv == pass->gpu.position || pass->uv == pass->gpu.normal ||
        glGetError() != GL_NO_ERROR) {
        cr_stock_texture_destroy(pass);
        return NULL;
    }
    return pass;
}
void cr_stock_texture_destroy(cr_stock_texture_t *pass) {
    if (pass) {
        cr_stock_program_dispose(&pass->gpu);
        free(pass);
    }
}
int cr_stock_texture_draw(cr_stock_texture_t *pass, GLuint texture, const float positions[18],
                          const cr_stock_road_properties_t *p, const float mvp[16]) {
    static const float uv[] = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    const unsigned char bgr[3] = {0, 0, 0};
    cr_stock_road_uniforms_t u;
    size_t i;
    int valid;
    if (!pass || !texture || !positions || !cr_stock_road_prepare(p, mvp, bgr, &u)) {
        return 0;
    }
    for (i = 0; i < 18; ++i) {
        if (!isfinite(positions[i]) || (i % 3 == 2 && positions[i] != 0)) {
            return 0;
        }
    }
    if (glGetError() != GL_NO_ERROR) {
        return 0;
    }
    glUseProgram(pass->gpu.program);
    if (glGetError() != GL_NO_ERROR) {
        return 0;
    }
    glUniform3fv(pass->gpu.locations[TEX_LIGHT], 1, u.light);
    glUniform2fv(pass->gpu.locations[TEX_AMBIENT], 1, u.ambient);
    glUniform1f(pass->gpu.locations[TEX_FOG_START], u.fog_start);
    glUniform1f(pass->gpu.locations[TEX_FOG_END], u.fog_end);
    glUniformMatrix4fv(pass->gpu.locations[TEX_MVP], 1, GL_FALSE, u.mvp);
    glUniform1i(pass->gpu.locations[TEX_SAMPLER], 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray((GLuint)pass->gpu.position);
    glDisableVertexAttribArray((GLuint)pass->gpu.normal);
    glVertexAttrib3f((GLuint)pass->gpu.normal, 0, 0, 1);
    glEnableVertexAttribArray((GLuint)pass->uv);
    glVertexAttribPointer((GLuint)pass->gpu.position, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float),
                          positions);
    glVertexAttribPointer((GLuint)pass->uv, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), uv);
    valid = glGetError() == GL_NO_ERROR;
    if (valid) {
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
    glDisableVertexAttribArray((GLuint)pass->gpu.position);
    glDisableVertexAttribArray((GLuint)pass->gpu.normal);
    glDisableVertexAttribArray((GLuint)pass->uv);
    return glGetError() == GL_NO_ERROR && valid;
}
