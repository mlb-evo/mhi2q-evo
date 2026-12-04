/* GL receiver mock only: validates calls/data/lifetime, never GPU execution. */
#include "../src/maneuver_render/stock_specular.h"
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>

static const char *const names[] = {
    "u_color",        "u_lightVec",  "u_ambient",       "u_modelViewMatrix",
    "u_normalMatrix", "u_shininess", "u_specularColor", "u_specularLightDirection",
    "u_mvpMatrix"};
static const unsigned char binary[] = {0, 1, 2, 255, 0};
static int creates, deletes, loads, writes, uses, count = 2, linked = 1, missing = -1;
static int create_fail, binary_fail, query_fail, upload_fail, use_fail;
static GLenum pending_error;
static int missing_attribute = -1, attribute_collision, bind_fail, draw_fail;
static int arrays_enabled, pointer_calls, draws;
static cr_stock_kdk_arrow_t arrow;
static int triangle_mode;
static float triangle_vertices[36];
GLint glGetAttribLocation(GLuint program, const GLchar *name) {
    int which = !strcmp(name, "a_position") ? 0 : !strcmp(name, "a_normal") ? 1 : -1;
    assert(program == 73 && which >= 0);
    return which == missing_attribute ? -1 : attribute_collision ? 3 : which ? 7 : 3;
}
void glBindBuffer(GLenum target, GLuint buffer) {
    assert((target == GL_ARRAY_BUFFER || target == GL_ELEMENT_ARRAY_BUFFER) && buffer == 0);
    if (bind_fail) {
        pending_error = GL_INVALID_OPERATION;
    }
}
void glEnableVertexAttribArray(GLuint index) {
    assert(index == 3 || index == 7);
    arrays_enabled |= 1 << index;
}
void glDisableVertexAttribArray(GLuint index) {
    assert(index == 3 || index == 7);
    arrays_enabled &= ~(1 << index);
}
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized,
                           GLsizei stride, const GLvoid *pointer) {
    assert((index == 3 || index == 7) && size == 3 && type == 0x1406 && !normalized);
    assert(arrays_enabled == ((1 << 3) | (1 << 7)));
    if (triangle_mode) {
        assert(stride == 24 && pointer == triangle_vertices + (index == 3 ? 0 : 3));
    } else {
        assert(stride == 12);
        assert(pointer ==
               (index == 3 ? (const void *)arrow.vertices : (const void *)arrow.normals));
    }
    ++pointer_calls;
}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices) {
    assert(mode == 4 && count == 3 && type == 0x1403 && indices == arrow.indices);
    assert(pointer_calls == 2 && arrays_enabled == ((1 << 3) | (1 << 7)));
    ++draws;
    if (draw_fail) {
        pending_error = GL_INVALID_OPERATION;
    }
}
void glDrawArrays(GLenum mode, GLint first, GLsizei n) {
    assert(triangle_mode && mode == 4 && (first == 0 || first == 3) && n == 3);
    assert(arrays_enabled == ((1 << 3) | (1 << 7)));
    ++draws;
    if (draw_fail) {
        pending_error = GL_INVALID_OPERATION;
    }
}
static GLint advertised = 0x8740;
static int bad_uniform_type, extra_uniform;
static float received[9][16];
static int received_count[9];
int cp_log_puts(const char *line) {
    (void)line;
    return 0;
}
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
GLenum glGetError(void) {
    GLenum e = pending_error;
    pending_error = GL_NO_ERROR;
    return e;
}
void glGetIntegerv(GLenum pname, GLint *data) {
    if (query_fail) {
        pending_error = GL_INVALID_ENUM;
    }
    if (pname == 0x87fe) {
        *data = count;
    } else {
        assert(pname == 0x87ff && count == 2);
        data[0] = 0x9999;
        data[1] = advertised;
    }
}
GLuint glCreateProgram(void) {
    ++creates;
    return create_fail ? 0 : 73;
}
void glDeleteProgram(GLuint program) {
    assert(program == 73);
    ++deletes;
}
static void GL_APIENTRY load(GLuint program, GLenum format, const void *data, GLint length) {
    assert(program == 73 && format == 0x8740 && length == 5 && !memcmp(data, binary, 5));
    ++loads;
    if (binary_fail) {
        pending_error = GL_INVALID_OPERATION;
    }
}
void glGetProgramiv(GLuint program, GLenum pname, GLint *value) {
    assert(program == 73);
    if (pname == GL_LINK_STATUS) {
        *value = linked;
    } else {
        assert(pname == GL_ACTIVE_UNIFORMS);
        *value = 9 + extra_uniform;
    }
}
void glGetProgramInfoLog(GLuint program, GLsizei capacity, GLsizei *length, GLchar *text) {
    const char detail[] = "mock incompatible binary";
    assert(program == 73 && capacity >= (GLsizei)sizeof(detail));
    memcpy(text, detail, sizeof(detail));
    if (length) {
        *length = sizeof(detail) - 1;
    }
}
void glGetActiveUniform(GLuint program, GLuint index, GLsizei capacity, GLsizei *length,
                        GLint *size, GLenum *type, GLchar *name) {
    static const GLenum types[] = {GL_FLOAT_VEC4, GL_FLOAT_VEC3, GL_FLOAT_VEC2,
                                   GL_FLOAT_MAT4, GL_FLOAT_MAT4, GL_FLOAT,
                                   GL_FLOAT_VEC3, GL_FLOAT_VEC3, GL_FLOAT_MAT4};
    unsigned actual = 8 - index; /* Reflection order need not equal table order. */
    assert(program == 73 && index < 9 && capacity > (GLsizei)strlen(names[actual]));
    strcpy(name, names[actual]);
    *length = (GLsizei)strlen(name);
    *size = 1;
    *type = ((bad_uniform_type == 1 && actual == 4) || (bad_uniform_type == 2 && actual == 8))
                ? GL_FLOAT_MAT3
                : types[actual];
}
GLint glGetUniformLocation(GLuint program, const GLchar *name) {
    int i;
    assert(program == 73);
    for (i = 0; i < 9; ++i) {
        if (!strcmp(name, names[i])) {
            return i == missing ? -1 : 100 + 7 * i;
        }
    }
    assert(0);
    return -1;
}
void glUseProgram(GLuint program) {
    assert(program == 73);
    ++uses;
    if (use_fail) {
        pending_error = GL_INVALID_OPERATION;
    }
}
static void receive(GLint location, GLsizei count_values, const GLfloat *v, int n) {
    int index = (location - 100) / 7;
    assert(index >= 0 && index < 9 && location == 100 + index * 7 && count_values == 1);
    assert((triangle_mode && index == 0) || received_count[index] == 0);
    received_count[index] = n;
    memcpy(received[index], v, (size_t)n * sizeof(float));
    ++writes;
    if (upload_fail) {
        pending_error = GL_INVALID_OPERATION;
    }
}
void glUniform4fv(GLint l, GLsizei n, const GLfloat *v) {
    assert(l == 100);
    receive(l, n, v, 4);
}
void glUniform3fv(GLint l, GLsizei n, const GLfloat *v) {
    assert(l == 107 || l == 142 || l == 149);
    receive(l, n, v, 3);
}
void glUniform2fv(GLint l, GLsizei n, const GLfloat *v) {
    assert(l == 114);
    receive(l, n, v, 2);
}
void glUniform1f(GLint l, GLfloat v) {
    assert(l == 135);
    receive(l, 1, &v, 1);
}
void glUniformMatrix4fv(GLint l, GLsizei n, GLboolean transpose, const GLfloat *v) {
    assert((l == 121 || l == 128 || l == 156) && transpose == GL_FALSE);
    receive(l, n, v, 16);
}
void glUniformMatrix3fv(GLint l, GLsizei n, GLboolean transpose, const GLfloat *v) {
    (void)l;
    (void)n;
    (void)transpose;
    (void)v;
    assert(0);
}
static void reset_writes(void) {
    writes = uses = 0;
    draws = pointer_calls = arrays_enabled = 0;
    memset(received, 0, sizeof(received));
    memset(received_count, 0, sizeof(received_count));
}
int main(void) {
    cr_stock_material_t m;
    cr_stock_specular_t *pass;
    cr_stock_specular_properties_t p = {{0, 3, 4}, {2, 0, 0}, 0.25f, 0.5f, 24};
    cr_stock_specular_uniforms_t u;
    const unsigned char bgr[] = {222, 138, 82};
    float model[16], normal[16], mvp[16];
    int i, before;
    memset(&m, 0, sizeof(m));
    strcpy(m.version, "8.1.4");
    m.binary_format = 0x8740;
    m.program.data = (unsigned char *)binary;
    m.program.size = sizeof(binary);
    m.uniform_count = 8;
    /* Permuted names and non-sequential GL locations expose index assumptions. */
    for (i = 0; i < 8; ++i) {
        strcpy(m.uniforms[i], names[7 - i]);
    }
    pass = cr_stock_specular_create(&m, load);
    assert(pass && creates == 1 && loads == 1 && cr_stock_specular_program(pass) == 73);
    for (i = 0; i < 16; ++i) {
        model[i] = (float)(i + 1);
    }
    for (i = 0; i < 16; ++i) {
        normal[i] = (float)(i + 21);
        mvp[i] = (float)(i + 41);
    }
    assert(cr_stock_specular_prepare(&p, model, normal, mvp, bgr, &u));
    reset_writes();
    assert(cr_stock_specular_apply(pass, &u) && writes == 9 && uses == 1);
    assert(!memcmp(received[3], model, sizeof(model)) &&
           !memcmp(received[4], normal, sizeof(normal)));
    assert(!memcmp(received[0], u.color, sizeof(u.color)) &&
           !memcmp(received[1], u.light, sizeof(u.light)));
    assert(!memcmp(received[2], u.ambient, sizeof(u.ambient)) && received[5][0] == u.shininess);
    assert(!memcmp(received[6], u.specular_color, sizeof(u.specular_color)));
    assert(!memcmp(received[7], u.specular_direction, sizeof(u.specular_direction)));
    assert(!memcmp(received[8], mvp, sizeof(mvp)));
    reset_writes();
    u.mvp[15] = NAN;
    assert(!cr_stock_specular_apply(pass, &u) && !writes && !uses);
    u.mvp[15] = 56;
    reset_writes();
    u.normal[8] = NAN;
    assert(!cr_stock_specular_apply(pass, &u) && !writes && !uses);
    u.normal[8] = 29;
    pending_error = GL_INVALID_OPERATION;
    assert(!cr_stock_specular_apply(pass, &u) && !writes && !uses);
    use_fail = 1;
    assert(!cr_stock_specular_apply(pass, &u) && !writes);
    use_fail = 0;
    reset_writes();
    upload_fail = 1;
    assert(!cr_stock_specular_apply(pass, &u));
    upload_fail = 0;
    reset_writes();
    arrow.vertex_count = 3;
    arrow.index_count = 3;
    arrow.vertices[1].x = 1;
    arrow.vertices[2].y = 1;
    arrow.normals[0].z = arrow.normals[1].z = arrow.normals[2].z = 1;
    arrow.indices[0] = 0;
    arrow.indices[1] = 1;
    arrow.indices[2] = 2;
    assert(cr_stock_specular_draw_arrow(pass, &arrow, &u));
    assert(draws == 1 && pointer_calls == 2 && arrays_enabled == 0);
    reset_writes();
    bind_fail = 1;
    assert(!cr_stock_specular_draw_arrow(pass, &arrow, &u) && draws == 0 && arrays_enabled == 0);
    bind_fail = 0;
    reset_writes();
    draw_fail = 1;
    assert(!cr_stock_specular_draw_arrow(pass, &arrow, &u) && draws == 1 && arrays_enabled == 0);
    draw_fail = 0;
    reset_writes();
    arrow.indices[2] = 3;
    assert(!cr_stock_specular_draw_arrow(pass, &arrow, &u) && !writes && !uses && !pointer_calls);
    arrow.indices[2] = 2;
    arrow.normals[1].x = NAN;
    assert(!cr_stock_specular_draw_arrow(pass, &arrow, &u) && !uses);
    arrow.normals[1].x = 0;
    arrow.vertex_count = CR_STOCK_KDK_ARROW_VERTICES + 1;
    assert(!cr_stock_specular_draw_arrow(pass, &arrow, &u) && !uses);
    arrow.vertex_count = 3;
    arrow.index_count = 2;
    assert(!cr_stock_specular_draw_arrow(pass, &arrow, &u) && !uses);
    triangle_mode = 1;
    {
        float face_colors[] = {1, 0, 0, 1, 0, 1, 0, 0.5f};
        reset_writes();
        assert(cr_stock_specular_draw_triangles(pass, triangle_vertices, 6, face_colors, &u));
        assert(draws == 2 && uses == 1 && writes == 11 && arrays_enabled == 0);
        assert(received[0][0] == 0 && received[0][1] == 1 && received[0][3] == 0.5f);
        reset_writes();
        triangle_vertices[35] = NAN;
        assert(!cr_stock_specular_draw_triangles(pass, triangle_vertices, 6, face_colors, &u) &&
               !uses);
        triangle_vertices[35] = 0;
        face_colors[7] = NAN;
        assert(!cr_stock_specular_draw_triangles(pass, triangle_vertices, 6, face_colors, &u) &&
               !uses);
        face_colors[7] = 1;
        draw_fail = 1;
        assert(!cr_stock_specular_draw_triangles(pass, triangle_vertices, 6, face_colors, &u) &&
               draws == 1 && !arrays_enabled);
        draw_fail = 0;
    }
    triangle_mode = 0;
    cr_stock_specular_destroy(pass);
    assert(deletes == 1);
    cr_stock_specular_destroy(NULL);
    assert(!cr_stock_specular_program(NULL));
    before = creates;
    assert(!cr_stock_specular_create(&m, NULL));
    count = 0;
    assert(!cr_stock_specular_create(&m, load));
    count = 1000;
    assert(!cr_stock_specular_create(&m, load));
    count = 2;
    advertised = 0x9999;
    assert(!cr_stock_specular_create(&m, load));
    advertised = 0x8740;
    query_fail = 1;
    assert(!cr_stock_specular_create(&m, load));
    query_fail = 0;
    pending_error = GL_INVALID_OPERATION;
    assert(!cr_stock_specular_create(&m, load));
    assert(creates == before);
    create_fail = 1;
    assert(!cr_stock_specular_create(&m, load));
    create_fail = 0;
    linked = 0;
    assert(!cr_stock_specular_create(&m, load));
    linked = 1;
    binary_fail = 1;
    assert(!cr_stock_specular_create(&m, load));
    binary_fail = 0;
    for (i = 0; i < 9; ++i) {
        missing = i;
        assert(!cr_stock_specular_create(&m, load));
    }
    missing = -1;
    bad_uniform_type = 1;
    assert(!cr_stock_specular_create(&m, load));
    bad_uniform_type = 2;
    assert(!cr_stock_specular_create(&m, load));
    bad_uniform_type = 0;
    extra_uniform = -1;
    assert(!cr_stock_specular_create(&m, load));
    extra_uniform = 1;
    assert(!cr_stock_specular_create(&m, load));
    extra_uniform = 0;
    missing_attribute = 0;
    assert(!cr_stock_specular_create(&m, load));
    missing_attribute = 1;
    assert(!cr_stock_specular_create(&m, load));
    missing_attribute = -1;
    attribute_collision = 1;
    assert(!cr_stock_specular_create(&m, load));
    attribute_collision = 0;
    assert(deletes == creates - 1); /* A zero create handle has no owned program. */
    before = creates;
    m.uniform_count = 7;
    assert(!cr_stock_specular_create(&m, load));
    m.uniform_count = 9;
    assert(!cr_stock_specular_create(&m, load));
    m.uniform_count = 8;
    strcpy(m.uniforms[0], m.uniforms[1]);
    assert(!cr_stock_specular_create(&m, load));
    assert(creates == before);
    return 0;
}
