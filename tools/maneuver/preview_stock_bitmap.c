/* Runs the renderer's GLES2 bitmap pass in a local macOS CGL context. */
#include "../../src/maneuver_render/stock_bitmap.h"
#include "../../src/common/async_log.h"
#define STB_IMAGE_IMPLEMENTATION
#include "../../third_party/stb/stb_image.h"
#include <OpenGL/OpenGL.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    ARG_OUTPUT = 1,
    ARG_WIDTH = 2,
    ARG_HEIGHT = 3,
    ARG_LAYER = 4,
    LAYER_ARGS = 7,
    MAX_LAYERS = 3,
    CHANNELS = 4,
    MAX_SIDE = 4096,
    CHANNEL_MAX = 255,
    BLEND_ROUNDING = CHANNEL_MAX / 2
};

static int number(const char *s, int *out) {
    char *end = NULL;
    errno = 0;
    long value = strtol(s, &end, 10);
    if (errno || end == s || *end || value < -MAX_SIDE || value > MAX_SIDE) {
        return 0;
    }
    *out = (int)value;
    return 1;
}

static int save(const char *path, int width, int height, const unsigned char *rgba) {
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CFDataRef data = CFDataCreate(NULL, rgba, (CFIndex)width * height * CHANNELS);
    CGDataProviderRef provider = data ? CGDataProviderCreateWithCFData(data) : NULL;
    CGImageRef image = space && provider ? CGImageCreate(width, height, 8, 32, width * CHANNELS,
                                                         space, kCGImageAlphaLast, provider, NULL,
                                                         false, kCGRenderingIntentDefault)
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

/* Independent CPU source-over reference, including XML component clipping.
 * Output is opaque black-backed; transparent PNG source RGB stays unmodified. */
static int reference(unsigned char *canvas, int width, const char *png, const int *v) {
    int w, h, channels, x, y, c;
    unsigned char *source = stbi_load(png, &w, &h, &channels, CHANNELS);
    if (!source) {
        return 0;
    }
    for (y = v[3]; y < v[3] + v[5]; ++y) {
        for (x = v[2]; x < v[2] + v[4]; ++x) {
            int sx = x - v[0], sy = y - v[1];
            if (sx < 0 || sy < 0 || sx >= w || sy >= h) {
                continue;
            }
            const unsigned char *s = source + (sy * w + sx) * CHANNELS;
            unsigned char *d = canvas + (y * width + x) * CHANNELS;
            for (c = 0; c < 3; ++c) {
                d[c] =
                    (unsigned char)((s[c] * s[3] + d[c] * (CHANNEL_MAX - s[3]) + BLEND_ROUNDING) /
                                    CHANNEL_MAX);
            }
        }
    }
    stbi_image_free(source);
    return 1;
}

int main(int argc, char **argv) {
    if (cp_log_start(STDERR_FILENO, "stock-preview") != 0) {
        return 1;
    }
    int width = 0, height = 0,
        ok = argc >= ARG_LAYER + LAYER_ARGS && (argc - ARG_LAYER) % LAYER_ARGS == 0 &&
             (argc - ARG_LAYER) / LAYER_ARGS <= MAX_LAYERS;
    if (ok) {
        ok = number(argv[ARG_WIDTH], &width) && number(argv[ARG_HEIGHT], &height) && width > 0 &&
             height > 0;
    }
    CGLPixelFormatAttribute attrs[] = {kCGLPFAAllowOfflineRenderers, (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj format = NULL;
    CGLContextObj context = NULL;
    GLint count = 0;
    if (ok) {
        ok = CGLChoosePixelFormat(attrs, &format, &count) == kCGLNoError;
    }
    if (ok) {
        ok = CGLCreateContext(format, NULL, &context) == kCGLNoError;
    }
    if (format) {
        CGLDestroyPixelFormat(format);
    }
    if (ok) {
        ok = CGLSetCurrentContext(context) == kCGLNoError;
    }
    GLuint fbo = 0, texture = 0;
    cr_stock_bitmap_pass_t *pass = NULL;
    unsigned char *expected = NULL, *readback = NULL, *pixels = NULL;
    size_t size = (size_t)width * height * CHANNELS;
    if (ok) {
        expected = calloc(1, size);
        readback = malloc(size);
        pixels = malloc(size);
        ok = expected && readback && pixels;
    }
    if (ok) {
        size_t i;
        for (i = 3; i < size; i += CHANNELS) {
            expected[i] = CHANNEL_MAX;
        }
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        pass = cr_stock_bitmap_create();
        ok = ok && pass != NULL;
    }
    int layer;
    for (layer = ARG_LAYER; ok && layer < argc; layer += LAYER_ARGS) {
        int v[6], j;
        for (j = 0; j < 6 && ok; ++j) {
            ok = number(argv[layer + 1 + j], v + j);
        }
        cr_stock_bitmap_t bitmap = {0};
        if (ok) {
            int w = 0, h = 0, channels = 0;
            unsigned char *decoded = stbi_load(argv[layer], &w, &h, &channels, CHANNELS);
            ok =
                decoded && cr_stock_bitmap_upload(decoded, w, h, (size_t)w * h * CHANNELS, &bitmap);
            stbi_image_free(decoded);
        }
        if (ok) {
            ok = cr_stock_bitmap_begin(pass, width, height);
        }
        if (ok) {
            ok = cr_stock_bitmap_draw(pass, &bitmap, v[0], v[1], v[2], v[3], v[4], v[5]);
        }
        cr_stock_bitmap_end(pass);
        if (ok) {
            ok = reference(expected, width, argv[layer], v);
        }
        cr_stock_bitmap_free(&bitmap);
    }
    if (ok) {
        glFinish();
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, readback);
        int y;
        for (y = 0; y < height; ++y) {
            memcpy(pixels + (size_t)y * width * CHANNELS,
                   readback + (size_t)(height - y - 1) * width * CHANNELS,
                   (size_t)width * CHANNELS);
        }
        size_t i;
        int max_error = 0;
        for (i = 0; i < size; ++i) {
            int error = abs((int)pixels[i] - expected[i]);
            if (error > max_error) {
                max_error = error;
            }
        }
        ok = glGetError() == GL_NO_ERROR && max_error <= 1;
        cp_log_printf("stock-preview: %dx%d CPU/GL maximum channel error=%d\n", width, height,
                      max_error);
        if (ok) {
            ok = save(argv[ARG_OUTPUT], width, height, pixels);
        }
    }
    if (context) {
        cr_stock_bitmap_destroy(pass);
        if (fbo) {
            glDeleteFramebuffers(1, &fbo);
        }
        if (texture) {
            glDeleteTextures(1, &texture);
        }
        CGLSetCurrentContext(NULL);
        CGLDestroyContext(context);
    }
    free(expected);
    free(readback);
    free(pixels);
    if (!ok) {
        cp_log_puts("stock-preview: failed\n");
    }
    cp_log_stop();
    return ok ? 0 : 1;
}
