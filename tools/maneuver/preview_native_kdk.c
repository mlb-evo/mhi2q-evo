/* Inspect native-emulator OBJ meshes; no re-extrusion or normal regeneration. */
#include "mesh_preview.h"
#include "../../src/common/async_log.h"
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

enum { MAX_OBJ_VERTICES = 4096, MAX_LINE = 256, PATH_BYTES = 4096 };
static const float preview_scale = 0.01f;
static const char *fixtures[] = {"straight", "right90", "left90", "right135",
                                 "uturn",    "height8", "bevel2"};
static float positions[MAX_OBJ_VERTICES][3], normals[MAX_OBJ_VERTICES][3];
static route_mesh_t mesh;

static int load(const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) {
        return 0;
    }
    char line[MAX_LINE];
    int position_count = 0, normal_count = 0, ok = 1;
    memset(&mesh, 0, sizeof(mesh));
    while (ok && fgets(line, sizeof(line), file)) {
        if (line[0] == '#' || line[0] == '\n') {
            continue;
        }
        float v[3];
        if (sscanf(line, "v %f %f %f", v, v + 1, v + 2) == 3) {
            if (position_count >= MAX_OBJ_VERTICES) {
                ok = 0;
                break;
            }
            memcpy(positions[position_count++], v, sizeof(v));
        } else if (sscanf(line, "vn %f %f %f", v, v + 1, v + 2) == 3) {
            if (normal_count >= MAX_OBJ_VERTICES) {
                ok = 0;
                break;
            }
            memcpy(normals[normal_count++], v, sizeof(v));
        } else {
            int p[3], n[3], i;
            if (sscanf(line, "f %d//%d %d//%d %d//%d", p, n, p + 1, n + 1, p + 2, n + 2) != 6 ||
                mesh.vert_count + 3 > RMESH_MAX_VERTS) {
                ok = 0;
                break;
            }
            for (i = 0; i < 3; ++i) {
                if (p[i] <= 0 || p[i] > position_count || n[i] <= 0 || n[i] > normal_count) {
                    ok = 0;
                    break;
                }
                const float *a = positions[p[i] - 1], *b = normals[n[i] - 1];
                float *out = mesh.verts + 6 * mesh.vert_count++;
                /* Native X/Y/Z-up -> renderer X/height/depth; uniform scale only. */
                out[0] = a[0] * preview_scale;
                out[1] = a[2] * preview_scale;
                out[2] = a[1] * preview_scale;
                out[3] = b[0];
                out[4] = b[2];
                out[5] = b[1];
                int j;
                for (j = 0; j < 6; ++j) {
                    if (!isfinite(out[j])) {
                        ok = 0;
                    }
                }
            }
        }
    }
    ok = ok && !ferror(file) && mesh.vert_count > 0;
    fclose(file);
    mesh.valid = ok;
    return ok;
}

int main(int argc, char **argv) {
    if (cp_log_start(STDERR_FILENO, "native-kdk-preview") != 0) {
        return 1;
    }
    CGLPixelFormatAttribute attributes[] = {kCGLPFAAllowOfflineRenderers,
                                            (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj format = NULL;
    CGLContextObj context = NULL;
    GLint count = 0;
    int ok = argc == 3 && CGLChoosePixelFormat(attributes, &format, &count) == kCGLNoError;
    if (ok) {
        ok = CGLCreateContext(format, NULL, &context) == kCGLNoError;
    }
    if (format) {
        CGLDestroyPixelFormat(format);
    }
    if (ok) {
        ok = CGLSetCurrentContext(context) == kCGLNoError;
    }
    size_t i;
    for (i = 0; ok && i < sizeof(fixtures) / sizeof(fixtures[0]); ++i) {
        char input[PATH_BYTES], output[PATH_BYTES];
        int used = snprintf(input, sizeof(input), "%s/%s.obj", argv[1], fixtures[i]);
        ok = used > 0 && used < (int)sizeof(input) && load(input);
        int panel;
        for (panel = 0; ok && panel < 2; ++panel) {
            int w = panel ? 210 : 328, h = panel ? 153 : 181;
            used = snprintf(output, sizeof(output), "%s/%s-%dx%d.png", argv[2], fixtures[i], w, h);
            ok = used > 0 && used < (int)sizeof(output) &&
                 cr_mesh_preview(&mesh, NULL, output, w, h);
            if (ok) {
                cp_log_printf("Saved %s (%d source triangle vertices)\n", output, mesh.vert_count);
            }
        }
    }
    CGLSetCurrentContext(NULL);
    if (context) {
        CGLDestroyContext(context);
    }
    if (!ok) {
        cp_log_puts(
            "native-kdk-preview: failed (expected OBJ input and existing output directories)\n");
    }
    cp_log_stop();
    return ok ? 0 : 1;
}
