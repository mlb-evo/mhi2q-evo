#include "stock_program.h"
#include "../common/async_log.h"
#include <limits.h>
#include <string.h>
enum {
    /* GL_OES_get_program_binary tokens, same values in the core API. */
    STOCK_GL_NUM_PROGRAM_BINARY_FORMATS = 0x87fe,
    STOCK_GL_PROGRAM_BINARY_FORMATS = 0x87ff,
    /* Internal query budget, not a GL limit. */
    STOCK_MAX_BINARY_FORMATS = 64
};
static int contract(const cr_stock_material_t *m, const char *const *names, size_t material_count) {
    size_t i, j;
    if (!m || strncmp(m->version, "8.1.4", sizeof(m->version)) ||
        m->uniform_count != material_count || !m->program.data || !m->program.size ||
        m->program.size > CR_STOCK_MAX_FILE_BYTES || m->program.size > INT_MAX) {
        return 0;
    }
    for (i = 0; i < material_count; ++i) {
        size_t matches = 0;
        for (j = 0; j < m->uniform_count; ++j) {
            if (!strncmp(names[i], m->uniforms[j], CR_STOCK_MATERIAL_NAME_BYTES)) {
                ++matches;
            }
        }
        if (matches != 1) {
            return 0;
        }
    }
    return 1;
}
static int uniform_types(GLuint program, const char *const *names, const GLenum *expected,
                         int uniform_count) {
    GLint count = 0;
    unsigned seen = 0;
    int i, j;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    if (glGetError() != GL_NO_ERROR || count != uniform_count) {
        cp_log_printf("stock-program: unhandled active uniform count %d\n", (int)count);
        return 0;
    }
    for (i = 0; i < count; ++i) {
        char name[CR_STOCK_MATERIAL_NAME_BYTES] = {0};
        GLsizei length = 0;
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(program, (GLuint)i, sizeof(name) - 1, &length, &size, &type, name);
        if (glGetError() != GL_NO_ERROR || length <= 0 || length >= (GLsizei)sizeof(name)) {
            return 0;
        }
        for (j = 0; j < uniform_count; ++j) {
            if (!strcmp(name, names[j])) {
                break;
            }
        }
        if (j == uniform_count || size != 1 || type != expected[j] || (seen & (1u << j))) {
            cp_log_printf("stock-program: unhandled uniform %s (type=0x%x size=%d)\n", name,
                          (unsigned)type, (int)size);
            return 0;
        }
        seen |= 1u << j;
    }
    return seen == (1u << uniform_count) - 1;
}
int cr_stock_program_init(cr_stock_program_t *pass, const cr_stock_material_t *m,
                          cr_stock_program_binary_fn load_binary, const char *const *names,
                          const GLenum *types, int uniform_count, size_t material_count) {
    GLint count = 0, formats[STOCK_MAX_BINARY_FORMATS], linked = 0;
    int i, supported = 0;
    GLenum query_error;
    memset(pass, 0, sizeof(*pass));
    if (!load_binary || uniform_count <= 0 || uniform_count > CR_STOCK_MATERIAL_MAX_UNIFORMS ||
        !names || !types || material_count >= (size_t)uniform_count ||
        !contract(m, names, material_count)) {
        cp_log_puts("stock-program: invalid material contract or missing binary loader\n");
        return 0;
    }
    if (glGetError() != GL_NO_ERROR) {
        cp_log_puts("stock-program: prior GL error before material creation\n");
        return 0;
    }
    glGetIntegerv(STOCK_GL_NUM_PROGRAM_BINARY_FORMATS, &count);
    query_error = glGetError();
    if (query_error != GL_NO_ERROR || count <= 0 || count > STOCK_MAX_BINARY_FORMATS) {
        cp_log_printf("stock-program: no usable program binary formats (count=%d error=0x%x)\n",
                      (int)count, (unsigned)query_error);
        return 0;
    }
    glGetIntegerv(STOCK_GL_PROGRAM_BINARY_FORMATS, formats);
    if (glGetError() != GL_NO_ERROR) {
        cp_log_puts("stock-program: program binary format query failed\n");
        return 0;
    }
    for (i = 0; i < count; ++i) {
        if ((uint32_t)formats[i] == m->binary_format) {
            supported = 1;
        }
    }
    if (!supported) {
        cp_log_printf("stock-program: driver does not advertise format 0x%x\n",
                      (unsigned)m->binary_format);
        return 0;
    }
    pass->program = glCreateProgram();
    if (!pass->program || glGetError() != GL_NO_ERROR) {
        goto fail;
    }
    load_binary(pass->program, (GLenum)m->binary_format, m->program.data, (GLint)m->program.size);
    glGetProgramiv(pass->program, GL_LINK_STATUS, &linked);
    if (glGetError() != GL_NO_ERROR || !linked) {
        char detail[512] = {0};
        glGetProgramInfoLog(pass->program, sizeof(detail) - 1, NULL, detail);
        cp_log_printf("stock-program: original program binary was rejected: %s\n", detail);
        goto fail;
    }
    if (!uniform_types(pass->program, names, types, uniform_count)) {
        goto fail;
    }
    for (i = 0; i < uniform_count; ++i) {
        pass->locations[i] = glGetUniformLocation(pass->program, names[i]);
        if (pass->locations[i] < 0 || glGetError() != GL_NO_ERROR) {
            cp_log_printf("stock-program: missing uniform %s\n", names[i]);
            goto fail;
        }
    }
    pass->position = glGetAttribLocation(pass->program, "a_position");
    pass->normal = glGetAttribLocation(pass->program, "a_normal");
    if (pass->position < 0 || pass->normal < 0 || pass->position == pass->normal ||
        glGetError() != GL_NO_ERROR) {
        cp_log_puts("stock-program: missing or invalid position/normal attributes\n");
        goto fail;
    }
    return 1;
fail:
    cr_stock_program_dispose(pass);
    return 0;
}
void cr_stock_program_dispose(cr_stock_program_t *pass) {
    if (pass->program) {
        glDeleteProgram(pass->program);
    }
    memset(pass, 0, sizeof(*pass));
}
