/* Integration with real CPU geometry/resources and synthetic GL receivers.
 * No graphics driver or proprietary payload is required. */
#include "../tools/maneuver/research/stock_scene.h"
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static const char *const road_names[] = {"u_color",    "u_lightVec", "u_ambient",
                                         "u_fogStart", "u_fogEnd",   "u_mvpMatrix"};
static const char *const arrow_names[] = {
    "u_color",        "u_lightVec",  "u_ambient",       "u_modelViewMatrix",
    "u_normalMatrix", "u_shininess", "u_specularColor", "u_specularLightDirection",
    "u_mvpMatrix"};
static const GLenum road_types[] = {GL_FLOAT_VEC4, GL_FLOAT_VEC3, GL_FLOAT_VEC2,
                                    GL_FLOAT,      GL_FLOAT,      GL_FLOAT_MAT4};
static const GLenum arrow_types[] = {GL_FLOAT_VEC4, GL_FLOAT_VEC3, GL_FLOAT_VEC2,
                                     GL_FLOAT_MAT4, GL_FLOAT_MAT4, GL_FLOAT,
                                     GL_FLOAT_VEC3, GL_FLOAT_VEC3, GL_FLOAT_MAT4};
static const char xml[] =
    "<ExitViewConfig>"
    "<sizeArray name='LaneWidth' value='18 16 14 12 11 5 4.5'/>"
    "<sizeArray name='BorderMarkingWidth' value='3 3 3 3 3 3 3'/>"
    "<bool name='ConsiderLaneNumberForStreetWidth' value='0'/>"
    "<colorArray name='RoadColor' value='0x505050 0x505050 0x505050 0x505050 0x505050 0x505050 "
    "0x505050'/>"
    "<colorArray name='BorderMarkingColor' value='0x787878 0x787878 0x787878 0x787878 0x787878 "
    "0x787878 0x787878'/>"
    "<size name='ArrowLineWidth' value='10'/><size name='ArrowHeadWidth' value='20'/>"
    "<size name='ArrowHeadLength' value='30'/><size name='ArrowHeight' value='3'/>"
    "<size name='ArrowBevelRadius' value='0.5'/><color name='RecommendedArrowColor' "
    "value='0x528ade'/>"
    "<bool name='UseRouteColorFromMapConfig' value='0'/><bool name='ArrowUse3DArrow' value='1'/>"
    "<position name='CameraPosition' x='0' y='-430' z='300'/>"
    "<position name='CameraTarget' x='0' y='0' z='0'/><float name='CameraScale' value='1'/>"
    "<size name='CameraAngle' value='27'/><float name='CameraNearD' value='10'/><float "
    "name='CameraFarD' value='1025'/>"
    "<position name='LightDirection' x='0' y='3' z='4'/><bool name='FadeEdges' value='1'/>"
    "<size name='FogStart' value='700'/><size name='FogEnd' value='1400'/><bool name='DrawGround' "
    "value='0'/>"
    "</ExitViewConfig>";
static cr_stock_scene_frame_t frame;
static GLenum error;
static GLuint current;
static int created, deleted, loads, use_fail, upload_fail, bind_fail, draw_fail, bad_type, missing,
    writes, road_draws, arrow_draws;
static int position_enabled, normal_enabled, states;
static unsigned enabled_caps, disabled_caps;
static const cr_stock_kdk_point_t *positions;
static float color[4], received[2][9][16];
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
    error = GL_NO_ERROR;
    return e;
}
void glGetIntegerv(GLenum name, GLint *value) {
    assert(name == 0x87fe || name == 0x87ff);
    *value = name == 0x87fe ? 1 : 0x8740;
}
GLuint glCreateProgram(void) {
    return (GLuint)(73 + created++);
}
void glDeleteProgram(GLuint p) {
    assert(p == 73 || p == 74);
    ++deleted;
}
static void GL_APIENTRY load(GLuint p, GLenum format, const void *bytes, GLint size) {
    static const unsigned char binary[] = {0, 1, 2, 255, 0};
    assert((p == 73 || p == 74) && format == 0x8740 && size == 5 && !memcmp(bytes, binary, 5));
    ++loads;
}
void glGetProgramiv(GLuint p, GLenum name, GLint *value) {
    assert(p == 73 || p == 74);
    assert(name == GL_LINK_STATUS || name == GL_ACTIVE_UNIFORMS);
    *value = name == GL_LINK_STATUS ? 1 : p == 73 ? 6 : 9;
}
void glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *size, GLchar *s) {
    (void)p;
    (void)n;
    (void)size;
    *s = 0;
}
void glGetActiveUniform(GLuint p, GLuint index, GLsizei capacity, GLsizei *length, GLint *size,
                        GLenum *type, GLchar *name) {
    unsigned at = (p == 73 ? 5 : 8) - index;
    const char *s = p == 73 ? road_names[at] : arrow_names[at];
    assert(capacity > (GLsizei)strlen(s));
    strcpy(name, s);
    *length = (GLsizei)strlen(s);
    *size = 1;
    *type = bad_type == (int)p ? GL_INT : p == 73 ? road_types[at] : arrow_types[at];
}
GLint glGetUniformLocation(GLuint p, const GLchar *name) {
    int i, count = p == 73 ? 6 : 9;
    for (i = 0; i < count; ++i) {
        if (!strcmp(name, p == 73 ? road_names[i] : arrow_names[i])) {
            return missing == i && p == 73 ? -1 : 100 + i * 7;
        }
    }
    assert(0);
    return -1;
}
GLint glGetAttribLocation(GLuint p, const GLchar *name) {
    (void)p;
    assert(!strcmp(name, "a_position") || !strcmp(name, "a_normal"));
    return !strcmp(name, "a_position") ? 3 : 7;
}
void glUseProgram(GLuint p) {
    current = p;
    if (use_fail) {
        error = GL_INVALID_OPERATION;
    }
}
static void receive(GLint location, GLsizei count, const float *v, size_t n) {
    int i = (location - 100) / 7;
    assert((current == 73 || current == 74) && count == 1 && i >= 0 && i < 9 &&
           location == 100 + 7 * i);
    memcpy(received[current - 73][i], v, n * sizeof(float));
    ++writes;
    if (upload_fail) {
        error = GL_INVALID_OPERATION;
    }
}
void glUniform4fv(GLint l, GLsizei n, const GLfloat *v) {
    memcpy(color, v, sizeof(color));
    receive(l, n, v, 4);
}
void glUniform3fv(GLint l, GLsizei n, const GLfloat *v) {
    receive(l, n, v, 3);
}
void glUniform2fv(GLint l, GLsizei n, const GLfloat *v) {
    receive(l, n, v, 2);
}
void glUniform1f(GLint l, GLfloat v) {
    receive(l, 1, &v, 1);
}
void glUniformMatrix4fv(GLint l, GLsizei n, GLboolean t, const GLfloat *v) {
    assert(!t);
    receive(l, n, v, 16);
}
void glBindBuffer(GLenum target, GLuint buffer) {
    assert((target == GL_ARRAY_BUFFER || target == GL_ELEMENT_ARRAY_BUFFER) && !buffer);
    if (bind_fail) {
        error = GL_INVALID_OPERATION;
    }
}
void glEnableVertexAttribArray(GLuint i) {
    assert(i == 3 || i == 7);
    if (i == 3) {
        position_enabled = 1;
    } else {
        normal_enabled = 1;
    }
}
void glDisableVertexAttribArray(GLuint i) {
    assert(i == 3 || i == 7);
    if (i == 3) {
        position_enabled = 0;
    } else {
        normal_enabled = 0;
    }
}
void glVertexAttrib3f(GLuint i, GLfloat x, GLfloat y, GLfloat z) {
    assert(i == 7 && x == 0 && y == 0 && z == 1 && !normal_enabled);
}
void glVertexAttribPointer(GLuint i, GLint n, GLenum type, GLboolean normalized, GLsizei stride,
                           const GLvoid *p) {
    assert((i == 3 || i == 7) && n == 3 && type == GL_FLOAT && !normalized && stride == 12);
    if (i == 3) {
        positions = p;
    }
    if (current == 74) {
        assert(p ==
               (i == 3 ? (const void *)frame.arrow.vertices : (const void *)frame.arrow.normals));
    }
}
void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    int i;
    assert(current == 73 && mode == GL_TRIANGLES && count > 0 && count % 3 == 0 && first % 3 == 0 &&
           position_enabled && !normal_enabled && !arrow_draws);
    for (i = first; i < first + count; ++i) {
        uint32_t c = frame.road.triangles[i / 3].color;
        assert(!memcmp(positions + i, &frame.road.triangles[i / 3].p[i % 3], sizeof(*positions)));
        assert(fabsf(color[0] - ((c >> 16) & 255) / 255.0f) < 1e-6f &&
               fabsf(color[2] - (c & 255) / 255.0f) < 1e-6f && color[3] == 1);
    }
    ++road_draws;
    if (draw_fail) {
        error = GL_INVALID_OPERATION;
    }
}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *p) {
    assert(current == 74 && mode == GL_TRIANGLES && count == (GLsizei)frame.arrow.index_count &&
           type == GL_UNSIGNED_SHORT && p == frame.arrow.indices && position_enabled &&
           normal_enabled && road_draws);
    ++arrow_draws;
}
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    assert(x == 0 && y == 0 && w == 328 && h == 181);
    states |= 1;
}
void glDisable(GLenum cap) {
    assert(cap == GL_SCISSOR_TEST || cap == GL_STENCIL_TEST || cap == GL_POLYGON_OFFSET_FILL);
    disabled_caps |= cap == GL_SCISSOR_TEST ? 1u : cap == GL_STENCIL_TEST ? 2u : 4u;
    states |= 2;
}
void glEnable(GLenum cap) {
    assert(cap == GL_DEPTH_TEST || cap == GL_CULL_FACE || cap == GL_BLEND);
    enabled_caps |= cap == GL_DEPTH_TEST ? 1u : cap == GL_CULL_FACE ? 2u : 4u;
    states |= 4;
}
void glColorMask(GLboolean a, GLboolean b, GLboolean c, GLboolean d) {
    assert(a && b && c && d);
    states |= 8;
}
void glDepthMask(GLboolean value) {
    assert(value);
    states |= 16;
}
void glDepthRange(GLdouble near_d, GLdouble far_d) {
    assert(near_d == 0 && far_d == 1);
}
void glDepthFunc(GLenum value) {
    assert(value == GL_LESS);
    states |= 32;
}
void glCullFace(GLenum value) {
    assert(value == GL_BACK);
    states |= 64;
}
void glFrontFace(GLenum value) {
    assert(value == GL_CCW);
    states |= 128;
}
void glBlendEquation(GLenum value) {
    assert(value == GL_FUNC_ADD);
    states |= 256;
}
void glBlendFunc(GLenum a, GLenum b) {
    assert(a == GL_SRC_ALPHA && b == GL_ONE_MINUS_SRC_ALPHA);
    states |= 512;
}
static void reset(void) {
    created = deleted = loads = writes = road_draws = arrow_draws = states = 0;
    missing = -1;
    bad_type = 0;
}
/* Synthetic sections for integration; the independent codec vectors live in
 * stock_material_test.c and native comparisons use saved original materials. */
static void word(FILE *f, unsigned v) {
    unsigned i;
    for (i = 0; i < 4; ++i) {
        assert(fputc((int)((v >> (8 * i)) & 255), f) != EOF);
    }
}
static void block(FILE *f, unsigned tag, const unsigned char *bytes, size_t n, int encoded) {
    size_t i;
    unsigned state = 0x89;
    word(f, tag);
    word(f, (unsigned)n + 8);
    for (i = 0; i < n; ++i) {
        assert(fputc(encoded ? bytes[i] ^ state : bytes[i], f) != EOF);
        state = (state + bytes[i] + 1) & 255;
    }
}
static void resource(const char *path, const char *const *names, size_t count) {
    static const unsigned char version[] = {'8', '.', '1', '.', '4', 0, 0, 0},
                               format[] = {0x40, 0x87, 0, 0}, program[] = {0, 1, 2, 255, 0};
    unsigned char table[512];
    size_t at = 0, i;
    FILE *f = fopen(path, "wb");
    assert(f);
    for (i = 0; i < count; ++i) {
        size_t n = strlen(names[i]);
        memcpy(table + at, names[i], n);
        at += n;
        if (i + 1 < count) {
            table[at++] = 0;
        }
    }
    block(f, 0, version, sizeof(version), 0);
    block(f, 6, format, sizeof(format), 0);
    block(f, 4, table, at, 1);
    block(f, 8, program, sizeof(program), 1);
    assert(!fclose(f));
}
int main(void) {
    char root[] = "/tmp/stock-scene-XXXXXX", dir[256], road_file[256], arrow_file[256];
    cr_stock_kdk_t *doc;
    cr_stock_kdk_road_t roads[3] = {0};
    const float up[] = {0, 0, 1};
    cr_stock_scene_t *scene;
    size_t i;
    int before;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    for (i = 0; i < 3; ++i) {
        roads[i].axis.count = 2;
        roads[i].road_class = 4;
    }
    roads[0].axis.points[1].y = -120;
    roads[1].axis.points[1].y = 100;
    roads[2].axis.points[1].x = 130;
    assert(cr_stock_scene_prepare(doc, roads, 3, 0, 2, up, 328, 181, &frame));
    assert(frame.width == 328 && frame.height == 181 && frame.road.count > 6 &&
           frame.arrow.vertex_count > 50);
    assert(frame.arrow_uniforms.ambient[0] == 0.4f && frame.road_properties.fog_start == 700);
    assert(!cr_stock_scene_prepare(doc, roads, 3, 0, 0, up, 328, 181, &frame));
    assert(frame.width == 0 && frame.road.count == 0 && frame.arrow.vertex_count == 0);
    assert(cr_stock_scene_prepare(doc, roads, 3, 0, 2, up, 328, 181, &frame));
    assert(mkdtemp(root));
    assert(snprintf(dir, sizeof(dir), "%s/materials", root) > 0);
    assert(!mkdir(dir, 0700));
    assert(snprintf(road_file, sizeof(road_file), "%s/colorfadeoutlighting.mtlbin", dir) > 0);
    assert(snprintf(arrow_file, sizeof(arrow_file), "%s/colorspecular.mtlbin", dir) > 0);
    resource(road_file, road_names, 5);
    resource(arrow_file, arrow_names, 8);
    reset();
    scene = cr_stock_scene_create(root, load);
    assert(scene && created == 2 && loads == 2);
    assert(cr_stock_scene_draw(scene, &frame) && road_draws > 2 && arrow_draws == 1 &&
           states == 1023 && enabled_caps == 7 && disabled_caps == 7 && !position_enabled &&
           !normal_enabled);
    assert(fabsf(received[0][1][1] + 0.6f) < 1e-6f && received[0][2][0] == 0.2f);
    assert(fabsf(received[0][3][0] + 1.0f / 700) < 1e-8f && received[0][4][0] == 2);
    assert(!memcmp(received[0][5], frame.camera.view_projection, 16 * sizeof(float)));
    assert(!memcmp(received[1][8], frame.camera.view_projection, 16 * sizeof(float)));
    assert(received[1][2][0] == 0.4f);
    before = road_draws;
    frame.road.triangles[frame.road.count - 1].p[2].z = 1;
    assert(!cr_stock_scene_draw(scene, &frame) && road_draws == before);
    frame.road.triangles[frame.road.count - 1].p[2].z = 0;
    road_draws = arrow_draws = 0;
    use_fail = 1;
    before = writes;
    assert(!cr_stock_scene_draw(scene, &frame) && !road_draws && !arrow_draws && writes == before);
    use_fail = 0;
    upload_fail = 1;
    assert(!cr_stock_scene_draw(scene, &frame) && !road_draws && !arrow_draws &&
           !position_enabled && !normal_enabled);
    upload_fail = 0;
    bind_fail = 1;
    assert(!cr_stock_scene_draw(scene, &frame) && !road_draws && !arrow_draws &&
           !position_enabled && !normal_enabled);
    bind_fail = 0;
    draw_fail = 1;
    assert(!cr_stock_scene_draw(scene, &frame) && road_draws == 1 && !arrow_draws &&
           !position_enabled && !normal_enabled);
    draw_fail = 0;
    cr_stock_scene_destroy(scene);
    assert(deleted == 2);
    reset();
    bad_type = 74;
    assert(!cr_stock_scene_create(root, load) && created == 2 && deleted == 2);
    reset();
    bad_type = 73;
    assert(!cr_stock_scene_create(root, load) && created == 1 && deleted == 1);
    for (i = 0; i < 6; ++i) {
        reset();
        missing = (int)i;
        assert(!cr_stock_scene_create(root, load) && created == 1 && deleted == 1);
    }
    assert(!unlink(arrow_file));
    reset();
    assert(!cr_stock_scene_create(root, load) && created == 1 && deleted == 1);
    assert(!unlink(road_file) && !rmdir(dir) && !rmdir(root));
    cr_stock_kdk_free(doc);
    return 0;
}
