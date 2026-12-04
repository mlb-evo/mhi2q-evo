/* macOS preview of the earlier custom proportion experiment. */
#include "../../tests/fixtures/kdk_arrow_paths.h"
#include "../../src/common/async_log.h"
#include "mesh_preview.h"
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <stdio.h>
#include <unistd.h>
static route_mesh_t mesh;
static const char *names[] = {"straight", "right-90", "left-90", "right-135", "uturn"};

int main(int argc, char **argv) {
    if (cp_log_start(STDERR_FILENO, "kdk-preview") != 0) {
        return 1;
    }
    CGLPixelFormatAttribute attributes[] = {kCGLPFAAllowOfflineRenderers,
                                            (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj format = NULL;
    CGLContextObj context = NULL;
    GLint count = 0;
    int ok = argc == 2 && CGLChoosePixelFormat(attributes, &format, &count) == kCGLNoError;
    if (ok) {
        ok = CGLCreateContext(format, NULL, &context) == kCGLNoError;
    }
    if (format) {
        CGLDestroyPixelFormat(format);
    }
    if (ok) {
        ok = CGLSetCurrentContext(context) == kCGLNoError;
    }
    if (ok) {
        cp_log_printf("OpenGL %s\n", glGetString(GL_VERSION));
    }
    int fixture;
    for (fixture = 0; ok && fixture < 5; ++fixture) {
        route_path_t path;
        fixture_path(&path, fixture);
        ok = cr_kdk_arrow_build(&path, &mesh);
        int panel;
        for (panel = 0; ok && panel < 2; ++panel) {
            int width = panel ? 210 : 328, height = panel ? 153 : 181;
            char filename[4096];
            int length = snprintf(filename, sizeof(filename), "%s/%s-%dx%d.png", argv[1],
                                  names[fixture], width, height);
            ok = length > 0 && length < (int)sizeof(filename) &&
                 cr_mesh_preview(&mesh, &path, filename, width, height);
            if (ok) {
                cp_log_printf("Saved %s\n", filename);
            }
        }
    }
    CGLSetCurrentContext(NULL);
    if (context) {
        CGLDestroyContext(context);
    }
    if (!ok) {
        cp_log_puts(
            "Preview failed; supply an existing output directory and check OpenGL/geometry\n");
    }
    cp_log_stop();
    return ok ? 0 : 1;
}
