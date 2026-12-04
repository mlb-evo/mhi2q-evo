/* Shared macOS diagnostic mesh viewer. Camera/lighting are preview choices. */
#include "mesh_preview.h"
#include "../../src/maneuver_render/kdk_arrow.h"
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
enum { PREVIEW_SUPERSAMPLE = 4 };

static int write_png(const char *path, int width, int height) {
    int raster_width = width * PREVIEW_SUPERSAMPLE, raster_height = height * PREVIEW_SUPERSAMPLE;
    size_t stride = (size_t)raster_width * 4, size = stride * raster_height;
    unsigned char *pixels = malloc(size), *flipped = malloc(size);
    if (!pixels || !flipped) {
        free(pixels);
        free(flipped);
        return 0;
    }
    glReadPixels(0, 0, raster_width, raster_height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    int y;
    for (y = 0; y < raster_height; ++y) {
        memcpy(flipped + y * stride, pixels + (raster_height - y - 1) * stride, stride);
    }
    CFDataRef data = CFDataCreate(NULL, flipped, (CFIndex)size);
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CGColorSpaceRef color = CGColorSpaceCreateDeviceRGB();
    CGImageRef large =
        CGImageCreate(raster_width, raster_height, 8, 32, stride, color, kCGImageAlphaLast,
                      provider, NULL, false, kCGRenderingIntentDefault);
    CGContextRef bitmap = CGBitmapContextCreate(NULL, width, height, 8, width * 4, color,
                                                kCGImageAlphaPremultipliedLast);
    CGImageRef image = NULL;
    if (large && bitmap) {
        CGContextSetInterpolationQuality(bitmap, kCGInterpolationHigh);
        CGContextDrawImage(bitmap, CGRectMake(0, 0, width, height), large);
        image = CGBitmapContextCreateImage(bitmap);
    }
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
    if (large) {
        CGImageRelease(large);
    }
    if (bitmap) {
        CGContextRelease(bitmap);
    }
    CGColorSpaceRelease(color);
    CGDataProviderRelease(provider);
    CFRelease(data);
    free(pixels);
    free(flipped);
    return ok;
}

static void road(const route_path_t *p, float width, float height, float shade) {
    glColor3f(shade, shade, shade);
    glNormal3f(0, 1, 0);
    glBegin(GL_QUAD_STRIP);
    int i;
    for (i = 0; i <= p->pt_count; ++i) {
        int j = i < p->pt_count ? i : i - 1;
        int before = j ? j - 1 : 0, after = j + 1 < p->pt_count ? j + 1 : j;
        float dx = p->px[after] - p->px[before], dz = p->py[after] - p->py[before];
        float length = hypotf(dx, dz);
        dx /= length;
        dz /= length;
        float extension = i == p->pt_count ? CR_KDK_HEAD_LENGTH + 0.18f : i == 0 ? -0.15f : 0;
        float x = p->px[j] + dx * extension, z = p->py[j] + dz * extension;
        glVertex3f(x - dz * width / 2, height, -(z + dx * width / 2));
        glVertex3f(x + dz * width / 2, height, -(z - dx * width / 2));
    }
    glEnd();
}

int cr_mesh_preview(const route_mesh_t *mesh, const route_path_t *p, const char *path, int width,
                    int height) {
    const float radians = 0.609144f; /* 34.9025 degrees from the native eye vector. */
    float sine = sinf(radians), cosine = cosf(radians);
    float minx = 1e9f, maxx = -1e9f, minz = 1e9f, maxz = -1e9f;
    int i;
    for (i = 0; i < mesh->vert_count; ++i) {
        const float *v = mesh->verts + 6 * i;
        minx = fminf(minx, v[0]);
        maxx = fmaxf(maxx, v[0]);
        minz = fminf(minz, v[2]);
        maxz = fmaxf(maxz, v[2]);
    }
    float cx = (minx + maxx) / 2, cz = (minz + maxz) / 2;
    /* Vertical FOV and fit policy are ours; the stock FOV axis is unproven. */
    float tangent = tanf((width == 328 ? 27.0f : 22.0f) * 0.00872664626f);
    float aspect = (float)width / height, distance = 1;
    for (i = 0; i < mesh->vert_count; ++i) {
        const float *v = mesh->verts + 6 * i;
        float camera_y = cosine * v[1] + sine * (v[2] - cz);
        float near_delta = sine * v[1] - cosine * (v[2] - cz);
        distance = fmaxf(distance, near_delta + fabsf(v[0] - cx) / (tangent * aspect * 0.79f));
        distance = fmaxf(distance, near_delta + fabsf(camera_y) / (tangent * 0.79f));
    }
    GLuint fbo = 0, texture = 0, depth = 0;
    glGenFramebuffersEXT(1, &fbo);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fbo);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width * PREVIEW_SUPERSAMPLE,
                 height * PREVIEW_SUPERSAMPLE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, texture,
                              0);
    glGenRenderbuffersEXT(1, &depth);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, depth);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH_COMPONENT24, width * PREVIEW_SUPERSAMPLE,
                             height * PREVIEW_SUPERSAMPLE);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT,
                                 depth);
    int ok = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT;
    if (ok) {
        glViewport(0, 0, width * PREVIEW_SUPERSAMPLE, height * PREVIEW_SUPERSAMPLE);
        glClearColor(0.055f, 0.067f, 0.075f, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glFrustum(-tangent * aspect * 0.1, tangent * aspect * 0.1, -tangent * 0.1, tangent * 0.1,
                  0.1, 30);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glTranslatef(0, 0, -distance);
        glRotatef(radians * 57.2957795f, 1, 0, 0);
        glTranslatef(-cx, 0, cz);
        glDisable(GL_LIGHTING);
        if (p) {
            road(p, 0.304f, -0.003f, 120.0f / 255);
            road(p, 0.26f, 0, 80.0f / 255);
        }
        GLfloat ambient[] = {0.48f, 0.48f, 0.48f, 1}, diffuse[] = {0.68f, 0.68f, 0.68f, 1};
        GLfloat light[] = {-0.4f, 0.85f, 0.35f, 0}, black[] = {0, 0, 0, 1};
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, black);
        glLightfv(GL_LIGHT0, GL_AMBIENT, ambient);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, diffuse);
        glLightfv(GL_LIGHT0, GL_POSITION, light);
        glEnable(GL_LIGHTING);
        glEnable(GL_LIGHT0);
        glEnable(GL_COLOR_MATERIAL);
        glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
        glColor3f(82.0f / 255, 138.0f / 255, 222.0f / 255);
        glBegin(GL_TRIANGLES);
        for (i = 0; i < mesh->vert_count; ++i) {
            const float *v = mesh->verts + 6 * i;
            glNormal3f(v[3], v[4], -v[5]);
            glVertex3f(v[0], v[1], -v[2]);
        }
        glEnd();
        glFinish();
        ok = glGetError() == GL_NO_ERROR && write_png(path, width, height);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glDeleteRenderbuffersEXT(1, &depth);
    glDeleteTextures(1, &texture);
    glDeleteFramebuffersEXT(1, &fbo);
    return ok;
}
