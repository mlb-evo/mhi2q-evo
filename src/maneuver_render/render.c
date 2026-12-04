/*
 * OpenGL rendering -- single-FBO painter's algorithm architecture.
 *
 * 2 mask FBOs (flat 2D, no lighting):
 *   FBO_ROAD_CURRENT -- current road: white outline, grey fill on top
 *               (painter's algorithm -- fill overwrites interior, border remains)
 *   FBO_ROAD_NEXT -- next road mask during handoff; not a route/shadow mask
 *
 * Compositing pipeline:
 *   1. Render 3D ground-plane quad textured with road FBO (tex_mode 7 reads FBO RGB)
 *   2. Route mesh (extruded 3D)
 *
 * All maneuver coordinates remain 2D (x, y). Internally mapped to 3D:
 *   2D x -> 3D x (left-right)
 *   2D y -> 3D z (depth: y=-0.55 near camera, y=0.55 far)
 *   3D y  = extrusion height (0=ground, H=top)
 *
 * Uses GLES2-compatible subset (shaders, no fixed-function).
 *
 * Copyright (c) 2026 LuKa (@LuKa_dev)
 */

#include "../common/async_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "gl_compat.h"
#define GLPC_DIR "/mnt/persist/var/app/luka_carplay_maneuver"
#include "gl_program_cache.h"
#include "render.h"
#include "stock_runtime.h"
#include "stock_original.h"
#include "stock_bitmap.h"
#include "stock_exit_scene.h"
#include "stock_kdk_camera.h"
#include "visual_style.h"
#include "protocol.h"
#include "maneuver.h"
#include "visible_area.h"
#include "lane_panel.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ================================================================
 * 3D Configuration
 * ================================================================ */

#define EXTRUDE_H 0.03f      /* active extrusion height */
#define RAISE_BASE 0.03f     /* active floats this much above grey */
#define Z_BIAS_STEP 0.00001f /* depth bias per draw (layer ordering) */

/* ================================================================
 * 4×4 matrix math (column-major, OpenGL convention)
 *
 * Layout: m[col*4 + row]
 * ================================================================ */

static void mat4_zero(float *m) {
    memset(m, 0, 16 * sizeof(float));
}

static void mat4_mul(float *out, const float *a, const float *b) {
    float tmp[16];
    int c, r, k;
    for (c = 0; c < 4; c++) {
        for (r = 0; r < 4; r++) {
            float s = 0;
            for (k = 0; k < 4; k++) {
                s += a[k * 4 + r] * b[c * 4 + k];
            }
            tmp[c * 4 + r] = s;
        }
    }
    memcpy(out, tmp, sizeof(tmp));
}

static void mat4_ortho(float *m, float l, float r, float b, float t, float n, float f) {
    mat4_zero(m);
    m[0] = 2.0f / (r - l);
    m[5] = 2.0f / (t - b);
    m[10] = -2.0f / (f - n);
    m[12] = -(r + l) / (r - l);
    m[13] = -(t + b) / (t - b);
    m[14] = -(f + n) / (f - n);
    m[15] = 1.0f;
}

/* ================================================================
 * Shader program -- 3D with directional lighting
 *
 * Two pass families replace the former all-in-one mode switch:
 *   lit: 3D route geometry and the textured road FBO;
 *   flat: masks, overlay, arrival sprite and final framebuffer blit.
 * ================================================================ */

static GLuint g_program = 0;
static GLuint g_flat_program = 0;
enum { PASS_LIT = 0, PASS_FLAT = 1 };
static int g_active_pass = PASS_LIT;
static GLint g_flat_attr_pos = -1, g_flat_attr_uv = -1;
static GLint g_flat_mvp = -1, g_flat_zbias = -1, g_flat_mode = -1;
static GLint g_flat_color = -1, g_flat_tex = -1, g_flat_alpha = -1, g_flat_entry_fade = -1;
static float g_flat_entry_value[4];
static GLuint g_cutout_program = 0;
static GLint g_cutout_attr = -1, g_cutout_size = -1;
static GLint g_cutout_rect = -1, g_cutout_feather = -1, g_cutout_opacity = -1;
void render_set_mask_direction_fade(float x, float y, float dx, float dy, float span) {
    g_flat_entry_value[0] = dx;
    g_flat_entry_value[1] = dy;
    g_flat_entry_value[2] = -(x * dx + y * dy);
    g_flat_entry_value[3] = span > 1e-6f ? 1.0f / span : 0.0f;
    if (g_active_pass == PASS_FLAT) {
        glUniform4fv(g_flat_entry_fade, 1, g_flat_entry_value);
    }
}
void render_set_mask_entry_fade(float start, float span) {
    render_set_mask_direction_fade(0, start, 0, 1, span);
}
static float g_global_alpha = 1.0f;

static int g_fb_w = 640, g_fb_h = 400;
static int g_win_w = 640, g_win_h = 400; /* actual window buffer size (pre-SSAA) */
float g_3d_offset_adjust = -0.10f;       /* perspective popup framing adjustment */
static float g_z_bias = 0.0f;

/* Mask cache dirty flag */
static int g_masks_dirty = 1;

/* Full native eye/target pose, including temporal radius correction. */
static cr_stock_camera_pose_t g_camera_pose;
static render_material_t g_active_material = RENDER_MAT_GENERIC_SOLID;

/* Stored MVPs for composite pass */
static float g_transition_view[16];
static int g_frame_valid = 1, g_mask_is_road;
static float g_mvp_current[16]; /* perspective MVP for scene composition */
static cr_rect_animation_t g_visible_area = {{CR_POPUP_X, CR_POPUP_Y, CR_POPUP_W, CR_POPUP_H},
                                             {CR_POPUP_X, CR_POPUP_Y, CR_POPUP_W, CR_POPUP_H},
                                             {CR_POPUP_X, CR_POPUP_Y, CR_POPUP_W, CR_POPUP_H},
                                             0,
                                             0};
static cr_rect_animation_t g_content_offset;

static double viewport_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1000000000.0;
}
static float g_mvp_ortho_2d[16]; /* pure orthographic for mask rendering */

/* ================================================================
 * Multi-FBO system
 * ================================================================ */

enum { FBO_ROAD_CURRENT = 0, FBO_ROAD_NEXT = 1, FBO_ROAD_OPACITY = 2, FBO_COUNT = 3 };
static GLuint g_fbos[FBO_COUNT];
static GLuint g_fbo_texs[FBO_COUNT];
static int g_fbo_w = 0, g_fbo_h = 0;
static GLint g_default_fbo = 0; /* saved at init -- may not be 0 on macOS */

/* Supersample FBO — render above window resolution, blit down with GL_LINEAR.
 * QNX uses 1.6x (= 8/5).  The floor comes from the transition masks, which are
 * sized from this and sampled GL_NEAREST: the 0.022-unit shoulder spans ~2*k mask
 * texels and needs ~3 to survive rasterisation + nearest lookup, so k >= ~1.51
 * (1.44 / 1.33 / 1.25 show dark notches under the arrow).  1.6 keeps margin for
 * perspective and camera rotation, is indistinguishable from 2x at 328x181
 * (~0.2 mm/px on the cluster) and fills ~36% fewer pixels.  Prefer small-
 * denominator ratios (period q px for k=p/q).  Compare with CR_CAR_PIXELS
 * preview builds and -DSSAA_SCALE=... */
#ifndef SSAA_SCALE
#if defined(PLATFORM_MACOS) && !defined(CR_CAR_PIXELS)
#define SSAA_SCALE 1 /* macOS Retina provides 2x framebuffer */
#else
#define SSAA_SCALE 1.6f /* QNX: explicit 1.6x supersample */
#endif
#endif
#define FXAA_ENABLED 1 /* FXAA on both platforms */
static GLuint g_ss_fbo = 0;
static GLuint g_ss_tex = 0;
static GLuint g_ss_depth = 0;
static int g_ss_w = 0, g_ss_h = 0;

/* FXAA post-process */
static GLuint g_fxaa_fbo = 0;
static GLuint g_fxaa_tex = 0;
static GLuint g_fxaa_prog = 0;
static GLint g_fxaa_attr_pos = -1;
static GLint g_fxaa_uni_tex = -1;
static GLint g_fxaa_uni_rcp = -1; /* 1/width, 1/height */
static float g_mask_half_w = 1.6f;
static float g_mask_half_h = 1.0f;

static const char *k_flat_vert_src =
    "attribute vec3 a_pos;\n"
    "attribute vec3 a_normal;\n"
    "uniform mat4 u_mvp;\n"
    "uniform float u_z_bias;\n"
    "uniform float u_mode;\n"
    "varying vec3 v_world_pos;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  if (u_mode > 0.5 && u_mode < 1.5) gl_Position=vec4(a_pos.xy,0.0,1.0);\n"
    "  else { gl_Position=u_mvp*vec4(a_pos,1.0); gl_Position.z-=u_z_bias; }\n"
    "  v_world_pos=a_pos;\n"
    "  v_uv=a_normal.xy;\n"
    "}\n";
static const char *k_flat_frag_body =
    "uniform float u_mode;\n"
    "uniform vec4 u_color;\n"
    "uniform vec4 u_entry_fade;\n"
    "uniform float u_global_alpha;\n"
    "uniform sampler2D u_tex;\n"
    "varying vec3 v_world_pos;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  if (u_mode > 0.5 && u_mode < 1.5) {\n"
    "    gl_FragColor=texture2D(u_tex,v_world_pos.xy*0.5+0.5); return;\n"
    "  }\n"
    "  if (u_mode > 3.5 && u_mode < 4.5) {\n"
    "    gl_FragColor=texture2D(u_tex,v_uv);\n"
    "    gl_FragColor.a*=u_global_alpha; return;\n"
    "  }\n"
    "  gl_FragColor=u_color;\n"
    "  if (u_entry_fade.w > 0.0)\n"
    "    "
    "gl_FragColor.a*=smoothstep(0.0,1.0,(dot(v_world_pos.xz,u_entry_fade.xy)+u_entry_fade.z)*u_"
    "entry_fade.w);\n"
    "}\n";

/* ================================================================
 * Vertex buffer -- interleaved pos(3) + normal(3), 6 floats/vert
 * ================================================================ */

#define MAX_VERTS 1200
static float g_vbuf[MAX_VERTS * 6];
static float g_vcoverage[MAX_VERTS];
static int g_route_batch = 0;
static int g_vcount;

void vb_reset(void) {
    g_vcount = 0;
    g_route_batch = 0;
}

void vb_v(float x, float y, float z, float nx, float ny, float nz) {
    if (g_vcount >= MAX_VERTS) {
        return;
    }
    int i = g_vcount * 6;
    g_vbuf[i] = x;
    g_vbuf[i + 1] = y;
    g_vbuf[i + 2] = z;
    g_vbuf[i + 3] = nx;
    g_vbuf[i + 4] = ny;
    g_vbuf[i + 5] = nz;
    g_vcoverage[g_vcount] = 1;
    g_vcount++;
}

/* Route edge coverage is independent of its original material color. */
void vb_route_coverage_v(float x, float y, float z, float nx, float ny, float nz, float coverage) {
    int before = g_vcount;
    vb_v(x, y, z, nx, ny, nz);
    if (g_vcount > before) {
        g_vcoverage[g_vcount - 1] = coverage;
        g_route_batch = 1;
    }
}

void vb_quad(float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2,
             float z2, float x3, float y3, float z3, float nx, float ny, float nz) {
    vb_v(x0, y0, z0, nx, ny, nz);
    vb_v(x1, y1, z1, nx, ny, nz);
    vb_v(x2, y2, z2, nx, ny, nz);
    vb_v(x0, y0, z0, nx, ny, nz);
    vb_v(x2, y2, z2, nx, ny, nz);
    vb_v(x3, y3, z3, nx, ny, nz);
}

static void use_lit_program(void) {
    glUseProgram(g_program);
    g_active_pass = PASS_LIT;
}

static void use_flat_program(float mode) {
    glUseProgram(g_flat_program);
    g_active_pass = PASS_FLAT;
    glUniform1f(g_flat_mode, mode);
    glUniform1f(g_flat_alpha, g_global_alpha);
    glUniform4fv(g_flat_entry_fade, 1, g_flat_entry_value);
    glUniform1i(g_flat_tex, 0);
}

void vb_flush(float r, float g, float b, float a) {
    if (g_vcount == 0) {
        return;
    }
    if (g_active_pass == PASS_FLAT) {
        if (g_mask_is_road) {
            float asphalt_distance = fabsf(r - CR_STYLE_ASPHALT_R) + fabsf(g - CR_STYLE_ASPHALT_G) +
                                     fabsf(b - CR_STYLE_ASPHALT_B);
            float border_distance = fabsf(r - CR_STYLE_SHOULDER_R) +
                                    fabsf(g - CR_STYLE_SHOULDER_G) + fabsf(b - CR_STYLE_SHOULDER_B);
            uint32_t color = cr_stock_runtime_road_color(border_distance < asphalt_distance);
            r = ((color >> 16) & 255) / 255.0f;
            g = ((color >> 8) & 255) / 255.0f;
            b = (color & 255) / 255.0f;
        }
        glUniform4f(g_flat_color, r, g, b, a);
        glUniform1f(g_flat_zbias, g_z_bias);
        g_z_bias += Z_BIAS_STEP;
        glVertexAttribPointer(g_flat_attr_pos, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf);
        glVertexAttribPointer(g_flat_attr_uv, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf + 3);
        glEnableVertexAttribArray(g_flat_attr_pos);
        glEnableVertexAttribArray(g_flat_attr_uv);
        glDrawArrays(GL_TRIANGLES, 0, g_vcount);
        return;
    }
    if (!cr_stock_runtime_arrow(g_vbuf, g_route_batch ? g_vcoverage : NULL, (size_t)g_vcount,
                                g_active_material == RENDER_MAT_ROUTE_ACTIVE, r, g, b,
                                a * g_global_alpha)) {
        g_frame_valid = 0;
    }
}

void render_geometry_failed(void) {
    g_frame_valid = 0;
}
void render_stock_road_triangles(const float *xy, unsigned count, const float rgba[4]) {
    unsigned at;
    if (!xy || !rgba || !count || count > MAX_VERTS || count % 3 || g_active_pass != PASS_FLAT ||
        !g_mask_is_road) {
        g_frame_valid = 0;
        return;
    }
    for (at = 0; at < count * 2; ++at) {
        if (!isfinite(xy[at])) {
            g_frame_valid = 0;
            return;
        }
    }
    vb_reset();
    for (at = 0; at < count; ++at) {
        vb_v(xy[2 * at], 0, xy[2 * at + 1], 0, 1, 0);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUniform4fv(g_flat_color, 1, rgba);
    glUniform1f(g_flat_zbias, g_z_bias);
    g_z_bias += Z_BIAS_STEP;
    glVertexAttribPointer((GLuint)g_flat_attr_pos, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                          g_vbuf);
    glVertexAttribPointer((GLuint)g_flat_attr_uv, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                          g_vbuf + 3);
    glEnableVertexAttribArray((GLuint)g_flat_attr_pos);
    glEnableVertexAttribArray((GLuint)g_flat_attr_uv);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)count);
    if (glGetError() != GL_NO_ERROR) {
        g_frame_valid = 0;
    }
}

/* ================================================================
 * Shader compile / link
 * ================================================================ */

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        cp_log_printf("render: shader error: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

/* Create, bind attributes 0..n-1 in order, and link: from the persistent
 * program-binary cache when it holds this exact program, else by compiling
 * (then saved for the next launch).  The tag names the attribute bindings,
 * which are baked into a cached binary. */
static GLuint link_program_cached(const char *tag, const char *vert, const char *frag,
                                  const char *const *attrs, int nattrs) {
    GLuint program = glCreateProgram(), vs = 0, fs = 0;
    GLint ok = 0;
    int i;
    if (!program) {
        return 0;
    }
    for (i = 0; i < nattrs; ++i) {
        glBindAttribLocation(program, (GLuint)i, attrs[i]);
    }
    if (glpc_load(program, tag, vert, frag)) {
        return program;
    }
    vs = compile_shader(GL_VERTEX_SHADER, vert);
    fs = compile_shader(GL_FRAGMENT_SHADER, frag);
    if (vs && fs) {
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[512];
            glGetProgramInfoLog(program, sizeof(log), NULL, log);
            cp_log_printf("render: %s link error: %s\n", tag, log);
        }
    }
    if (vs) {
        glDeleteShader(vs);
    }
    if (fs) {
        glDeleteShader(fs);
    }
    if (!ok) {
        glDeleteProgram(program);
        return 0;
    }
    glpc_store(program, tag, vert, frag);
    return program;
}

static int build_program(void) {
    if (!cr_stock_runtime_init()) {
        return -1;
    }
    if (!cr_stock_camera_from_presentation(cr_stock_original_kdk(), cr_stock_original_units(), 0, 0,
                                           0, &g_camera_pose)) {
        return -1;
    }

    g_program = cr_stock_runtime_arrow_program();
    return 0;
}

static GLuint build_pass_program(const char *name, const char *vertex_body,
                                 const char *fragment_body) {
    static const char *const attrs[] = {"a_pos", "a_normal"};
    char vertex[4096], fragment[8192], tag[64];
    snprintf(vertex, sizeof(vertex), "%s%s%s", SHADER_HEADER, SHADER_PRECISION, vertex_body);
    snprintf(fragment, sizeof(fragment), "%s%s%s", SHADER_HEADER, SHADER_PRECISION, fragment_body);
    snprintf(tag, sizeof(tag), "maneuver:%s:a_pos,a_normal", name);
    return link_program_cached(tag, vertex, fragment, attrs, 2);
}

static int build_flat_program(void) {
    g_flat_program = build_pass_program("flat", k_flat_vert_src, k_flat_frag_body);
    if (!g_flat_program) {
        return -1;
    }
    g_flat_attr_pos = glGetAttribLocation(g_flat_program, "a_pos");
    g_flat_attr_uv = glGetAttribLocation(g_flat_program, "a_normal");
    g_flat_mvp = glGetUniformLocation(g_flat_program, "u_mvp");
    g_flat_zbias = glGetUniformLocation(g_flat_program, "u_z_bias");
    g_flat_mode = glGetUniformLocation(g_flat_program, "u_mode");
    g_flat_color = glGetUniformLocation(g_flat_program, "u_color");
    g_flat_tex = glGetUniformLocation(g_flat_program, "u_tex");
    g_flat_alpha = glGetUniformLocation(g_flat_program, "u_global_alpha");
    g_flat_entry_fade = glGetUniformLocation(g_flat_program, "u_entry_fade");
    if (g_flat_attr_pos < 0 || g_flat_attr_uv < 0 || g_flat_mvp < 0 || g_flat_zbias < 0 ||
        g_flat_mode < 0 || g_flat_color < 0 || g_flat_tex < 0 || g_flat_alpha < 0 ||
        g_flat_entry_fade < 0) {
        return -1;
    }
    return 0;
}

/* Lane erasure is a small screen-space program, isolated from the many 3D
 * lighting/progress branches in the road shader.  It keeps the same feather
 * and destination-alpha blend while avoiding that shader for the panel pass. */
static int build_cutout_program(void) {
    static const char *vertex_body =
        "attribute vec2 a_pos;\n"
        "uniform vec2 u_size;\n"
        "varying vec2 v_source;\n"
        "void main() {\n"
        "  v_source=a_pos;\n"
        "  gl_Position=vec4(2.0*a_pos.x/u_size.x-1.0,1.0-2.0*a_pos.y/u_size.y,0.0,1.0);\n"
        "}\n";
    static const char *fragment_body =
        "uniform vec4 u_rect;\n"
        "uniform vec2 u_feather;\n"
        "uniform float u_opacity;\n"
        "varying vec2 v_source;\n"
        "void main() {\n"
        "  float a=smoothstep(u_rect.x-u_feather.x,u_rect.x,v_source.x);\n"
        "  a*=1.0-smoothstep(u_rect.z,u_rect.z+u_feather.x,v_source.x);\n"
        "  a*=smoothstep(u_rect.y-u_feather.y,u_rect.y,v_source.y);\n"
        "  gl_FragColor=vec4(0.0,0.0,0.0,a*u_opacity);\n"
        "}\n";
    g_cutout_program = build_pass_program("cutout", vertex_body, fragment_body);
    if (!g_cutout_program) {
        return -1;
    }
    g_cutout_attr = glGetAttribLocation(g_cutout_program, "a_pos");
    g_cutout_size = glGetUniformLocation(g_cutout_program, "u_size");
    g_cutout_rect = glGetUniformLocation(g_cutout_program, "u_rect");
    g_cutout_feather = glGetUniformLocation(g_cutout_program, "u_feather");
    g_cutout_opacity = glGetUniformLocation(g_cutout_program, "u_opacity");
    if (g_cutout_attr < 0 || g_cutout_size < 0 || g_cutout_rect < 0 || g_cutout_feather < 0 ||
        g_cutout_opacity < 0) {
        glDeleteProgram(g_cutout_program);
        g_cutout_program = 0;
        return -1;
    }
    return 0;
}

/* ================================================================
 * FXAA post-process shader (GLES2-compatible, based on FXAA 3.11)
 * ================================================================ */

static const char *k_fxaa_vert = "attribute vec2 a_pos;\n"
                                 "varying vec2 v_uv;\n"
                                 "void main() {\n"
                                 "  v_uv = a_pos * 0.5 + 0.5;\n"
                                 "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                                 "}\n";

static const char *k_fxaa_frag =
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_rcp;\n" /* 1/width, 1/height */
    "varying vec2 v_uv;\n"
    "\n"
    "void main() {\n"
    "  vec3 rgbM  = texture2D(u_tex, v_uv).rgb;\n"
    "  vec3 rgbNW = texture2D(u_tex, v_uv + vec2(-1.0, -1.0) * u_rcp).rgb;\n"
    "  vec3 rgbNE = texture2D(u_tex, v_uv + vec2( 1.0, -1.0) * u_rcp).rgb;\n"
    "  vec3 rgbSW = texture2D(u_tex, v_uv + vec2(-1.0,  1.0) * u_rcp).rgb;\n"
    "  vec3 rgbSE = texture2D(u_tex, v_uv + vec2( 1.0,  1.0) * u_rcp).rgb;\n"
    "\n"
    "  vec3 luma = vec3(0.299, 0.587, 0.114);\n"
    "  float lumM  = dot(rgbM,  luma);\n"
    "  float lumNW = dot(rgbNW, luma);\n"
    "  float lumNE = dot(rgbNE, luma);\n"
    "  float lumSW = dot(rgbSW, luma);\n"
    "  float lumSE = dot(rgbSE, luma);\n"
    "\n"
    "  float lumMin = min(lumM, min(min(lumNW, lumNE), min(lumSW, lumSE)));\n"
    "  float lumMax = max(lumM, max(max(lumNW, lumNE), max(lumSW, lumSE)));\n"
    "  float lumRange = lumMax - lumMin;\n"
    "\n"
    "  if (lumRange < max(0.0312, lumMax * 0.125)) {\n"
    "    gl_FragColor = texture2D(u_tex, v_uv);\n"
    "    return;\n"
    "  }\n"
    "\n"
    "  vec2 dir;\n"
    "  dir.x = -((lumNW + lumNE) - (lumSW + lumSE));\n"
    "  dir.y =  ((lumNW + lumSW) - (lumNE + lumSE));\n"
    "  float dirReduce = max((lumNW + lumNE + lumSW + lumSE) * 0.03125, 0.0078125);\n"
    "  float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);\n"
    "  dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * u_rcp;\n"
    "\n"
    /* Filter associated RGBA together. Keeping the center alpha while
     * averaging neighboring RGB can create color in transparent pixels. */
    "  vec4 rgbaA = 0.5 * (\n"
    "    texture2D(u_tex, v_uv + dir * (1.0/3.0 - 0.5)) +\n"
    "    texture2D(u_tex, v_uv + dir * (2.0/3.0 - 0.5)));\n"
    "  vec4 rgbaB = rgbaA * 0.5 + 0.25 * (\n"
    "    texture2D(u_tex, v_uv + dir * -0.5) +\n"
    "    texture2D(u_tex, v_uv + dir *  0.5));\n"
    "  float lumB = dot(rgbaB.rgb, luma);\n"
    "\n"
    "  if (lumB < lumMin || lumB > lumMax)\n"
    "    gl_FragColor = rgbaA;\n"
    "  else\n"
    "    gl_FragColor = rgbaB;\n"
    "}\n";

static int build_fxaa_program(void) {
    char vert[2048], frag[4096];
    snprintf(vert, sizeof(vert), "%s%s%s", SHADER_HEADER, SHADER_PRECISION, k_fxaa_vert);
    snprintf(frag, sizeof(frag), "%s%s%s", SHADER_HEADER, SHADER_PRECISION, k_fxaa_frag);

    g_fxaa_prog = link_program_cached("maneuver:fxaa", vert, frag, NULL, 0);
    if (!g_fxaa_prog) {
        cp_log_printf("render: FXAA program build failed\n");
        return -1;
    }
    g_fxaa_attr_pos = glGetAttribLocation(g_fxaa_prog, "a_pos");
    g_fxaa_uni_tex = glGetUniformLocation(g_fxaa_prog, "u_tex");
    g_fxaa_uni_rcp = glGetUniformLocation(g_fxaa_prog, "u_rcp");
    cp_log_printf("render: FXAA shader OK\n");
    return 0;
}

/* ================================================================
 * Multi-FBO management
 * ================================================================ */

static void fbos_init(int w, int h) {
    int i;
    int alloc_w = (int)ceilf((float)w * g_mask_half_h);
    int alloc_h = (int)ceilf((float)h * g_mask_half_h);

    if (alloc_w < w) {
        alloc_w = w;
    }
    if (alloc_h < h) {
        alloc_h = h;
    }
    g_fbo_w = alloc_w;
    g_fbo_h = alloc_h;

    /* Masks draw flat 2D with depth off (begin_mask), so they get no depth
     * buffer: at 2267x1251 each, its clear alone was 2x2.8 Mpx per re-render. */
    glGenTextures(FBO_COUNT, g_fbo_texs);
    glGenFramebuffers(FBO_COUNT, g_fbos);

    for (i = 0; i < FBO_COUNT; i++) {
        glBindTexture(GL_TEXTURE_2D, g_fbo_texs[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_fbo_w, g_fbo_h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindFramebuffer(GL_FRAMEBUFFER, g_fbos[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fbo_texs[i],
                               0);

        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            cp_log_printf("render: FBO[%d] incomplete (0x%x)\n", i, status);
        }

        /* Make initial contents deterministic even if a given mask is never rendered. */
        glViewport(0, 0, g_fbo_w, g_fbo_h);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    cp_log_printf("render: %d FBOs init %dx%d (mask half extents %.2f x %.2f)\n", FBO_COUNT,
                  g_fbo_w, g_fbo_h, g_mask_half_w, g_mask_half_h);
}

static void fbos_shutdown(void) {
    if (g_fbos[0]) {
        glDeleteFramebuffers(FBO_COUNT, g_fbos);
        memset(g_fbos, 0, sizeof(g_fbos));
    }
    if (g_fbo_texs[0]) {
        glDeleteTextures(FBO_COUNT, g_fbo_texs);
        memset(g_fbo_texs, 0, sizeof(g_fbo_texs));
    }
    g_fbo_w = g_fbo_h = 0;
}

static void fbos_resize(int w, int h) {
    int alloc_w = (int)ceilf((float)w * g_mask_half_h);
    int alloc_h = (int)ceilf((float)h * g_mask_half_h);

    if (alloc_w < w) {
        alloc_w = w;
    }
    if (alloc_h < h) {
        alloc_h = h;
    }
    if (alloc_w == g_fbo_w && alloc_h == g_fbo_h) {
        return;
    }
    fbos_shutdown();
    fbos_init(w, h);
    g_masks_dirty = 1;
}

/* Bind a specific FBO, clear it, set flat overwrite mode */
static void fbo_bind(int idx) {
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbos[idx]);
    glViewport(0, 0, g_fbo_w, g_fbo_h);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

static void fbo_unbind(void) {
    glBindFramebuffer(GL_FRAMEBUFFER, g_ss_fbo);
    glViewport(0, 0, g_fb_w, g_fb_h);
}

static void update_mask_config(int fb_width, int fb_height) {
    float required_x = 0.0f;
    float required_y = 0.0f;
    float aspect = (float)fb_width / (float)fb_height;

    maneuver_get_transition_mask_bounds(&required_x, &required_y);

    g_mask_half_h = 1.0f;
    if (required_y > g_mask_half_h) {
        g_mask_half_h = required_y;
    }
    if (required_x / aspect > g_mask_half_h) {
        g_mask_half_h = required_x / aspect;
    }
    g_mask_half_w = g_mask_half_h * aspect;
}

/* ================================================================
 * Public API
 * ================================================================ */

int render_init(int fb_width, int fb_height) {
    if (build_program() < 0) {
        return -1;
    }
    if (build_flat_program() < 0 || build_cutout_program() < 0) {
        render_shutdown();
        return -1;
    }

    g_fb_w = fb_width;
    g_fb_h = fb_height;
    update_mask_config(fb_width, fb_height);

    glViewport(0, 0, fb_width, fb_height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_DITHER);
    /* MSAA removed — replaced by FXAA post-process for better edge smoothing */
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    /* Save default framebuffer -- may not be 0 on macOS with MSAA */
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &g_default_fbo);

    /* 2x supersample: create SS FBO, then override g_fb_w/g_fb_h to 2x
     * so the entire pipeline renders at double resolution. */
    g_ss_w = (int)(fb_width * SSAA_SCALE + 0.5f);
    g_ss_h = (int)(fb_height * SSAA_SCALE + 0.5f);
    glGenTextures(1, &g_ss_tex);
    glBindTexture(GL_TEXTURE_2D, g_ss_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_ss_w, g_ss_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &g_ss_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, g_ss_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_FBO, g_ss_w, g_ss_h);
    glGenFramebuffers(1, &g_ss_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_ss_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ss_tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_ss_depth);
    glBindFramebuffer(GL_FRAMEBUFFER, g_default_fbo);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    cp_log_printf("render: SSAA %dx%d -> %dx%d\n", g_ss_w, g_ss_h, fb_width, fb_height);

    /* FXAA intermediate FBO (same resolution as SSAA) — QNX only */
#if FXAA_ENABLED
    glGenTextures(1, &g_fxaa_tex);
    glBindTexture(GL_TEXTURE_2D, g_fxaa_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_ss_w, g_ss_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenFramebuffers(1, &g_fxaa_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fxaa_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fxaa_tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, g_default_fbo);
    glBindTexture(GL_TEXTURE_2D, 0);

    if (build_fxaa_program() < 0) {
        cp_log_printf("render: FXAA init failed, continuing without\n");
    } else {
        cp_log_printf("render: FXAA FBO %dx%d tex=%u fbo=%u attr=%d\n", g_ss_w, g_ss_h, g_fxaa_tex,
                      g_fxaa_fbo, g_fxaa_attr_pos);
    }
#endif

    /* Save actual window size for final blit, then override to 2x for pipeline */
    g_win_w = fb_width;
    g_win_h = fb_height;
    g_fb_w = g_ss_w;
    g_fb_h = g_ss_h;

    fbos_init(g_fb_w, g_fb_h);

    /* Original binary program is the sole 3D lighting path. */
    use_lit_program();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_fbo_texs[0]);

    cp_log_printf("render: init multi-layer %dx%d (default fbo=%d)\n", fb_width, fb_height,
                  (int)g_default_fbo);
    return 0;
}

void render_set_viewport(int fb_width, int fb_height) {
    g_win_w = fb_width;
    g_win_h = fb_height;
    g_ss_w = (int)(fb_width * SSAA_SCALE + 0.5f);
    g_ss_h = (int)(fb_height * SSAA_SCALE + 0.5f);
    g_fb_w = g_ss_w;
    g_fb_h = g_ss_h;

    /* Resize SSAA texture + depth to match new supersample resolution */
    if (g_ss_tex) {
        glBindTexture(GL_TEXTURE_2D, g_ss_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_ss_w, g_ss_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (g_ss_depth) {
        glBindRenderbuffer(GL_RENDERBUFFER, g_ss_depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_FBO, g_ss_w, g_ss_h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
    }
#if FXAA_ENABLED
    if (g_fxaa_tex) {
        glBindTexture(GL_TEXTURE_2D, g_fxaa_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_ss_w, g_ss_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
#endif

    update_mask_config(g_fb_w, g_fb_h);
    glViewport(0, 0, g_fb_w, g_fb_h);
    fbos_resize(g_fb_w, g_fb_h);
}

static void build_camera_mvp(float *mvp, float aspect, const cr_stock_camera_pose_t *pose,
                             float dolly, float view_out[16]) {
    float view[16];
    if (!cr_stock_camera_pose_matrices(cr_stock_original_kdk(), pose, cr_stock_original_units(),
                                       aspect, dolly, mvp, view)) {
        memset(mvp, 0, 16 * sizeof(float));
        if (view_out) {
            memset(view_out, 0, 16 * sizeof(float));
        }
        g_frame_valid = 0;
        return;
    }
    if (view_out) {
        memcpy(view_out, view, sizeof(view));
    }

    /* Shift the perspective projection into the popup crop. */
    {
        const float content_h = (float)(CR_DEFAULT_HEIGHT - 1);
        const float popup_cy = CR_POPUP_Y + CR_POPUP_H * 0.5f;           /* 103.5 */
        const float content_cy = content_h * 0.5f;                       /* 90 */
        const float full_offset = -(popup_cy - content_cy) / content_cy; /* -0.15 */
        const float offset_y = full_offset + g_3d_offset_adjust;
        int c;
        for (c = 0; c < 4; c++) {
            mvp[c * 4 + 1] += mvp[c * 4 + 3] * offset_y;
        }
    }
}

void render_get_layout_matrix(float out[16]) {
    render_build_layout_matrix(out, (float)g_fb_w / g_fb_h);
}

void render_build_layout_matrix(float out[16], float aspect) {
    if (out) {
        render_build_framing_matrix(out, aspect, 0);
    }
}

void render_build_framing_matrix(float out[16], float aspect, float dolly) {
    if (out) {
        cr_stock_camera_pose_t base;
        if (!cr_stock_camera_from_presentation(cr_stock_original_kdk(), cr_stock_original_units(),
                                               0, 0, 0, &base)) {
            memset(out, 0, 16 * sizeof(float));
            render_geometry_failed();
            return;
        }
        build_camera_mvp(out, aspect, &base, dolly, NULL);
    }
}

static void sync_camera_uniforms(void) {
    build_camera_mvp(g_mvp_current, (float)g_fb_w / g_fb_h, &g_camera_pose,
                     g_content_offset.current.w, g_transition_view);
    for (int c = 0; c < 4; ++c) {
        g_mvp_current[c * 4] +=
            g_mvp_current[c * 4 + 3] * 2 * g_content_offset.current.x / CR_DEFAULT_WIDTH;
        g_mvp_current[c * 4 + 1] -=
            g_mvp_current[c * 4 + 3] * 2 * g_content_offset.current.y / CR_DEFAULT_HEIGHT;
    }

    /* Orthographic offscreen mask coordinates, sampled by the perspective
     * scene compositor. This is not a selectable camera view. */
    {
        float proj[16], view[16];
        mat4_ortho(proj, -g_mask_half_w, g_mask_half_w, -g_mask_half_h, g_mask_half_h, 0.1f, 20.0f);
        mat4_zero(view);
        view[0] = 1.0f; /* x -> x */
        view[9] = 1.0f; /* z -> y_screen */
        view[13] = 0.0f;
        view[6] = 1.0f;   /* y -> z_depth */
        view[14] = -5.0f; /* push into view */
        view[15] = 1.0f;
        mat4_mul(g_mvp_ortho_2d, proj, view);

        /* mask_scale: maps world (x,z) -> mask UV (0..1).
         * UV = world_coord * scale + 0.5 */
    }

    if (!cr_stock_runtime_camera(g_mvp_current, g_transition_view)) {
        g_frame_valid = 0;
    }
    g_z_bias = 0.0f;
}

int render_frame_succeeded(void) {
    return g_frame_valid;
}

void render_begin_frame(void) {
    g_frame_valid = 1;
    double now = viewport_now();
    cr_rect_animate(&g_visible_area, now);
    cr_rect_animate(&g_content_offset, now);
    /* Render into 2x supersample FBO */
    glBindFramebuffer(GL_FRAMEBUFFER, g_ss_fbo);
    glViewport(0, 0, g_ss_w, g_ss_h);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    use_lit_program();
    render_set_mask_entry_fade(0, 0);
    sync_camera_uniforms();
}

void render_set_global_alpha(float alpha) {
    g_global_alpha = alpha;
    if (g_active_pass == PASS_FLAT) {
        glUniform1f(g_flat_alpha, alpha);
    }
}

float render_get_global_alpha(void) {
    return g_global_alpha;
}

int render_set_visible_area(int x, int y, int w, int h) {
    int changed = cr_rect_retarget(&g_visible_area, cr_visible_area(x, y, w, h), viewport_now());
    return changed;
}

void render_get_visible_area(cr_rect_t *current, cr_rect_t *target) {
    if (current) {
        *current = g_visible_area.current;
    }
    if (target) {
        *target = g_visible_area.target;
    }
}

void render_set_content_framing(float x, float y, float dolly) {
    cr_rect_t offset = {isfinite(x) ? x : 0, isfinite(y) ? y : 0,
                        isfinite(dolly) ? fminf(.18f, fmaxf(0, dolly)) : 0,
                        isfinite(dolly) && dolly > 0 ? CR_LANE_PANEL_HEIGHT : 0};
    cr_rect_retarget(&g_content_offset, offset, viewport_now());
}
void render_reset_content_offset(void) {
    memset(&g_content_offset, 0, sizeof(g_content_offset));
}
void render_begin_overlay(cr_rect_t clip) {
    float identity[16] = {0};
    identity[0] = identity[5] = identity[10] = identity[15] = 1;
    use_flat_program(3.0f);
    render_set_mask_entry_fade(0, 0);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUniform1f(g_flat_zbias, 0);
    glUniformMatrix4fv(g_flat_mvp, 1, GL_FALSE, identity);
    /* Round inward: even during the frame animation nothing leaks past crop. */
    int left = (int)ceilf(clip.x * g_ss_w / CR_DEFAULT_WIDTH);
    int right = (int)floorf((clip.x + clip.w) * g_ss_w / CR_DEFAULT_WIDTH);
    int bottom = (int)ceilf((CR_DEFAULT_HEIGHT - clip.y - clip.h) * g_ss_h / CR_DEFAULT_HEIGHT);
    int top = (int)floorf((CR_DEFAULT_HEIGHT - clip.y) * g_ss_h / CR_DEFAULT_HEIGHT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(left, bottom, right > left ? right - left : 0, top > bottom ? top - bottom : 0);
}

void render_overlay_mesh(const float *xy, int count, float x, float y, float r, float g, float b,
                         float a) {
    int drawn = 0;
    if (!xy || count <= 0 || count % 3 || a <= 0) {
        return;
    }
    while (drawn < count) {
        int n = count - drawn;
        if (n > MAX_VERTS) {
            n = MAX_VERTS - MAX_VERTS % 3;
        }
        vb_reset();
        for (int i = 0; i < n; ++i) {
            int j = 2 * (drawn + i);
            vb_v(2 * (xy[j] + x) / CR_DEFAULT_WIDTH - 1,
                 1 - 2 * (xy[j + 1] + y) / CR_DEFAULT_HEIGHT, 0, 0, 0, 1);
        }
        vb_flush(r, g, b, a);
        drawn += n;
    }
}

void render_end_overlay(void) {
    glDisable(GL_SCISSOR_TEST);
    use_lit_program();
    glEnable(GL_DEPTH_TEST);
}

void render_overlay_cutout(cr_rect_t area, float fx, float fy, float alpha) {
    if (alpha <= 0 || area.w <= 0 || area.h <= 0 || !g_cutout_program) {
        return;
    }
    float xy[] = {area.x - fx,          area.y - fy,     area.x + area.w + fx, area.y - fy,
                  area.x + area.w + fx, area.y + area.h, area.x - fx,          area.y - fy,
                  area.x + area.w + fx, area.y + area.h, area.x - fx,          area.y + area.h};
    glBlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_cutout_program);
    glUniform2f(g_cutout_size, CR_DEFAULT_WIDTH, CR_DEFAULT_HEIGHT);
    glUniform4f(g_cutout_rect, area.x, area.y, area.x + area.w, area.y + area.h);
    glUniform2f(g_cutout_feather, fx, fy);
    glUniform1f(g_cutout_opacity, alpha);
    glEnableVertexAttribArray(g_cutout_attr);
    glVertexAttribPointer(g_cutout_attr, 2, GL_FLOAT, GL_FALSE, 0, xy);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(g_cutout_attr);
    glUseProgram(g_active_pass == PASS_FLAT ? g_flat_program : g_program);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

/* Debug grid: draw colored checkerboard over the full 328x180 content area.
 * Each cell is labeled by position so you can see which cells are visible
 * in sidescreen vs popup modes on the VC.
 * Enable with: ./maneuver_render --grid   or   CR_DEBUG_GRID=1 ./maneuver_render */
static int g_debug_grid = 0;

void render_set_debug_grid(int on) {
    g_debug_grid = on;
}

void render_debug_grid(void) {
    if (!g_debug_grid) {
        return;
    }

    /* Grid: 8 columns x 6 rows = 48 cells covering 328x180 content */
    const int COLS = 8, ROWS = 6;
    const float cell_w = 2.0f / COLS; /* NDC width per cell */
    const float cell_h = 2.0f / ROWS; /* NDC height per cell */
    float identity[16];
    int row, col;

    memset(identity, 0, sizeof(identity));
    identity[0] = identity[5] = identity[10] = identity[15] = 1.0f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    use_flat_program(3.0f);
    glUniformMatrix4fv(g_flat_mvp, 1, GL_FALSE, identity);
    glUniform1f(g_flat_zbias, 0.0f);

    for (row = 0; row < ROWS; row++) {
        for (col = 0; col < COLS; col++) {
            float x0 = -1.0f + col * cell_w;
            float y0 = -1.0f + row * cell_h;
            float x1 = x0 + cell_w;
            float y1 = y0 + cell_h;
            /* Inset slightly for grid lines */
            float m = 0.005f;
            float ix0 = x0 + m, iy0 = y0 + m, ix1 = x1 - m, iy1 = y1 - m;

            /* Checkerboard color */
            float r, g, b;
            int checker = (row + col) & 1;
            if (checker) {
                r = 0.0f;
                g = 0.7f;
                b = 0.7f;
            } /* cyan */
            else {
                r = 0.0f;
                g = 0.7f;
                b = 0.0f;
            } /* green */
            /* Dim border cells */
            if (row == 0 || row == ROWS - 1 || col == 0 || col == COLS - 1) {
                r *= 0.5f;
                g *= 0.5f;
                b *= 0.5f;
            }
            /* Center cross: bright white */
            if (col == COLS / 2 - 1 && row == ROWS / 2 - 1) {
                r = 1;
                g = 1;
                b = 1;
            }
            if (col == COLS / 2 && row == ROWS / 2) {
                r = 1;
                g = 1;
                b = 1;
            }

            glUniform4f(g_flat_color, r, g, b, 0.6f);
            vb_reset();
            vb_v(ix0, iy0, 0, 0, 0, 1);
            vb_v(ix1, iy0, 0, 0, 0, 1);
            vb_v(ix1, iy1, 0, 0, 0, 1);
            vb_v(ix0, iy0, 0, 0, 0, 1);
            vb_v(ix1, iy1, 0, 0, 0, 1);
            vb_v(ix0, iy1, 0, 0, 0, 1);
            glVertexAttribPointer(g_flat_attr_pos, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf);
            glVertexAttribPointer(g_flat_attr_uv, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf + 3);
            glEnableVertexAttribArray(g_flat_attr_pos);
            glEnableVertexAttribArray(g_flat_attr_uv);
            glDrawArrays(GL_TRIANGLES, 0, g_vcount);
        }
    }

    glEnable(GL_DEPTH_TEST);
    use_lit_program();
}

void render_sync_camera(void) {
    use_lit_program();
    sync_camera_uniforms();
}

void render_end_frame(void) {
    static const float quad[] = {-1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1};

    /* Pass 1: FXAA on SSAA FBO → FXAA FBO (same resolution, smoothed edges) */
#if FXAA_ENABLED
    if (g_fxaa_prog) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_fxaa_fbo);
        glViewport(0, 0, g_ss_w, g_ss_h);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glUseProgram(g_fxaa_prog);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_ss_tex);
        glUniform1i(g_fxaa_uni_tex, 0);
        glUniform2f(g_fxaa_uni_rcp, 1.0f / g_ss_w, 1.0f / g_ss_h);
        glVertexAttribPointer(g_fxaa_attr_pos, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glEnableVertexAttribArray(g_fxaa_attr_pos);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray(g_fxaa_attr_pos);
    }
#endif

    /* Pass 2: Downsample (FXAA result on QNX / SSAA on macOS) → window */
    glBindFramebuffer(GL_FRAMEBUFFER, g_default_fbo);
    glViewport(0, 0, g_win_w, g_win_h);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    use_flat_program(1.0f); /* fullscreen blit passthrough */
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (FXAA_ENABLED && g_fxaa_prog) ? g_fxaa_tex : g_ss_tex);
    glUniform1i(g_flat_tex, 0);
    vb_reset();
    vb_v(-1, -1, 0, 0, 0, 1);
    vb_v(1, -1, 0, 0, 0, 1);
    vb_v(1, 1, 0, 0, 0, 1);
    vb_v(-1, -1, 0, 0, 0, 1);
    vb_v(1, 1, 0, 0, 0, 1);
    vb_v(-1, 1, 0, 0, 0, 1);
    vb_flush(1, 1, 1, 1);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    use_lit_program();
}

int render_is_animating(void) {
    return g_visible_area.active || g_content_offset.active;
}

void render_set_camera_pose(const cr_stock_camera_pose_t *pose) {
    if (!pose) {
        render_geometry_failed();
        return;
    }
    g_camera_pose = *pose;
}
uint32_t render_clock_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) {
        cp_log_puts("render: monotonic camera clock failed\n");
        render_geometry_failed();
        return 0;
    }
    return (uint32_t)((uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000);
}

void render_set_material(render_material_t material) {
    g_active_material = material;
}

void render_invalidate_masks(void) {
    g_masks_dirty = 1;
}

int render_masks_dirty(void) {
    return g_masks_dirty;
}

/* ================================================================
 * Original arrival artwork
 * ================================================================ */

static cr_stock_bitmap_t g_arrival_bitmaps[3], g_exit_bitmaps[CR_EXIT_TEXTURES];
static GLuint g_exit_fbo, g_exit_texture, g_exit_depth;
static int g_exit_width, g_exit_height, g_exit_failed;
static void exit_declined(const char *operation) {
    if (!g_exit_failed) {
        cp_log_printf("render: ExitView declined operation=%s\n", operation);
    }
    g_exit_failed = 1;
    render_geometry_failed();
}
static cr_stock_exit_single_scene_t *g_exit_scenes[2];
static cp_exit_lane_fan_t g_exit_keys[2];
static uint64_t g_exit_map_keys[2];
static int load_exit_textures(void) {
    const cr_stock_exitview_resource_t *r = cr_stock_original_exitview_resources();
    for (unsigned i = 0; i < CR_EXIT_TEXTURES; ++i) {
        cr_stock_image_t image;
        if (!cr_stock_image_png(r->textures[i].bytes, r->textures[i].size, &image)) {
            return 0;
        }
        int ok = cr_stock_bitmap_upload(image.rgba, image.width, image.height, image.bytes,
                                        &g_exit_bitmaps[i]);
        cr_stock_image_free(&image);
        if (!ok) {
            return 0;
        }
        glBindTexture(GL_TEXTURE_2D, g_exit_bitmaps[i].texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    }
    return glGetError() == GL_NO_ERROR;
}
static int exit_target(int w, int h) {
    if (g_exit_fbo && w == g_exit_width && h == g_exit_height) {
        return 1;
    }
    if (!g_exit_fbo) {
        glGenFramebuffers(1, &g_exit_fbo);
        glGenTextures(1, &g_exit_texture);
        glGenRenderbuffers(1, &g_exit_depth);
    }
    glBindTexture(GL_TEXTURE_2D, g_exit_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindRenderbuffer(GL_RENDERBUFFER, g_exit_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_FBO, w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, g_exit_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_exit_texture, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_exit_depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        glGetError() != GL_NO_ERROR) {
        return 0;
    }
    g_exit_width = w;
    g_exit_height = h;
    return 1;
}
void render_exitview(const cp_exit_lane_fan_t *fan, const cr_stock_psf_scene_t *map,
                     unsigned slot) {
    const cr_stock_exitview_resource_t *r = cr_stock_original_exitview_resources();
    if (slot >= 2 || !fan || !fan->count || fan->count > CR_LANE_CAPACITY) {
        render_geometry_failed();
        return;
    }
    if (!g_exit_scenes[slot]) {
        g_exit_scenes[slot] = calloc(1, sizeof(*g_exit_scenes[slot]));
    }
    if (!g_exit_scenes[slot]) {
        render_geometry_failed();
        return;
    }
    uint64_t map_key = map ? map->key : 0;
    if (g_exit_map_keys[slot] != map_key || memcmp(&g_exit_keys[slot], fan, sizeof(*fan))) {
        const cr_stock_kdk_t *doc = cr_stock_original_exitview();
        int mapped = map_key && cr_stock_exit_psf_compile(doc, fan, map, r->width, r->height,
                                                          g_exit_scenes[slot]);
        if (!mapped &&
            !cr_stock_exit_fan_compile(doc, fan, r->width, r->height, g_exit_scenes[slot])) {
            memset(&g_exit_keys[slot], 0, sizeof(g_exit_keys[slot]));
            exit_declined("compile");
            return;
        }
        cp_log_printf("render: ExitView compiled slot=%u lanes=%u recommended=0x%x "
                      "geometry=%s viewport=%dx%d\n",
                      slot, fan->count, fan->recommended, mapped ? "PSF" : "schematic", r->width,
                      r->height);
        g_exit_keys[slot] = *fan;
        g_exit_map_keys[slot] = map_key;
    }
    cr_stock_exit_single_scene_t *scene = g_exit_scenes[slot];
    int w = (int)lroundf((float)g_ss_w * r->width / CR_DEFAULT_WIDTH);
    int h = (int)lroundf((float)g_ss_h * r->height / CR_DEFAULT_HEIGHT);
    int valid = exit_target(w, h);
    if (valid) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_exit_fbo);
        glViewport(0, 0, w, h);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        for (unsigned i = 0; valid && i < scene->surface_count; ++i) {
            const cr_stock_exit_surface_t *surface = &scene->surfaces[i];
            const cr_stock_exit_surface_mesh_t *mesh = &surface->mesh;
            valid = cr_stock_runtime_native_road_mesh(
                g_exit_bitmaps[surface->texture].texture, &mesh->positions[0].x, &mesh->uv[0][0],
                mesh->vertex_count, mesh->indices, mesh->index_count, &scene->road,
                scene->camera.view_projection);
        }
        /* At a shared approach the recommendation stays on top of the
         * identical section of a possible arrow. */
        for (unsigned recommended = 0; valid && recommended <= 1; ++recommended) {
            for (unsigned i = 0; valid && i < scene->count; ++i) {
                if (((scene->recommended_arrows >> i) & 1u) == recommended) {
                    valid = cr_stock_runtime_native_arrow(&scene->arrows[i], &scene->uniforms[i]);
                }
            }
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_ss_fbo);
    glViewport(0, 0, g_ss_w, g_ss_h);
    if (!valid) {
        exit_declined("target-or-native-pass");
        return;
    }
    g_exit_failed = 0;
    cr_rect_t clip = g_visible_area.current;
    render_begin_overlay(clip);
    use_flat_program(4);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_exit_texture);
    float left = 2.f * r->x / CR_DEFAULT_WIDTH - 1,
          right = 2.f * (r->x + r->width) / CR_DEFAULT_WIDTH - 1;
    float top = 1 - 2.f * r->y / CR_DEFAULT_HEIGHT,
          bottom = 1 - 2.f * (r->y + r->height) / CR_DEFAULT_HEIGHT;
    vb_reset();
    /* FBO origin is bottom-left; unlike PNG uploads it must be inverted. */
    vb_v(left, top, 0, 0, 1, 0);
    vb_v(right, top, 0, 1, 1, 0);
    vb_v(right, bottom, 0, 1, 0, 0);
    vb_v(left, top, 0, 0, 1, 0);
    vb_v(right, bottom, 0, 1, 0, 0);
    vb_v(left, bottom, 0, 0, 0, 0);
    glVertexAttribPointer(g_flat_attr_pos, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf);
    glVertexAttribPointer(g_flat_attr_uv, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf + 3);
    glEnableVertexAttribArray(g_flat_attr_pos);
    glEnableVertexAttribArray(g_flat_attr_uv);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    render_end_overlay();
}

int render_load_stock_arrivals(void) {
    if (!load_exit_textures()) {
        return -1;
    }
    int directions[] = {0, -1, 1};
    unsigned i;
    for (i = 0; i < 3; ++i) {
        const cr_stock_arrival_resource_t *r = cr_stock_original_arrival(directions[i]);
        cr_stock_image_t image;
        if (!cr_stock_image_png(r->png, r->bytes, &image)) {
            return -1;
        }
        int ok = image.width == r->width && image.height == r->height &&
                 cr_stock_bitmap_upload(image.rgba, image.width, image.height, image.bytes,
                                        &g_arrival_bitmaps[i]);
        cr_stock_image_free(&image);
        if (!ok) {
            cp_log_puts("render: original arrival bitmap upload failed\n");
            return -1;
        }
    }
    return 0;
}
void render_sprite_arrival(int direction) {
    const cr_stock_arrival_resource_t *r = cr_stock_original_arrival(direction);
    const cr_stock_bitmap_t *bitmap = &g_arrival_bitmaps[direction < 0 ? 1 : direction > 0 ? 2 : 0];
    cr_rect_t rect = {(float)r->x, (float)r->y, (float)r->width, (float)r->height};
    cr_rect_t clip = g_visible_area.current;
    float right_clip = fminf(clip.x + clip.w, (float)(r->clip_x + r->clip_width));
    float bottom_clip = fminf(clip.y + clip.h, (float)(r->clip_y + r->clip_height));
    clip.x = fmaxf(clip.x, (float)r->clip_x);
    clip.y = fmaxf(clip.y, (float)r->clip_y);
    clip.w = right_clip - clip.x;
    clip.h = bottom_clip - clip.y;
    if (clip.w <= 0 || clip.h <= 0) {
        return;
    }
    if (!bitmap->texture) {
        render_geometry_failed();
        return;
    }
    float left = 2 * rect.x / CR_DEFAULT_WIDTH - 1,
          right = 2 * (rect.x + rect.w) / CR_DEFAULT_WIDTH - 1;
    float top = 1 - 2 * rect.y / CR_DEFAULT_HEIGHT,
          bottom = 1 - 2 * (rect.y + rect.h) / CR_DEFAULT_HEIGHT;
    render_begin_overlay(clip);
    use_flat_program(4.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, bitmap->texture);
    vb_reset();
    vb_v(left, top, 0, 0, 0, 0);
    vb_v(right, top, 0, 1, 0, 0);
    vb_v(right, bottom, 0, 1, 1, 0);
    vb_v(left, top, 0, 0, 0, 0);
    vb_v(right, bottom, 0, 1, 1, 0);
    vb_v(left, bottom, 0, 0, 1, 0);
    glVertexAttribPointer(g_flat_attr_pos, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf);
    glVertexAttribPointer(g_flat_attr_uv, 3, GL_FLOAT, GL_FALSE, 24, g_vbuf + 3);
    glEnableVertexAttribArray(g_flat_attr_pos);
    glEnableVertexAttribArray(g_flat_attr_uv);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    render_end_overlay();
}

void render_shutdown(void) {
    if (g_exit_fbo) {
        glDeleteFramebuffers(1, &g_exit_fbo);
    }
    if (g_exit_texture) {
        glDeleteTextures(1, &g_exit_texture);
    }
    if (g_exit_depth) {
        glDeleteRenderbuffers(1, &g_exit_depth);
    }
    g_exit_fbo = g_exit_texture = g_exit_depth = 0;
    g_exit_width = g_exit_height = 0;
    for (unsigned i = 0; i < CR_EXIT_TEXTURES; ++i) {
        cr_stock_bitmap_free(&g_exit_bitmaps[i]);
    }
    for (unsigned i = 0; i < 2; ++i) {
        free(g_exit_scenes[i]);
        g_exit_scenes[i] = NULL;
        memset(&g_exit_keys[i], 0, sizeof(g_exit_keys[i]));
        g_exit_map_keys[i] = 0;
    }

    fbos_shutdown();
    /* SSAA FBO */
    if (g_ss_fbo) {
        glDeleteFramebuffers(1, &g_ss_fbo);
        g_ss_fbo = 0;
    }
    if (g_ss_tex) {
        glDeleteTextures(1, &g_ss_tex);
        g_ss_tex = 0;
    }
    if (g_ss_depth) {
        glDeleteRenderbuffers(1, &g_ss_depth);
        g_ss_depth = 0;
    }
    /* FXAA FBO + program */
    if (g_fxaa_fbo) {
        glDeleteFramebuffers(1, &g_fxaa_fbo);
        g_fxaa_fbo = 0;
    }
    if (g_fxaa_tex) {
        glDeleteTextures(1, &g_fxaa_tex);
        g_fxaa_tex = 0;
    }
    if (g_fxaa_prog) {
        glDeleteProgram(g_fxaa_prog);
        g_fxaa_prog = 0;
    }
    if (g_cutout_program) {
        glDeleteProgram(g_cutout_program);
        g_cutout_program = 0;
    }
    if (g_flat_program) {
        glDeleteProgram(g_flat_program);
        g_flat_program = 0;
    }
    for (unsigned i = 0; i < 3; ++i) {
        cr_stock_bitmap_free(&g_arrival_bitmaps[i]);
    }
    cr_stock_runtime_shutdown();
    g_program = 0;
}

/* ================================================================
 * Mask rendering -- begin/end for each mask layer
 *
 * Sets up: FBO bound, flat 2D ortho MVP, tex_mode=3 (flat color),
 * no depth test, no blending, overwrite mode.
 * ================================================================ */

static void begin_mask(int fbo_idx) {
    fbo_bind(fbo_idx);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    use_flat_program(3.0f);
    glUniformMatrix4fv(g_flat_mvp, 1, GL_FALSE, g_mvp_ortho_2d);
    g_z_bias = 0.0f;
}

static void end_mask(void) {
    g_mask_is_road = 0;
    fbo_unbind();
    glEnable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    use_lit_program();
}

/* Apply a 2D rigid transform to the mask MVP (for rendering a second maneuver).
 * Modifies g_mvp_ortho_2d so that begin_mask picks up the transform.
 * Maneuver (x,y) -> rotated by (cos_r,sin_r) then translated by (tx,ty).
 * In 3D: maneuver x->world x, maneuver y->world z. */
static float g_mvp_ortho_2d_saved[16];

void render_push_mask_transform(float tx, float ty, float cos_r, float sin_r) {
    /* Save original */
    memcpy(g_mvp_ortho_2d_saved, g_mvp_ortho_2d, sizeof(g_mvp_ortho_2d));

    /* Build 4x4 model matrix: rotate in xz-plane + translate */
    float model[16];
    mat4_zero(model);
    model[0] = cos_r; /* x' = cos*x - sin*z */
    model[8] = -sin_r;
    model[2] = sin_r; /* z' = sin*x + cos*z */
    model[10] = cos_r;
    model[5] = 1.0f; /* y unchanged */
    model[12] = tx;  /* translate x */
    model[14] = ty;  /* translate z (maneuver y) */
    model[15] = 1.0f;
    /* New ortho MVP = saved * model */
    float mvp[16];
    mat4_mul(mvp, g_mvp_ortho_2d_saved, model);
    memcpy(g_mvp_ortho_2d, mvp, sizeof(g_mvp_ortho_2d));
}

void render_pop_mask_transform(void) {
    memcpy(g_mvp_ortho_2d, g_mvp_ortho_2d_saved, sizeof(g_mvp_ortho_2d));
}

static int g_active_road_fbo = FBO_ROAD_CURRENT;

void render_select_road_fbo(int idx) {
    g_active_road_fbo = idx == 1 ? FBO_ROAD_NEXT : FBO_ROAD_CURRENT;
}

void render_begin_outline_mask(void) {
    g_mask_is_road = 1;
    begin_mask(g_active_road_fbo);
}
void render_end_outline_mask(void) {
    end_mask();
}

/* ================================================================
 * Composite pipeline -- single-FBO painter's algorithm
 *
 * The selected road bank contains white outline + grey fill (painter's algorithm).
 * tex_mode 7 reads FBO RGB as diffuse base color for lighting.
 * No subtraction needed -- border/fill distinction is baked into FBO colors.
 * ================================================================ */

/* The road FBO supplies fill and border RGB for one lit ground-plane quad. */
static void composite_road_layer(void) {
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    static const float positions[18] = {-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, -1, 0, 1, 1, 0, -1, 1, 0};
    static const float uv[18] = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0};
    /* Bake only presentation opacity into a private mask. The stock texture
     * shader owns road lighting/fade; it has no invented opacity uniform. */
    fbo_bind(FBO_ROAD_OPACITY);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    use_flat_program(4.0f);
    glUniformMatrix4fv(g_flat_mvp, 1, GL_FALSE, identity);
    glUniform1f(g_flat_zbias, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_fbo_texs[g_active_road_fbo]);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray((GLuint)g_flat_attr_pos);
    glEnableVertexAttribArray((GLuint)g_flat_attr_uv);
    glVertexAttribPointer((GLuint)g_flat_attr_pos, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float),
                          positions);
    glVertexAttribPointer((GLuint)g_flat_attr_uv, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), uv);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray((GLuint)g_flat_attr_pos);
    glDisableVertexAttribArray((GLuint)g_flat_attr_uv);
    if (glGetError() != GL_NO_ERROR) {
        g_frame_valid = 0;
    }
    fbo_unbind();
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (!g_frame_valid ||
        !cr_stock_runtime_road(g_fbo_texs[FBO_ROAD_OPACITY], g_mask_half_w, g_mask_half_h)) {
        g_frame_valid = 0;
    }
    use_lit_program();
}

void render_composite(void) {
    /* Composite to screen as 3D quads with materials + perspective */
    use_lit_program();
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    /* RGB is associated as it enters the transparent framebuffer. Alpha must
     * use source-over too, not SRC_ALPHA (which incorrectly squares it). */
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    /* Layer 1: Road (combined outline+fill via painter's algorithm).
     * tex_mode 7 reads FBO RGB as base color -- white border gets paint-like shading,
     * grey fill gets asphalt-like shading, all with one material preset. */
    composite_road_layer();

    use_lit_program();

    g_masks_dirty = 0;
}

void render_reset_depth(void) {
    glClear(GL_DEPTH_BUFFER_BIT);
    g_z_bias = 0.0f;
}

/* ================================================================
 * 3D Primitives -- extrude 2D shapes into boxes/prisms
 *
 * All functions take 2D coordinates (x, y_2d).
 * In mask mode (tex_mode=3): flat 2D, y_2d maps to 3D z, y=0.
 * In normal mode (tex_mode=0): extruded 3D.
 * ================================================================ */

static float cur_base(void) {
    return RAISE_BASE;
}
static float cur_top(void) {
    return RAISE_BASE + EXTRUDE_H;
}

void render_thick_line(float x0, float y0, float x1, float y1, float thickness, float r, float g,
                       float b, float a) {
    float z0 = y0, z1 = y1; /* 2D y -> 3D z */
    float bt = cur_base(), tp = cur_top();
    float dx = x1 - x0, dz = z1 - z0;
    float len = sqrtf(dx * dx + dz * dz);
    if (len < 1e-6f) {
        return;
    }

    float t2 = thickness * 0.5f;
    float nx = (-dz / len) * t2; /* perpendicular offset */
    float nz = (dx / len) * t2;

    /* 4 corners */
    float ax = x0 + nx, az = z0 + nz; /* left-near */
    float bx = x0 - nx, bz = z0 - nz; /* right-near */
    float cx = x1 - nx, cz = z1 - nz; /* right-far */
    float ex = x1 + nx, ez = z1 + nz; /* left-far */

    float snx = nx / t2, snz = nz / t2;   /* side normal (unit) */
    float fdx = dx / len, fdz = dz / len; /* forward normal (unit) */

    vb_reset();
    vb_quad(ax, tp, az, bx, tp, bz, cx, tp, cz, ex, tp, ez, 0, 1, 0);       /* top */
    vb_quad(ax, bt, az, ex, bt, ez, ex, tp, ez, ax, tp, az, snx, 0, snz);   /* left side */
    vb_quad(bx, tp, bz, cx, tp, cz, cx, bt, cz, bx, bt, bz, -snx, 0, -snz); /* right side */
    vb_quad(ax, tp, az, ax, bt, az, bx, bt, bz, bx, tp, bz, -fdx, 0, -fdz); /* near cap */
    vb_quad(ex, tp, ez, cx, tp, cz, cx, bt, cz, ex, bt, ez, fdx, 0, fdz);   /* far cap */
    vb_flush(r, g, b, a);
}

void render_disc(float cx, float cy, float radius, int segments, float r, float g, float b,
                 float a) {
    if (segments < 3) {
        segments = 3;
    }
    if (segments > 64) {
        segments = 64;
    }

    float bt = cur_base(), tp = cur_top();
    float cz = cy; /* 2D y -> 3D z */
    int i;

    vb_reset();

    /* Top face -- individual triangles */
    for (i = 0; i < segments; i++) {
        float a0 = 2.0f * (float)M_PI * i / segments;
        float a1 = 2.0f * (float)M_PI * (i + 1) / segments;
        float px0 = cx + radius * cosf(a0), pz0 = cz + radius * sinf(a0);
        float px1 = cx + radius * cosf(a1), pz1 = cz + radius * sinf(a1);
        vb_v(cx, tp, cz, 0, 1, 0);
        vb_v(px0, tp, pz0, 0, 1, 0);
        vb_v(px1, tp, pz1, 0, 1, 0);
    }

    /* Side faces */
    for (i = 0; i < segments; i++) {
        float a0 = 2.0f * (float)M_PI * i / segments;
        float a1 = 2.0f * (float)M_PI * (i + 1) / segments;
        float c0 = cosf(a0), s0 = sinf(a0);
        float c1 = cosf(a1), s1 = sinf(a1);
        float px0 = cx + radius * c0, pz0 = cz + radius * s0;
        float px1 = cx + radius * c1, pz1 = cz + radius * s1;
        float anx = (c0 + c1) * 0.5f, anz = (s0 + s1) * 0.5f;
        float al = sqrtf(anx * anx + anz * anz);
        if (al > 0.001f) {
            anx /= al;
            anz /= al;
        }

        vb_v(px0, tp, pz0, anx, 0, anz);
        vb_v(px1, tp, pz1, anx, 0, anz);
        vb_v(px1, bt, pz1, anx, 0, anz);
        vb_v(px0, tp, pz0, anx, 0, anz);
        vb_v(px1, bt, pz1, anx, 0, anz);
        vb_v(px0, bt, pz0, anx, 0, anz);
    }

    vb_flush(r, g, b, a);
}
