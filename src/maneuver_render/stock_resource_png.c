#include "stock_resources.h"
/* Same bounded, non-TLS stb configuration as the existing artwork worker. */
#define STBI_MAX_DIMENSIONS 4096
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_TGA
#define STBI_NO_BMP
#include "../../third_party/stb/stb_image.h"
#include <string.h>
#include <limits.h>

void cr_stock_image_free(cr_stock_image_t *image) {
    if (image) {
        stbi_image_free(image->rgba);
        memset(image, 0, sizeof(*image));
    }
}
int cr_stock_image_png(const void *bytes, size_t size, cr_stock_image_t *out) {
    static const unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    int channels;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!bytes || size < sizeof(signature) || size > INT_MAX ||
        memcmp(bytes, signature, sizeof(signature)) ||
        !stbi_info_from_memory(bytes, (int)size, &out->width, &out->height, &channels) ||
        out->width <= 0 || out->height <= 0 || out->width > CR_STOCK_MAX_IMAGE_SIDE ||
        out->height > CR_STOCK_MAX_IMAGE_SIDE) {
        goto fail;
    }
    out->rgba = stbi_load_from_memory(bytes, (int)size, &out->width, &out->height, &channels, 4);
    if (!out->rgba) {
        goto fail;
    }
    out->bytes = (size_t)out->width * (size_t)out->height * 4;
    return 1;
fail:
    cr_stock_image_free(out);
    return 0;
}
int cr_stock_resource_png(const char *root, const char *name, cr_stock_image_t *out) {
    cr_stock_blob_t blob;
    int ok;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!cr_stock_resource_read(root, name, &blob)) {
        return 0;
    }
    ok = cr_stock_image_png(blob.data, blob.size, out);
    cr_stock_blob_free(&blob);
    return ok;
}
