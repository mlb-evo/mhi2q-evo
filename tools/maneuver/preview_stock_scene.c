/* Actual local macOS GL attempt: original binary shaders only.
 * stdin uses the existing selected-route adapter schema: count entrance exit,
 * then class lanes point_count and XYZ samples per road. */
#include "research/stock_scene.h"
#include "../../src/common/async_log.h"
#include <OpenGL/OpenGL.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
enum { PREVIEW_WIDTH = 328, PREVIEW_HEIGHT = 181, PREVIEW_CHANNELS = 4 };
static cr_stock_scene_frame_t frame;
static cr_stock_kdk_road_t roads[CR_STOCK_KDK_MAX_ROADS];
static int save(const char *path, int width, int height, const unsigned char *rgba) {
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CFDataRef data = CFDataCreate(NULL, rgba, (CFIndex)width * height * PREVIEW_CHANNELS);
    CGDataProviderRef provider = data ? CGDataProviderCreateWithCFData(data) : NULL;
    CGImageRef image =
        space && provider
            ? CGImageCreate(width, height, 8, 32, width * PREVIEW_CHANNELS, space,
                            kCGImageAlphaLast, provider, NULL, false, kCGRenderingIntentDefault)
            : NULL;
    CFURLRef url =
        CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false);
    CGImageDestinationRef dest =
        image && url ? CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL) : NULL;
    int ok = 0;
    if (dest) {
        CGImageDestinationAddImage(dest, image, NULL);
        ok = CGImageDestinationFinalize(dest);
        CFRelease(dest);
    }
    if (url) {
        CFRelease(url);
    }
    if (image) {
        CGImageRelease(image);
    }
    if (provider) {
        CGDataProviderRelease(provider);
    }
    if (data) {
        CFRelease(data);
    }
    if (space) {
        CGColorSpaceRelease(space);
    }
    return ok;
}

int main(int argc, char **argv) {
    CGLPixelFormatAttribute attrs[] = {kCGLPFAAllowOfflineRenderers, (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj pixel_format = NULL;
    CGLContextObj context = NULL;
    GLint count = 0;
    cr_stock_kdk_t *doc = NULL;
    cr_stock_scene_t *scene = NULL;
    cr_stock_program_binary_fn loader;
    unsigned road_count, entrance, exit;
    size_t i, j;
    const float up[] = {0, 0, 1};
    GLuint fbo = 0, texture = 0, depth = 0;
    unsigned char *pixels = NULL, *flipped = NULL;
    int ok = 0;
    if (cp_log_start(STDERR_FILENO, "stock-scene-preview") != 0) {
        return 1;
    }
    if (argc != 3 || !cr_stock_kdk_load(argv[1], &doc) ||
        scanf("%u%u%u", &road_count, &entrance, &exit) != 3 ||
        road_count > CR_STOCK_KDK_MAX_ROADS) {
        goto done;
    }
    for (i = 0; i < road_count; ++i) {
        unsigned n;
        if (scanf("%u%u%u", &roads[i].road_class, &roads[i].lane_count, &n) != 3 ||
            n > CR_STOCK_KDK_MAX_POINTS) {
            goto done;
        }
        roads[i].axis.count = n;
        for (j = 0; j < n; ++j) {
            cr_stock_kdk_point_t *p = &roads[i].axis.points[j];
            if (scanf("%f%f%f", &p->x, &p->y, &p->z) != 3) {
                goto done;
            }
        }
    }
    if (!cr_stock_scene_prepare(doc, roads, road_count, entrance, exit, up, PREVIEW_WIDTH,
                                PREVIEW_HEIGHT, &frame)) {
        cp_log_puts("stock-scene-preview: rejected scene inputs\n");
        goto done;
    }
    cp_log_printf("stock-scene-preview: CPU frame ready, %lu road triangles, %lu arrow indices\n",
                  (unsigned long)frame.road.count, (unsigned long)frame.arrow.index_count);
    if (CGLChoosePixelFormat(attrs, &pixel_format, &count) != kCGLNoError ||
        CGLCreateContext(pixel_format, NULL, &context) != kCGLNoError ||
        CGLSetCurrentContext(context) != kCGLNoError) {
        goto done;
    }
    cp_log_printf("stock-scene-preview: GL %s, renderer %s\n", glGetString(GL_VERSION),
                  glGetString(GL_RENDERER));
    loader = (cr_stock_program_binary_fn)dlsym(RTLD_DEFAULT, "glProgramBinary");
    if (!loader) {
        loader = (cr_stock_program_binary_fn)dlsym(RTLD_DEFAULT, "glProgramBinaryOES");
    }
    if (!loader) {
        cp_log_puts(
            "stock-scene-preview: driver has no program-binary entry point; no image written\n");
        goto done;
    }
    scene = cr_stock_scene_create(argv[1], loader);
    if (!scene) {
        goto done;
    }
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, PREVIEW_WIDTH, PREVIEW_HEIGHT, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, PREVIEW_WIDTH, PREVIEW_HEIGHT);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    if (glGetError() != GL_NO_ERROR ||
        glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        goto done;
    }
    /* Diagnostic canvas: opaque black. This is not a recovered stock background. */
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearDepth(1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (!cr_stock_scene_draw(scene, &frame)) {
        goto done;
    }
    pixels = malloc(PREVIEW_WIDTH * PREVIEW_HEIGHT * PREVIEW_CHANNELS);
    flipped = malloc(PREVIEW_WIDTH * PREVIEW_HEIGHT * PREVIEW_CHANNELS);
    if (!pixels || !flipped) {
        goto done;
    }
    glReadPixels(0, 0, PREVIEW_WIDTH, PREVIEW_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (glGetError() != GL_NO_ERROR) {
        goto done;
    }
    for (i = 0; i < PREVIEW_HEIGHT; ++i) {
        memcpy(flipped + i * PREVIEW_WIDTH * PREVIEW_CHANNELS,
               pixels + (PREVIEW_HEIGHT - 1 - i) * PREVIEW_WIDTH * PREVIEW_CHANNELS,
               PREVIEW_WIDTH * PREVIEW_CHANNELS);
    }
    ok = save(argv[2], PREVIEW_WIDTH, PREVIEW_HEIGHT, flipped);
done:
    free(pixels);
    free(flipped);
    cr_stock_scene_destroy(scene);
    if (depth) {
        glDeleteRenderbuffers(1, &depth);
    }
    if (texture) {
        glDeleteTextures(1, &texture);
    }
    if (fbo) {
        glDeleteFramebuffers(1, &fbo);
    }
    if (context) {
        CGLSetCurrentContext(NULL);
        CGLDestroyContext(context);
    }
    if (pixel_format) {
        CGLDestroyPixelFormat(pixel_format);
    }
    cr_stock_kdk_free(doc);
    cp_log_stop();
    return ok ? 0 : 1;
}
