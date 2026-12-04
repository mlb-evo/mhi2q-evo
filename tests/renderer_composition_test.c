/* Exercise the actual private composition pass with controlled GL receivers.
 * No context, driver program, socket or head-unit process is started. */
#include "../src/maneuver_render/render.c"
#include <assert.h>
static GLuint framebuffer, texture, program;
static GLint viewport[4];
static unsigned attributes, copies, roads, clears;
static int blend_on, depth_on, depth_write, copy_error;
static float received_alpha;
void glUseProgram(GLuint value) {
    program = value;
}
void glBindFramebuffer(GLenum target, GLuint value) {
    assert(target == GL_FRAMEBUFFER);
    framebuffer = value;
}
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    viewport[0] = x;
    viewport[1] = y;
    viewport[2] = w;
    viewport[3] = h;
}
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    assert(r == 0 && g == 0 && b == 0 && a == 0);
}
void glClear(GLbitfield mask) {
    assert(mask == GL_COLOR_BUFFER_BIT && framebuffer == 303);
    ++clears;
}
void glEnable(GLenum value) {
    assert(value == GL_BLEND || value == GL_DEPTH_TEST);
    if (value == GL_BLEND) {
        blend_on = 1;
    } else {
        depth_on = 1;
    }
}
void glDisable(GLenum value) {
    assert(value == GL_BLEND || value == GL_DEPTH_TEST);
    if (value == GL_BLEND) {
        blend_on = 0;
    } else {
        depth_on = 0;
    }
}
void glDepthMask(GLboolean value) {
    depth_write = value;
}
void glBlendFuncSeparate(GLenum src, GLenum dst, GLenum src_alpha, GLenum dst_alpha) {
    assert(src == GL_SRC_ALPHA && dst == GL_ONE_MINUS_SRC_ALPHA);
    assert(src_alpha == GL_ONE && dst_alpha == GL_ONE_MINUS_SRC_ALPHA);
}
void glUniform1f(GLint location, GLfloat value) {
    assert(program == 222);
    if (location == 104) {
        received_alpha = value;
    } else if (location == 103) {
        assert(value == 4);
    } else {
        assert(location == 107 && value == 0);
    }
}
void glUniform4fv(GLint location, GLsizei count, const GLfloat *value) {
    assert(program == 222 && location == 105 && count == 1 && value);
}
void glUniform1i(GLint location, GLint value) {
    assert(program == 222 && location == 106 && value == 0);
}
void glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value) {
    assert(program == 222 && location == 102 && count == 1 && !transpose);
    for (unsigned i = 0; i < 16; ++i) {
        assert(value[i] == (i % 5 == 0 ? 1 : 0));
    }
}
void glActiveTexture(GLenum value) {
    assert(value == GL_TEXTURE0);
}
void glBindTexture(GLenum target, GLuint value) {
    assert(target == GL_TEXTURE_2D && framebuffer == 303 && value != 33);
    texture = value;
}
void glBindBuffer(GLenum target, GLuint value) {
    assert(target == GL_ARRAY_BUFFER && value == 0);
}
void glEnableVertexAttribArray(GLuint index) {
    assert(index < 2);
    attributes |= 1u << index;
}
void glDisableVertexAttribArray(GLuint index) {
    assert(index < 2);
    attributes &= ~(1u << index);
}
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized,
                           GLsizei stride, const void *pointer) {
    assert(index < 2 && size == 3 && type == GL_FLOAT && !normalized);
    assert(stride == 3 * sizeof(float) && pointer);
}
void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    assert(mode == GL_TRIANGLES && first == 0 && count == 6);
    assert(framebuffer == 303 && program == 222 && attributes == 3);
    assert(!blend_on && !depth_on && !depth_write);
    assert(viewport[2] == 1024 && viewport[3] == 512);
    ++copies;
}
GLenum glGetError(void) {
    return copy_error ? GL_INVALID_OPERATION : GL_NO_ERROR;
}
int cr_stock_runtime_road(GLuint value, float half_w, float half_h) {
    assert(value == 33 && framebuffer == 999 && half_w > 0 && half_h > 0);
    assert(viewport[0] == 0 && viewport[1] == 0 && viewport[2] == 525 && viewport[3] == 290);
    assert(blend_on && depth_on && depth_write && attributes == 0);
    ++roads;
    return 1;
}
int main(void) {
    assert(FBO_COUNT == 3); /* Two road banks plus the private opacity target. */
    g_fbos[FBO_ROAD_CURRENT] = 301;
    g_fbos[FBO_ROAD_NEXT] = 302;
    g_fbos[FBO_ROAD_OPACITY] = 303;
    g_fbo_texs[FBO_ROAD_CURRENT] = 11;
    g_fbo_texs[FBO_ROAD_NEXT] = 22;
    g_fbo_texs[FBO_ROAD_OPACITY] = 33;
    g_ss_fbo = 999;
    g_fb_w = 525;
    g_fb_h = 290;
    g_fbo_w = 1024;
    g_fbo_h = 512;
    g_program = 111;
    g_flat_program = 222;
    g_flat_attr_pos = 0;
    g_flat_attr_uv = 1;
    g_flat_mvp = 102;
    g_flat_mode = 103;
    g_flat_alpha = 104;
    g_flat_entry_fade = 105;
    g_flat_tex = 106;
    g_flat_zbias = 107;
    for (int bank = 0; bank < 2; ++bank) {
        for (unsigned opacity = 0; opacity <= 2; ++opacity) {
            g_frame_valid = 1;
            g_global_alpha = opacity * .5f;
            unsigned before = roads;
            render_select_road_fbo(bank);
            render_composite();
            assert(texture == (bank ? 22u : 11u) && received_alpha == opacity * .5f);
            assert(roads == before + 1 && program == 111 && g_frame_valid);
        }
    }
    assert(copies == 6 && clears == 6 && roads == 6);
    copy_error = 1;
    render_composite();
    assert(!g_frame_valid && roads == 6 && framebuffer == 999 && program == 111);
    assert(blend_on && depth_on && depth_write && attributes == 0);
    return 0;
}
