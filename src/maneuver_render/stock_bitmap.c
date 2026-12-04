#include "stock_bitmap.h"
#include "../common/async_log.h"
#include <stdlib.h>
#include <string.h>

enum {
    STOCK_POS_ATTRIBUTE = 0,
    STOCK_UV_ATTRIBUTE = 1,
    STOCK_RGBA_CHANNELS = 4,
    STOCK_VERTEX_FLOATS = 4,
    STOCK_QUAD_VERTICES = 6,
    STOCK_MAX_IMAGE_SIDE = 2048,
    STOCK_MAX_CANVAS_SIDE = 4096
};

struct cr_stock_bitmap_pass {
    GLuint program, buffer;
    GLint canvas, sampler;
    int width, height, active;
};

static GLuint compile(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    GLint ok = 0;
    if (!shader) {
        return 0;
    }
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char detail[512];
        glGetShaderInfoLog(shader, sizeof(detail), NULL, detail);
        cp_log_printf("stock-bitmap: shader failed: %s\n", detail);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

cr_stock_bitmap_pass_t *cr_stock_bitmap_create(void) {
    static const char vertex[] = SHADER_HEADER SHADER_PRECISION
        "attribute vec2 a_position; attribute vec2 a_uv;\n"
        "uniform vec2 u_canvas; varying vec2 v_uv;\n"
        "void main(){ v_uv=a_uv; gl_Position=vec4(a_position.x/u_canvas.x*2.0-1.0,"
        "1.0-a_position.y/u_canvas.y*2.0,0.0,1.0); }\n";
    static const char fragment[] =
        SHADER_HEADER SHADER_PRECISION "varying vec2 v_uv; uniform sampler2D u_image;\n"
                                       "void main(){ gl_FragColor=texture2D(u_image,v_uv); }\n";
    GLuint vs = compile(GL_VERTEX_SHADER, vertex), fs = compile(GL_FRAGMENT_SHADER, fragment);
    cr_stock_bitmap_pass_t *pass = calloc(1, sizeof(*pass));
    if (pass && vs && fs) {
        pass->program = glCreateProgram();
        glAttachShader(pass->program, vs);
        glAttachShader(pass->program, fs);
        glBindAttribLocation(pass->program, STOCK_POS_ATTRIBUTE, "a_position");
        glBindAttribLocation(pass->program, STOCK_UV_ATTRIBUTE, "a_uv");
        glLinkProgram(pass->program);
        GLint ok = 0;
        glGetProgramiv(pass->program, GL_LINK_STATUS, &ok);
        if (ok) {
            pass->canvas = glGetUniformLocation(pass->program, "u_canvas");
            pass->sampler = glGetUniformLocation(pass->program, "u_image");
            glGenBuffers(1, &pass->buffer);
        }
    }
    if (vs) {
        glDeleteShader(vs);
    }
    if (fs) {
        glDeleteShader(fs);
    }
    if (!pass || !pass->buffer || pass->canvas < 0 || pass->sampler < 0) {
        cp_log_puts("stock-bitmap: could not create GL pass\n");
        cr_stock_bitmap_destroy(pass);
        return NULL;
    }
    return pass;
}

void cr_stock_bitmap_destroy(cr_stock_bitmap_pass_t *pass) {
    if (!pass) {
        return;
    }
    cr_stock_bitmap_end(pass);
    if (pass->buffer) {
        glDeleteBuffers(1, &pass->buffer);
    }
    if (pass->program) {
        glDeleteProgram(pass->program);
    }
    free(pass);
}

int cr_stock_bitmap_upload(const unsigned char *pixels, int width, int height, size_t bytes,
                           cr_stock_bitmap_t *out) {
    GLuint texture = 0;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!pixels || width <= 0 || height <= 0 || width > STOCK_MAX_IMAGE_SIDE ||
        height > STOCK_MAX_IMAGE_SIDE || bytes != (size_t)width * height * STOCK_RGBA_CHANNELS) {
        return 0;
    }
    GLint previous_texture, alignment;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    int ok = texture && glGetError() == GL_NO_ERROR;
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glBindTexture(GL_TEXTURE_2D, (GLuint)previous_texture);
    if (ok) {
        *out = (cr_stock_bitmap_t){texture, width, height};
    } else {
        if (texture) {
            glDeleteTextures(1, &texture);
        }
        cp_log_puts("stock-bitmap: texture upload failed\n");
    }
    return ok;
}

void cr_stock_bitmap_free(cr_stock_bitmap_t *bitmap) {
    if (!bitmap) {
        return;
    }
    if (bitmap->texture) {
        glDeleteTextures(1, &bitmap->texture);
    }
    memset(bitmap, 0, sizeof(*bitmap));
}

int cr_stock_bitmap_begin(cr_stock_bitmap_pass_t *pass, int width, int height) {
    if (!pass || pass->active || width <= 0 || height <= 0 || width > STOCK_MAX_CANVAS_SIDE ||
        height > STOCK_MAX_CANVAS_SIDE) {
        return 0;
    }
    pass->width = width;
    pass->height = height;
    pass->active = 1;
    glViewport(0, 0, width, height);
    glUseProgram(pass->program);
    glBindBuffer(GL_ARRAY_BUFFER, pass->buffer);
    glUniform2f(pass->canvas, (float)width, (float)height);
    glUniform1i(pass->sampler, 0);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    glEnableVertexAttribArray(STOCK_POS_ATTRIBUTE);
    glEnableVertexAttribArray(STOCK_UV_ATTRIBUTE);
    glVertexAttribPointer(STOCK_POS_ATTRIBUTE, 2, GL_FLOAT, GL_FALSE,
                          STOCK_VERTEX_FLOATS * sizeof(float), (const void *)0);
    glVertexAttribPointer(STOCK_UV_ATTRIBUTE, 2, GL_FLOAT, GL_FALSE,
                          STOCK_VERTEX_FLOATS * sizeof(float), (const void *)(2 * sizeof(float)));
    return 1;
}

int cr_stock_bitmap_draw(cr_stock_bitmap_pass_t *pass, const cr_stock_bitmap_t *bitmap, int x,
                         int y, int clip_x, int clip_y, int clip_width, int clip_height) {
    if (!pass || !pass->active || !bitmap || !bitmap->texture || clip_width <= 0 ||
        clip_height <= 0 || clip_x < 0 || clip_y < 0 || clip_x > pass->width ||
        clip_y > pass->height || clip_width > pass->width - clip_x ||
        clip_height > pass->height - clip_y || x < -STOCK_MAX_CANVAS_SIDE ||
        x > STOCK_MAX_CANVAS_SIDE || y < -STOCK_MAX_CANVAS_SIDE || y > STOCK_MAX_CANVAS_SIDE) {
        return 0;
    }
    float left = (float)x, right = left + bitmap->width;
    float top = (float)y, bottom = top + bitmap->height;
    const float vertices[STOCK_QUAD_VERTICES * STOCK_VERTEX_FLOATS] = {
        left, top, 0, 0, right, top,    1, 0, right, bottom, 1, 1,
        left, top, 0, 0, right, bottom, 1, 1, left,  bottom, 0, 1};
    glScissor(clip_x, pass->height - clip_y - clip_height, clip_width, clip_height);
    glBindTexture(GL_TEXTURE_2D, bitmap->texture);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, STOCK_QUAD_VERTICES);
    return glGetError() == GL_NO_ERROR;
}

void cr_stock_bitmap_end(cr_stock_bitmap_pass_t *pass) {
    if (!pass || !pass->active) {
        return;
    }
    glDisableVertexAttribArray(STOCK_POS_ATTRIBUTE);
    glDisableVertexAttribArray(STOCK_UV_ATTRIBUTE);
    glDisable(GL_SCISSOR_TEST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
    pass->active = 0;
}
