#include "log.h"
/* Shared EGLImage renderer: cluster displayable3 or opt-in main MMI displayable59.
 * Context selection stays outside the renderer. Cluster output crops to455 rows;
 * main output preserves the complete1024x480 frame. */
#include "display.h"
#include "layout.h"
#include "overlay.h"
#include "cadence.h"
#ifdef CARPLAY_MAIN_DISPLAY
#include "main_surface.h"
#define VP_OUTPUT_W CP_MAIN_VIDEO_W
#define VP_OUTPUT_H CP_MAIN_VIDEO_H
#define VP_SURFACE_WINDOW vp_main_surface_window
#define VP_SURFACE_LOST vp_main_surface_lost
#else
#include "cluster_surface.h"
#define VP_OUTPUT_W 1440
#define VP_OUTPUT_H 455
#define VP_SURFACE_WINDOW cluster_surface_window
#define VP_SURFACE_LOST cluster_surface_lost
#endif
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <sys/dispatch.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <errno.h>
#define SHARED_MAX 32
#define EXTERNAL_TEXTURE 0x8d65
#if CARPLAY_SS_PERCENT > 100
#define VP_UV_PRECISION "highp "
#define VP_FRAGMENT_PRECISION "highp"
#else
#define VP_UV_PRECISION ""
#define VP_FRAGMENT_PRECISION "mediump"
#endif
typedef void *(*CreateImage)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
typedef EGLBoolean (*DestroyImage)(EGLDisplay, void *);
typedef void (*BindImage)(GLenum, void *);
struct VPDisplay {
#ifdef CARPLAY_MAIN_DISPLAY
    VPMainSurface *screen;
#else
    cluster_surface_t *screen;
#endif
    screen_context_t shared_context;
    screen_window_t shared_window;
    screen_buffer_t buffers[SHARED_MAX];
    screen_pixmap_t pixmaps[SHARED_MAX];
    void *images[SHARED_MAX], *pointers[SHARED_MAX];
    GLuint shared_textures[SHARED_MAX], shared_program;
    DestroyImage destroy_image;
    unsigned shared_count, shared_slot;
    int shared, retired;
    name_attach_t *instance;
    EGLDisplay display;
    EGLSurface surface;
    EGLContext context;
    GLuint hud_program, hud_texture;
    VPMetrics *metrics;
    int overlay, view_mode, current;
    probe_geometry geometry;
    unsigned area_width;
    double hud_updated, surface_checked, pulse_written;
    int surface_checked_once, pulse_written_once;
    uint8_t hud_pixels[VP_HUD_W * VP_HUD_H * 3];
    unsigned frames, width, height;
    int control_fd;
};
static double gfx_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
static GLuint shader(GLenum type, const char *text) {
    vp_log("VP gfx-begin shader-create type=0x%x\n", (unsigned)type);
    GLuint id = glCreateShader(type);
    GLint ok = 0;
    if (!id)
        return 0;
    vp_log("VP gfx-begin shader-compile type=0x%x\n", (unsigned)type);
    glShaderSource(id, 1, &text, NULL);
    glCompileShader(id);
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[256] = {0};
        glGetShaderInfoLog(id, sizeof(log), NULL, log);
        vp_log("VP shader-failed type=0x%x log=%.255s\n", (unsigned)type, log);
        glDeleteShader(id);
        return 0;
    }
    return id;
}
static GLuint program(const char *frag) {
    const char *vert = "attribute vec2 p;attribute vec2 u;varying " VP_UV_PRECISION
                       "vec2 uv;void main(){gl_Position=vec4(p,0.,1.);uv=u;}";
    GLuint vs = shader(GL_VERTEX_SHADER, vert), fs = shader(GL_FRAGMENT_SHADER, frag);
    if (!vs || !fs) {
        if (vs)
            glDeleteShader(vs);
        if (fs)
            glDeleteShader(fs);
        return 0;
    }
    GLuint id = glCreateProgram();
    if (id) {
        glAttachShader(id, vs);
        glAttachShader(id, fs);
        glBindAttribLocation(id, 0, "p");
        glBindAttribLocation(id, 1, "u");
        glLinkProgram(id);
        GLint linked;
        glGetProgramiv(id, GL_LINK_STATUS, &linked);
        if (!linked) {
            glDeleteProgram(id);
            id = 0;
        }
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return id;
}
VPDisplay *vp_display_open(VPMetrics *metrics, int overlay) {
    const char *stage = "allocate";
#define GFX_STAGE(name)                                                                            \
    do {                                                                                           \
        stage = name;                                                                              \
        vp_log("VP gfx-begin %s\n", stage);                                                        \
    } while (0)
    VPDisplay *v = calloc(1, sizeof(*v));
    if (!v)
        return NULL;
    v->metrics = metrics;
#ifdef CARPLAY_MAIN_DISPLAY
    (void)overlay;
    v->overlay = 0;
#else
    v->overlay = overlay;
#endif
    v->view_mode = 0;
    v->control_fd = -1;
    probe_geometry_profile(&v->geometry, 0);
    v->display = EGL_NO_DISPLAY;
    v->surface = EGL_NO_SURFACE;
    v->context = EGL_NO_CONTEXT;
    /* Standalone SSH launches do not inherit the renderer supervisor's setup.
     * Set up graphics for direct executable launches. */
    GFX_STAGE("graphics-environment");
    if (!getenv("GRAPHICS_ROOT") && setenv("GRAPHICS_ROOT", "/proc/boot", 0))
        goto fail;
    if (!getenv("IPL_CONFIG_DIR") && setenv("IPL_CONFIG_DIR", "/etc/eso/production", 0))
        goto fail;
    vp_log("VP graphics-env GRAPHICS_ROOT=%s IPL_CONFIG_DIR=%s\n", getenv("GRAPHICS_ROOT"),
           getenv("IPL_CONFIG_DIR"));
    GFX_STAGE("name-attach");
#ifdef CARPLAY_MAIN_DISPLAY
    v->instance = name_attach(NULL, VP_MAIN_INSTANCE_NAME, 0);
#else
    v->instance = name_attach(NULL, "carplay-map-probe-id3", 0);
#endif
    if (!v->instance)
        goto fail;
    GFX_STAGE("screen-window");
#ifdef CARPLAY_MAIN_DISPLAY
    v->screen = vp_main_surface_create();
#else
    cluster_surface_cfg cfg = {3, VP_OUTPUT_W, VP_OUTPUT_H, 8, 0x20, 2, 0};
    v->screen = cluster_surface_create(&cfg);
#endif
    if (!v->screen)
        goto fail;
    int hidden = 0;
    if (screen_set_window_property_iv(VP_SURFACE_WINDOW(v->screen), SCREEN_PROPERTY_VISIBLE,
                                      &hidden))
        goto fail;
    GFX_STAGE("eglGetDisplay");
    v->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major, minor, count;
    EGLConfig config;
    const EGLint attrs[] = {EGL_SURFACE_TYPE,
                            EGL_WINDOW_BIT,
                            EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES2_BIT,
                            EGL_RED_SIZE,
                            8,
                            EGL_GREEN_SIZE,
                            8,
                            EGL_BLUE_SIZE,
                            8,
                            EGL_ALPHA_SIZE,
                            8,
                            EGL_NONE};
    const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    if (v->display == EGL_NO_DISPLAY)
        goto fail;
    GFX_STAGE("eglInitialize");
    if (!eglInitialize(v->display, &major, &minor))
        goto fail;
    vp_log("VP EGL version=%d.%d\n", major, minor);
    GFX_STAGE("eglChooseConfig");
    if (!eglChooseConfig(v->display, attrs, &config, 1, &count) || count < 1)
        goto fail;
    GFX_STAGE("eglBindAPI");
    if (!eglBindAPI(EGL_OPENGL_ES_API))
        goto fail;
    GFX_STAGE("eglCreateContext");
    v->context = eglCreateContext(v->display, config, EGL_NO_CONTEXT, ctx);
    if (v->context == EGL_NO_CONTEXT)
        goto fail;
    GFX_STAGE("eglCreateWindowSurface");
    v->surface = eglCreateWindowSurface(v->display, config,
                                        (EGLNativeWindowType)VP_SURFACE_WINDOW(v->screen), NULL);
    if (v->surface == EGL_NO_SURFACE)
        goto fail;
    GFX_STAGE("eglMakeCurrent");
    if (!eglMakeCurrent(v->display, v->surface, v->surface, v->context))
        goto fail;
    v->current = 1;
    GFX_STAGE("eglSwapInterval");
    if (!eglSwapInterval(v->display, 0))
        goto fail;
#ifndef CARPLAY_MAIN_DISPLAY
    { /* Allocate once so the service menu can open without restarting OMX. */
        v->hud_program = program(
            "precision mediump float;varying " VP_UV_PRECISION
            "vec2 uv;uniform sampler2D t;void main(){gl_FragColor=vec4(texture2D(t,uv).rgb,1.);}");
        if (!v->hud_program)
            goto fail;
        glUseProgram(v->hud_program);
        glUniform1i(glGetUniformLocation(v->hud_program, "t"), 0);
        GFX_STAGE("hud-texture");
        glGenTextures(1, &v->hud_texture);
        glBindTexture(GL_TEXTURE_2D, v->hud_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, VP_HUD_W, VP_HUD_H, 0, GL_RGB, GL_UNSIGNED_BYTE,
                     v->hud_pixels);
    }
#endif
    GFX_STAGE("viewport");
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glViewport(0, 0, VP_OUTPUT_W, VP_OUTPUT_H);
    if (glGetError() != GL_NO_ERROR)
        goto fail;
#ifdef CARPLAY_MAIN_DISPLAY
    vp_log("VP display-ready id=59 hidden-until-first-frame=1 crop=none\n");
#else
    vp_log("VP display-ready id=3 hidden-until-first-frame=1 crop=bottom-one-pixel\n");
#endif
    return v;
fail:
    vp_log("VP display-create-failed stage=%s\n", stage);
    vp_display_close(v);
    return NULL;
#undef GFX_STAGE
}
int vp_display_shared(VPDisplay *v, unsigned count, unsigned bytes, int omx_stride,
                      unsigned slice) {
    if (!v || !count || count > SHARED_MAX ||
        !vp_layout_valid(CP_VIDEO_W, CP_CODED_H, omx_stride, slice, bytes))
        return -1;
    CreateImage create = (CreateImage)eglGetProcAddress("eglCreateImageKHR");
    BindImage bind = (BindImage)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    v->destroy_image = (DestroyImage)eglGetProcAddress("eglDestroyImageKHR");
    if (!create || !bind || !v->destroy_image)
        return -1;
    int zero = 0, format = 0x1000c, usage = 0x4a4, size[2] = {CP_VIDEO_W, CP_CODED_H}, actual = 0;
    if (screen_create_context(&v->shared_context, 0) ||
        screen_create_window(&v->shared_window, v->shared_context) ||
        screen_set_window_property_iv(v->shared_window, SCREEN_PROPERTY_VISIBLE, &zero) ||
        screen_set_window_property_iv(v->shared_window, SCREEN_PROPERTY_FORMAT, &format) ||
        screen_set_window_property_iv(v->shared_window, SCREEN_PROPERTY_USAGE, &usage) ||
        screen_set_window_property_iv(v->shared_window, SCREEN_PROPERTY_SIZE, size) ||
        screen_set_window_property_iv(v->shared_window, SCREEN_PROPERTY_BUFFER_SIZE, size) ||
        screen_create_window_buffers(v->shared_window, (int)count) ||
        screen_get_window_property_iv(v->shared_window, SCREEN_PROPERTY_BUFFER_COUNT, &actual) ||
        actual != (int)count ||
        screen_get_window_property_pv(v->shared_window, SCREEN_PROPERTY_RENDER_BUFFERS,
                                      (void **)v->buffers))
        return -1;
    v->shared_count = count;
    glActiveTexture(GL_TEXTURE0);
    for (unsigned i = 0; i < count; ++i) {
        int f = 0, stride = 0, capacity = 0, offsets[3] = {0}, dimensions[2] = {0};
        if (screen_get_buffer_property_iv(v->buffers[i], SCREEN_PROPERTY_FORMAT, &f) ||
            screen_get_buffer_property_iv(v->buffers[i], SCREEN_PROPERTY_STRIDE, &stride) ||
            screen_get_buffer_property_iv(v->buffers[i], SCREEN_PROPERTY_PLANAR_OFFSETS, offsets) ||
            screen_get_buffer_property_iv(v->buffers[i], SCREEN_PROPERTY_BUFFER_SIZE, dimensions) ||
            screen_get_buffer_property_iv(v->buffers[i], SCREEN_PROPERTY_SIZE, &capacity) ||
            screen_get_buffer_property_pv(v->buffers[i], SCREEN_PROPERTY_POINTER,
                                          &v->pointers[i]) ||
            !v->pointers[i] || f != 0x1000c || stride != omx_stride || offsets[0] ||
            offsets[1] != (int)vp_plane_bytes(omx_stride, slice) || capacity < 0 ||
            (unsigned)capacity < bytes || dimensions[0] != CP_VIDEO_W ||
            dimensions[1] != CP_CODED_H)
            return -1;
        if (screen_create_pixmap(&v->pixmaps[i], v->shared_context) ||
            screen_attach_pixmap_buffer(v->pixmaps[i], v->buffers[i]))
            return -1;
        v->images[i] =
            create(v->display, EGL_NO_CONTEXT, 0x30b0, (EGLClientBuffer)v->pixmaps[i], NULL);
        if (!v->images[i])
            return -1;
        glGenTextures(1, &v->shared_textures[i]);
        glBindTexture(EXTERNAL_TEXTURE, v->shared_textures[i]);
        glTexParameteri(EXTERNAL_TEXTURE, GL_TEXTURE_MIN_FILTER,
                        CARPLAY_SS_PERCENT > 100 ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(EXTERNAL_TEXTURE, GL_TEXTURE_MAG_FILTER,
                        CARPLAY_SS_PERCENT > 100 ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(EXTERNAL_TEXTURE, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(EXTERNAL_TEXTURE, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        bind(EXTERNAL_TEXTURE, v->images[i]);
        if (glGetError() != GL_NO_ERROR)
            return -1;
    }
    v->shared_program = program("#extension GL_OES_EGL_image_external : require\n"
                                "precision " VP_FRAGMENT_PRECISION " float;varying " VP_UV_PRECISION
                                "vec2 uv;uniform samplerExternalOES t;"
                                "void main(){gl_FragColor=texture2D(t,uv);}");
    if (!v->shared_program)
        return -1;
    glUseProgram(v->shared_program);
    glUniform1i(glGetUniformLocation(v->shared_program, "t"), 0);
    v->shared = 1;
    vp_log("VP output-path=eglimage-shared buffers=%u cpu-unpack=0 texture-upload=0 "
           "barrier=glFinish hold-last=1\n",
           count);
    return glGetError() == GL_NO_ERROR ? 0 : -1;
}
void *vp_display_buffer(VPDisplay *v, unsigned slot) {
    return v && slot < v->shared_count ? v->pointers[slot] : NULL;
}
void vp_display_area(VPDisplay *v, unsigned width) {
    if (v->area_width != width)
        vp_log("VP displayed-area width=%u\n", width);
    v->area_width = width;
}
int vp_display_shared_frame(VPDisplay *v, unsigned slot) {
    if (!v || !v->shared || slot >= v->shared_count)
        return -1;
    v->shared_slot = slot;
    v->width = CP_VIDEO_W;
    v->height = CP_CODED_H;
    v->metrics->unpack_ms = v->metrics->upload_ms = 0;
    return vp_display_refresh(v);
}
void vp_display_control_fd(VPDisplay *v, int fd) {
    if (v)
        v->control_fd = fd;
}
int vp_display_control(VPDisplay *v) {
    if (!v || v->control_fd < 0)
        return 0;
#ifdef CARPLAY_MAIN_DISPLAY
    /* Main has no cluster service-menu/view/capture protocol. */
    return -1;
#else
    char data[64];
    ssize_t n = recv(v->control_fd, data, sizeof(data), 0);
    if (n == 0)
        return -1;
    if (n < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
    int mode = v->view_mode;
    for (ssize_t i = 0; i < n; ++i) {
        if (data[i] == 'H' || data[i] == 'h') {
            v->overlay = data[i] == 'H' ? 2 : 0;
            v->hud_updated = 0;
            continue;
        }
        if (data[i] != 'F' && data[i] != 'S' && data[i] != 'C')
            return -1;
        mode = data[i] == 'C' ? 2 : data[i] == 'S';
    }
    if (v->view_mode != mode) {
        double at = gfx_now();
        vp_log("VP view-received mode=%d mono=%.3f\n", mode, at);
        v->view_mode = mode;
    }
    probe_geometry_profile(&v->geometry, v->view_mode);
    return 0;
#endif
}
#ifndef CARPLAY_MAIN_DISPLAY
static void box(int x, int y, int w, int h, float r, float g, float b) {
    glScissor(x, 455 - y - h, w, h);
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}
static void border(probe_rect r, int dashed, float red, float green, float blue) {
    int step = dashed ? 24 : r.w;
    for (int x = 0; x < r.w; x += step) {
        int n = dashed ? 16 : r.w;
        if (n > r.w - x)
            n = r.w - x;
        box(r.x + x, r.y, n, 3, red, green, blue);
        box(r.x + x, r.y + r.h - 3, n, 3, red, green, blue);
    }
    step = dashed ? 24 : r.h;
    for (int y = 0; y < r.h; y += step) {
        int n = dashed ? 16 : r.h;
        if (n > r.h - y)
            n = r.h - y;
        box(r.x, r.y + y, 3, n, red, green, blue);
        box(r.x + r.w - 3, r.y + y, 3, n, red, green, blue);
    }
}
static void draw_hud(VPDisplay *v) {
    glUseProgram(v->hud_program);
    glActiveTexture(GL_TEXTURE0);
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return;
    double at = ts.tv_sec + ts.tv_nsec / 1e9;
    if (at - v->hud_updated >= 0.25) {
        if (v->overlay == 2)
            vp_service_pixels(v->hud_pixels, v->metrics, at, v->view_mode, &v->geometry);
        else
            vp_overlay_pixels(v->hud_pixels, v->metrics, at, v->view_mode, &v->geometry);
        glBindTexture(GL_TEXTURE_2D, v->hud_texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, VP_HUD_W, VP_HUD_H, GL_RGB, GL_UNSIGNED_BYTE,
                        v->hud_pixels);
        v->hud_updated = at;
    }
    glEnable(GL_SCISSOR_TEST);
    if (v->overlay == 1)
        border(v->geometry.view, 0, 0.1f, 0.65f, 1);
    if (v->overlay == 1 && v->view_mode >= 0)
        border(v->geometry.safe, 1, 1, 0.5f, 0.1f);
    glDisable(GL_SCISSOR_TEST);
    int x = v->view_mode >= 0 ? v->geometry.safe.x + 6 : (1440 - VP_HUD_W) / 2;
    int y = v->view_mode >= 0 ? v->geometry.safe.y + 6 : 12;
    GLfloat left = 2.0f * x / 1440 - 1, right = 2.0f * (x + VP_HUD_W) / 1440 - 1;
    GLfloat top = 1 - 2.0f * y / 455, bottom = 1 - 2.0f * (y + VP_HUD_H) / 455;
    const GLfloat quad[] = {left, bottom, 0, 1, right, bottom, 1, 1,
                            left, top,    0, 0, right, top,    1, 0};
    glBindTexture(GL_TEXTURE_2D, v->hud_texture);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), quad + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
#endif
int vp_display_view_mode(VPDisplay *v) {
    return v ? v->view_mode : -1;
}
int vp_display_refresh(VPDisplay *v) {
    if (!v || !v->width || v->retired)
        return -1;
    double render_start = gfx_now();
#ifdef CARPLAY_MAIN_DISPLAY
    int lost = VP_SURFACE_LOST(v->screen);
    vp_metrics_peak(v->metrics, VP_SURFACE, (gfx_now() - render_start) * 1000);
    if (lost) {
        return -1;
    }
#else
    if (vp_cadence_due(render_start, v->surface_checked, v->surface_checked_once)) {
        int lost = VP_SURFACE_LOST(v->screen);
        vp_metrics_peak(v->metrics, VP_SURFACE, (gfx_now() - render_start) * 1000);
        if (lost)
            return -1;
        v->surface_checked = render_start;
        v->surface_checked_once = 1;
    }
#endif
    /* Y/UV rows are top-down; texture t=0 belongs at the top of the window. */
    GLfloat bottom = (GLfloat)CP_VIDEO_H / (GLfloat)v->height;
    const GLfloat vertices[] = {-1, -1, 0, bottom, 1, -1, 1, bottom, -1, 1, 0, 0, 1, 1, 1, 0};
    glUseProgram(v->shared_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(EXTERNAL_TEXTURE, v->shared_textures[v->shared_slot]);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), vertices);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), vertices + 2);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    (void)vp_display_view_mode(v);
#ifndef CARPLAY_MAIN_DISPLAY
    if (v->overlay)
        draw_hud(v);
#endif
    if (v->shared) {
        double finish = gfx_now();
        glFinish(); /* Complete reads before main recycles any old buffer. */
        vp_metrics_peak(v->metrics, VP_FINISH, (gfx_now() - finish) * 1000);
    }
    if (glGetError() != GL_NO_ERROR)
        return -1;
    double swap_start = gfx_now();
    if (!eglSwapBuffers(v->display, v->surface))
        return -1;
    v->metrics->render_ms = (swap_start - render_start) * 1000;
    double presented_at = gfx_now();
    v->metrics->swap_ms = (presented_at - swap_start) * 1000;
    vp_metrics_peak(v->metrics, VP_RENDER, v->metrics->render_ms);
    vp_metrics_peak(v->metrics, VP_SWAP, v->metrics->swap_ms);
    if (!v->frames) {
#ifdef CARPLAY_MAIN_DISPLAY
        if (vp_main_surface_present(v->screen))
            return -1;
#else
        int visible = 1;
        if (screen_set_window_property_iv(VP_SURFACE_WINDOW(v->screen), SCREEN_PROPERTY_VISIBLE,
                                          &visible))
            return -1;
#endif
    }
    ++v->frames;
    /* Nonblocking IPC pulse reflects actual successful swaps, including idle redraws.
     * Never queues old counts or touches the filesystem. */
    if (v->control_fd >= 0 &&
        vp_cadence_due(presented_at, v->pulse_written, v->pulse_written_once)) {
        char pulse = 'P';
        ssize_t n = send(v->control_fd, &pulse, 1, 0);
        if (n == 1) {
            v->pulse_written = presented_at;
            v->pulse_written_once = 1;
        } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            return -1;
    }
    return 0;
}
int vp_display_retire(VPDisplay *v) {
    if (v)
        v->retired = 1;
#ifdef CARPLAY_MAIN_DISPLAY
    return v ? vp_main_surface_retire(v->screen) : 0;
#else
    return 0;
#endif
}
int vp_display_close(VPDisplay *v) {
    if (!v)
        return 0;
    int result = vp_display_retire(v);
#define EGL_CLOSE(call)                                                                            \
    do {                                                                                           \
        int ok = (call);                                                                           \
        vp_log("VP graphics-close %s ok=%d egl=0x%x\n", #call, ok, (unsigned)eglGetError());       \
        if (!ok)                                                                                   \
            result = -1;                                                                           \
    } while (0)
    if (v->display != EGL_NO_DISPLAY && v->context != EGL_NO_CONTEXT) {
        if (v->current) {
            glFinish();
            for (unsigned i = 0; i < v->shared_count; ++i) {
                if (v->shared_textures[i])
                    glDeleteTextures(1, &v->shared_textures[i]);
                if (v->images[i] && !v->destroy_image(v->display, v->images[i]))
                    result = -1;
            }
            if (v->shared_program)
                glDeleteProgram(v->shared_program);
            if (v->hud_texture)
                glDeleteTextures(1, &v->hud_texture);
            if (v->hud_program)
                glDeleteProgram(v->hud_program);
            EGL_CLOSE(eglMakeCurrent(v->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
        }
        EGL_CLOSE(eglDestroyContext(v->display, v->context));
    }
    if (v->display != EGL_NO_DISPLAY && v->surface != EGL_NO_SURFACE)
        EGL_CLOSE(eglDestroySurface(v->display, v->surface));
    for (unsigned i = 0; i < v->shared_count; ++i)
        if (v->pixmaps[i] && screen_destroy_pixmap(v->pixmaps[i]))
            result = -1;
    if (v->shared_window && screen_destroy_window(v->shared_window))
        result = -1;
    if (v->shared_context && screen_destroy_context(v->shared_context))
        result = -1;
    if (v->screen) {
#ifdef CARPLAY_MAIN_DISPLAY
        if (vp_main_surface_destroy(v->screen))
            result = -1;
#else
        cluster_surface_destroy(v->screen);
#endif
    }
    if (v->display != EGL_NO_DISPLAY)
        EGL_CLOSE(eglTerminate(v->display));
    if (v->instance)
        name_detach(v->instance, 0);
    vp_log("VP graphics-close result=%d\n", result);
    free(v);
    return result;
#undef EGL_CLOSE
}
