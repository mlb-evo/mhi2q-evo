/* Persistent background: native video window 3 can disappear without changing ctx81. */
#include "../common/async_log.h"
#include "background.h"
#include "cluster_surface.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdlib.h>
#include <stdio.h>
#include "resources/initializing.h"
static cluster_surface_t *window;
static EGLDisplay display = EGL_NO_DISPLAY;
static EGLContext context = EGL_NO_CONTEXT;
static EGLSurface surface = EGL_NO_SURFACE;
static GLuint program, textures[3];
static GLuint compile_shader(GLenum type, const char *source) {
    GLuint id = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(id, 1, &source, NULL);
    glCompileShader(id);
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(id);
        return 0;
    }
    return id;
}
static int create_art(void) {
    const char *vs = "attribute vec2 pos; attribute vec2 uv; varying vec2 tex; void "
                     "main(){tex=uv;gl_Position=vec4(pos,0.0,1.0);}";
    const char *fs = "precision mediump float; varying vec2 tex; uniform sampler2D art; void "
                     "main(){gl_FragColor=texture2D(art,tex);}";
    GLuint v = compile_shader(GL_VERTEX_SHADER, vs), f = compile_shader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) {
        if (v)
            glDeleteShader(v);
        if (f)
            glDeleteShader(f);
        return -1;
    }
    program = glCreateProgram();
    glAttachShader(program, v);
    glAttachShader(program, f);
    glBindAttribLocation(program, 0, "pos");
    glBindAttribLocation(program, 1, "uv");
    glLinkProgram(program);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok)
        return -1;
    const unsigned total = 1440 * 455;
    unsigned char *pixels = malloc(total * 3);
    if (!pixels)
        return -1;
    glGenTextures(3, textures);
    for (unsigned mode = 0; mode < 3; ++mode) {
        unsigned used = 0;
        for (unsigned i = 0; i < shell_art[mode].size; i += 2) {
            unsigned count = shell_art[mode].runs[i], index = shell_art[mode].runs[i + 1] * 3;
            if (!count || count > total - used) {
                free(pixels);
                return -1;
            }
            for (unsigned j = 0; j < count; ++j) {
                for (unsigned c = 0; c < 3; ++c)
                    pixels[used * 3 + c] = shell_art[mode].palette[index + c];
                ++used;
            }
        }
        if (used != total) {
            free(pixels);
            return -1;
        }
        glBindTexture(GL_TEXTURE_2D, textures[mode]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1440, 455, 0, GL_RGB, GL_UNSIGNED_BYTE, pixels);
    }
    free(pixels);
    return glGetError() == GL_NO_ERROR ? 0 : -1;
}
int vs_background_open(void) {
    cluster_surface_cfg cfg = {99, 1440, 455, 8, 0x20, 2, 0};
    window = cluster_surface_create(&cfg);
    if (!window)
        return -1;
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint n;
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
    const EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, 0, 0) ||
        !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(display, attrs, &config, 1, &n) || n < 1)
        goto fail;
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, ca);
    if (context == EGL_NO_CONTEXT)
        goto fail;
    surface = eglCreateWindowSurface(display, config,
                                     (EGLNativeWindowType)cluster_surface_window(window), 0);
    if (surface == EGL_NO_SURFACE || !eglMakeCurrent(display, surface, surface, context))
        goto fail;
    if (create_art() || vs_background_draw(0))
        goto fail;
    cp_log_printf("VS shell-style=audi-carplay-v3 profiles=3 embedded=1 texture-upload=once\n");
    return 0;
fail:
    vs_background_close();
    return -1;
}
int vs_background_draw(int mode) {
    if (cluster_surface_lost(window))
        return -1;
    if (mode < 0 || mode > 2)
        mode = 0;
    /* Each static image is uploaded once; each refresh is a single textured quad. */
    static const GLfloat quad[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
    glViewport(0, 0, 1440, 455);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[mode]);
    glUniform1i(glGetUniformLocation(program, "art"), 0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), quad + 2);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return glGetError() == GL_NO_ERROR && eglSwapBuffers(display, surface) ? 0 : -1;
}

void vs_background_close(void) {
    if (display != EGL_NO_DISPLAY) {
        glDeleteTextures(3, textures);
        textures[0] = textures[1] = textures[2] = 0;
        if (program)
            glDeleteProgram(program);
        program = 0;
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface != EGL_NO_SURFACE)
            eglDestroySurface(display, surface);
        if (context != EGL_NO_CONTEXT)
            eglDestroyContext(display, context);
        eglTerminate(display);
    }
    cluster_surface_destroy(window);
    window = 0;
    display = EGL_NO_DISPLAY;
    surface = EGL_NO_SURFACE;
    context = EGL_NO_CONTEXT;
}
