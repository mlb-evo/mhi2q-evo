/* Real embedded original bytes, synthetic GL receivers. No GPU execution. */
#include "../src/maneuver_render/stock_runtime.h"
#include "../src/maneuver_render/visual_style.h"
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
static const char *const spec_names[] = {
    "u_color",        "u_lightVec",  "u_ambient",       "u_modelViewMatrix",
    "u_normalMatrix", "u_shininess", "u_specularColor", "u_specularLightDirection",
    "u_mvpMatrix"};
static const char *const tex_names[] = {"u_lightVec", "u_ambient",   "u_fogStart",
                                        "u_fogEnd",   "u_mvpMatrix", "s_texture0"};
static const GLenum spec_types[] = {GL_FLOAT_VEC4, GL_FLOAT_VEC3, GL_FLOAT_VEC2,
                                    GL_FLOAT_MAT4, GL_FLOAT_MAT4, GL_FLOAT,
                                    GL_FLOAT_VEC3, GL_FLOAT_VEC3, GL_FLOAT_MAT4};
static const GLenum tex_types[] = {GL_FLOAT_VEC3, GL_FLOAT_VEC2, GL_FLOAT,
                                   GL_FLOAT,      GL_FLOAT_MAT4, GL_SAMPLER_2D};
static int creates, deletes, loads, writes, draws, uv_missing, use_fail, sampler_missing;
static GLuint current;
static int native_quad, native_mesh;
static GLenum error;
static float color[4], mvp[2][16], light[2][3], ambient[2][2], specular_direction[3];
static const float *position, *normal;
static GLsizei stride;
static unsigned enabled;
int cp_log_puts(const char *s) {
    (void)s;
    return 0;
}
int cp_log_printf(const char *s, ...) {
    (void)s;
    return 0;
}
GLenum glGetError(void) {
    GLenum e = error;
    error = 0;
    return e;
}
void glGetIntegerv(GLenum name, GLint *v) {
    assert(name == 0x87fe || name == 0x87ff);
    *v = name == 0x87fe ? 1 : 0x8740;
}
GLuint glCreateProgram(void) {
    return (GLuint)(73 + creates++);
}
void glDeleteProgram(GLuint p) {
    assert(p == 73 || p == 74);
    ++deletes;
}
static void GL_APIENTRY load(GLuint p, GLenum format, const void *data, GLint n) {
    assert((p == 73 || p == 74) && format == 0x8740 && data && n > 1000);
    if (p == 73) {
        assert(n == 5758);
    }
    ++loads;
}
void glGetProgramiv(GLuint p, GLenum name, GLint *v) {
    assert(p == 73 || p == 74);
    *v = name == GL_LINK_STATUS ? 1 : p == 73 ? 9 : 6;
}
void glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *l, GLchar *v) {
    (void)p;
    (void)n;
    (void)l;
    *v = 0;
}
void glGetActiveUniform(GLuint p, GLuint i, GLsizei capacity, GLsizei *length, GLint *size,
                        GLenum *type, GLchar *name) {
    unsigned at = (p == 73 ? 8 : 5) - i;
    const char *s = p == 73 ? spec_names[at] : tex_names[at];
    assert(capacity > (GLsizei)strlen(s));
    strcpy(name, s);
    *length = (GLsizei)strlen(s);
    *size = 1;
    *type = p == 73 ? spec_types[at] : tex_types[at];
}
GLint glGetUniformLocation(GLuint p, const GLchar *name) {
    unsigned i;
    for (i = 0; i < (p == 73 ? 9u : 6u); ++i) {
        if (!strcmp(name, p == 73 ? spec_names[i] : tex_names[i])) {
            return p == 74 && i == 5 && sampler_missing ? -1 : 100 + 7 * (GLint)i;
        }
    }
    assert(0);
    return -1;
}
GLint glGetAttribLocation(GLuint p, const GLchar *s) {
    if (!strcmp(s, "a_position")) {
        return 3;
    }
    if (!strcmp(s, "a_normal")) {
        return 7;
    }
    assert(p == 74 && !strcmp(s, "a_texCoord"));
    return uv_missing ? -1 : 11;
}
void glUseProgram(GLuint p) {
    current = p;
    if (use_fail) {
        error = GL_INVALID_OPERATION;
    }
}
void glUniform4fv(GLint l, GLsizei n, const GLfloat *v) {
    assert(current == 73 && l == 100 && n == 1);
    memcpy(color, v, sizeof(color));
    ++writes;
}
void glUniform3fv(GLint l, GLsizei n, const GLfloat *v) {
    assert(n == 1);
    if (l == (current == 73 ? 107 : 100)) {
        memcpy(light[current - 73], v, 3 * sizeof(float));
    }
    if (current == 73 && l == 149) {
        memcpy(specular_direction, v, sizeof(specular_direction));
    }
    ++writes;
}
void glUniform2fv(GLint l, GLsizei n, const GLfloat *v) {
    assert(l == (current == 73 ? 114 : 107) && n == 1);
    memcpy(ambient[current - 73], v, 2 * sizeof(float));
    ++writes;
}
void glUniform1f(GLint l, GLfloat v) {
    assert(isfinite(v));
    assert(l == 114 || l == 121 || l == 135);
    ++writes;
}
void glUniform1i(GLint l, GLint v) {
    assert(current == 74 && l == 135 && v == 0);
    ++writes;
}
void glUniformMatrix4fv(GLint l, GLsizei n, GLboolean transpose, const GLfloat *v) {
    assert(n == 1 && !transpose);
    if (l == (current == 73 ? 156 : 128)) {
        memcpy(mvp[current - 73], v, 16 * sizeof(float));
    }
    ++writes;
}
void glActiveTexture(GLenum unit) {
    assert(unit == GL_TEXTURE0);
}
void glBindTexture(GLenum kind, GLuint texture) {
    assert(kind == GL_TEXTURE_2D && texture == 501);
}
void glBindBuffer(GLenum kind, GLuint value) {
    assert((kind == GL_ARRAY_BUFFER || kind == GL_ELEMENT_ARRAY_BUFFER) && value == 0);
}
void glEnableVertexAttribArray(GLuint i) {
    assert(i == 3 || i == 7 || i == 11);
    enabled |= 1u << i;
}
void glDisableVertexAttribArray(GLuint i) {
    assert(i == 3 || i == 7 || i == 11);
    enabled &= ~(1u << i);
}
void glVertexAttrib3f(GLuint i, GLfloat x, GLfloat y, GLfloat z) {
    assert(i == 7 && x == 0 && y == 0 && z == 1 && !(enabled & (1u << 7)));
}
void glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean normalized, GLsizei s,
                           const GLvoid *data) {
    assert(type == GL_FLOAT && !normalized);
    if (i == 3) {
        position = data;
        stride = s;
        assert(size == 3);
    } else if (i == 7) {
        normal = data;
        assert(size == 3);
    } else {
        const float *uv = data;
        assert(i == 11 && size == 2 && uv[0] == 0);
        if (native_mesh) {
            assert(uv[2] == 0 && uv[7] == 7);
        } else {
            assert(uv[2] == 1 && uv[11] == (native_quad ? 7 : 1));
        }
    }
}
void glDrawArrays(GLenum mode, GLint first, GLsizei n) {
    const float scale = 42 / 0.182f;
    assert(mode == GL_TRIANGLES && first == 0 && (enabled & (1u << 3)));
    if (current == 73) {
        assert(n == 3 && stride == 24 && position[0] == scale && position[1] == 3 * scale &&
               position[2] == 2 * scale);
        assert(normal[0] == 0 && normal[1] == 0 && normal[2] == 1);
    } else if (native_quad) {
        assert(current == 74 && n == 6 && stride == 12 && position[0] == 0 && position[2] == .05f);
    } else {
        assert(current == 74 && n == 6 && stride == 12 && fabsf(position[0] + scale) < 1e-5f &&
               fabsf(position[1] + 2 * scale) < 1e-5f);
    }
    ++draws;
}
void glDrawElements(GLenum mode, GLsizei n, GLenum type, const GLvoid *p) {
    const unsigned short expected[] = {0, 2, 1, 2, 3, 1, 4, 6, 5, 6, 7, 5};
    assert(native_mesh && current == 74 && mode == GL_TRIANGLES && n == 6 * native_mesh &&
           type == GL_UNSIGNED_SHORT && !memcmp(p, expected, (size_t)n * sizeof(expected[0])));
    assert(stride == 12 && position[2] == 0 && (enabled & (1u << 3)));
    ++draws;
}
int main(void) {
    const float identity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float vertices[] = {1, 2, 3, 0, 1, 0, 4, 5, 6, 0, 1, 0, 7, 8, 9, 0, 1, 0};
    const float coverage[] = {.3f, .6f, .9f};
    float invalid[16];
    int before;
    assert(cr_stock_runtime_init_programs(load) && creates == 2 && loads == 2);
    assert(cr_stock_runtime_road_color(0) == 0x505050 &&
           cr_stock_runtime_road_color(1) == 0x787878);
    assert(!cr_stock_runtime_arrow(vertices, NULL, 3, 1, 1, 1, 1, 1));
    assert(cr_stock_runtime_camera(identity, identity));
    assert(cr_stock_runtime_arrow(vertices, NULL, 3, 1, 1, 1, 1, 0.5f));
    /* Literal vector independently matched by native SET_COLOR: BGR DE 8A 52.
     * Route color cannot be replaced by the caller's white RGB. */
    assert(fabsf(color[0] - 82 / 255.f) < 1e-6f && fabsf(color[1] - 138 / 255.f) < 1e-6f &&
           fabsf(color[2] - 222 / 255.f) < 1e-6f && color[3] == .5f && !enabled);
    assert(cr_stock_runtime_arrow(vertices, coverage, 3, 1, 0, 0, 0, .5f));
    assert(fabsf(color[0] - 82 / 255.0f) < 1e-6f && fabsf(color[2] - 222 / 255.0f) < 1e-6f);
    assert(fabsf(color[3] - .3f) < 1e-6f);
    assert(cr_stock_runtime_arrow(vertices, NULL, 3, 0, .1f, .2f, .3f, 1));
    assert(color[0] == .1f && color[1] == .2f && color[2] == .3f && color[3] == 1);
    assert(cr_stock_runtime_road(501, 1, 2) && draws == 4 && !enabled);
    assert(!memcmp(mvp[0], mvp[1], sizeof(mvp[0])));
    assert(ambient[0][0] == 0.4f && ambient[1][0] == 0.2f);
    assert(fabsf(light[0][2] - light[1][2]) < 1e-6f);
    /* Fixed XML/default vectors stay in shader space while the camera moves.
     * The normal/model matrices, rather than a separate light animation, carry
     * camera motion. These are GL receiver checks, not GPU pixel comparisons. */
    {
        const float rotated[] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        float old_mvp[16], old_diffuse[3], old_specular[3];
        memcpy(old_mvp, mvp[0], sizeof(old_mvp));
        memcpy(old_diffuse, light[0], sizeof(old_diffuse));
        memcpy(old_specular, specular_direction, sizeof(old_specular));
        assert(fabsf(old_diffuse[1] + 1 / sqrtf(26)) < 1e-6f);
        assert(fabsf(old_diffuse[2] - 5 / sqrtf(26)) < 1e-6f);
        assert(fabsf(old_specular[0] + 1 / sqrtf(2.81f)) < 1e-6f);
        assert(fabsf(old_specular[1] - .9f / sqrtf(2.81f)) < 1e-6f);
        assert(cr_stock_runtime_camera(rotated, rotated));
        assert(cr_stock_runtime_arrow(vertices, NULL, 3, 1, 1, 1, 1, 1));
        assert(memcmp(old_mvp, mvp[0], sizeof(old_mvp)));
        assert(!memcmp(old_diffuse, light[0], sizeof(old_diffuse)));
        assert(!memcmp(old_specular, specular_direction, sizeof(old_specular)));
        assert(cr_stock_runtime_road(501, 1, 2));
        assert(!memcmp(old_diffuse, light[1], sizeof(old_diffuse)));
    }
    {
        float points[18] = {0};
        for (unsigned i = 2; i < 18; i += 3) {
            points[i] = .05f;
        }
        float uv[12] = {0, 0, 1, 0, 1, 7, 0, 0, 1, 7, 0, 7};
        cr_stock_road_properties_t props = {{0, 0, -1}, 400, 750};
        native_quad = 1;
        assert(cr_stock_runtime_native_road(501, points, uv, &props, identity) && !enabled);
        before = writes;
        uv[11] = NAN;
        assert(!cr_stock_runtime_native_road(501, points, uv, &props, identity) &&
               before == writes);
        native_quad = 0;
    }
    {
        const float points[] = {0, 0, 0, 0, 70, 0, 5, 0, 0, 5, 70, 0};
        float uv[] = {0, 0, 0, 7, 1, 0, 1, 7};
        unsigned short indices[] = {0, 2, 1, 2, 3, 1};
        cr_stock_road_properties_t props = {{0, 0, -1}, 400, 750};
        native_mesh = 1;
        assert(cr_stock_runtime_native_road_mesh(501, points, uv, 4, indices, 6, &props, identity));
        assert(!enabled);
        before = writes;
        indices[5] = 4;
        assert(
            !cr_stock_runtime_native_road_mesh(501, points, uv, 4, indices, 6, &props, identity));
        indices[5] = 1;
        uv[7] = NAN;
        assert(
            !cr_stock_runtime_native_road_mesh(501, points, uv, 4, indices, 6, &props, identity));
        assert(
            !cr_stock_runtime_native_road_mesh(501, points, uv, 4, indices, 5, &props, identity));
        assert(!cr_stock_runtime_native_road_mesh(501, points, uv, 4, NULL, 6, &props, identity));
        assert(before == writes);
        native_mesh = 2;
        const float batch_points[] = {0,  0, 0, 0,  70, 0, 5,  0, 0, 5,  70, 0,
                                      10, 0, 0, 10, 70, 0, 15, 0, 0, 15, 70, 0};
        const float batch_uv[] = {0, 0, 0, 7, 1, 0, 1, 7, 0, 0, 0, 7, 1, 0, 1, 7};
        unsigned short batch_indices[] = {0, 2, 1, 2, 3, 1, 4, 6, 5, 6, 7, 5};
        assert(cr_stock_runtime_native_road_mesh(501, batch_points, batch_uv, 8, batch_indices, 12,
                                                 &props, identity) &&
               !enabled);
        before = writes;
        batch_indices[11] = 8;
        assert(!cr_stock_runtime_native_road_mesh(501, batch_points, batch_uv, 8, batch_indices, 12,
                                                  &props, identity) &&
               before == writes);
        native_mesh = 0;
    }
    use_fail = 1;
    before = writes;
    assert(!cr_stock_runtime_road(501, 1, 2) && writes == before);
    use_fail = 0;
    memcpy(invalid, identity, sizeof(invalid));
    invalid[0] = NAN;
    assert(!cr_stock_runtime_camera(invalid, identity) && !cr_stock_runtime_road(501, 1, 2));
    cr_stock_runtime_shutdown();
    assert(deletes == 2);
    creates = deletes = loads = 0;
    uv_missing = 1;
    assert(!cr_stock_runtime_init_programs(load) && deletes == 2);
    uv_missing = 0;
    creates = deletes = loads = 0;
    sampler_missing = 1;
    assert(!cr_stock_runtime_init_programs(load) && deletes == 2);
    return 0;
}
