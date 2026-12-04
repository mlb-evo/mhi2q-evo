/* Machine-readable host probe for the renderer resource API. stdout is data. */
#include "../../src/maneuver_render/stock_resources.h"
#include <stdio.h>
#include <string.h>

static void json_string(const char *s) {
    putchar('"');
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            putchar('\\');
        }
        if (c < 32) {
            printf("\\u%04x", c);
        } else {
            putchar(c);
        }
    }
    putchar('"');
}
static int save(const char *path, const void *data, size_t bytes) {
    FILE *file = fopen(path, "wb");
    int ok;
    if (!file) {
        return 0;
    }
    ok = fwrite(data, 1, bytes, file) == bytes;
    return fclose(file) == 0 && ok;
}
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_blob_t blob;
    cr_stock_image_t image;
    size_t i, j;
    if (argc != 5 || !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    if (!cr_stock_resource_read(argv[1], argv[2], &blob)) {
        cr_stock_kdk_free(doc);
        return 1;
    }
    if (!save(argv[3], blob.data, blob.size)) {
        cr_stock_blob_free(&blob);
        cr_stock_kdk_free(doc);
        return 1;
    }
    cr_stock_blob_free(&blob);
    printf("{\"settings\":[");
    for (i = 0; i < doc->count; ++i) {
        const cr_stock_kdk_entry_t *e = doc->entries + i;
        if (i) {
            putchar(',');
        }
        printf("{\"name\":");
        json_string(e->name);
        printf(",\"type\":%d,\"values\":[", (int)e->type);
        for (j = 0; j < e->count; ++j) {
            if (j) {
                putchar(',');
            }
            if (e->type == CR_STOCK_COLOR || e->type == CR_STOCK_COLOR_ARRAY) {
                printf("%lu", (unsigned long)e->colors[j]);
            } else {
                printf("%.9g", (double)e->numbers[j]);
            }
        }
        printf("]}");
    }
    cr_stock_kdk_free(doc);
    printf("],\"image\":");
    if (cr_stock_resource_png(argv[1], argv[2], &image)) {
        int ok = save(argv[4], image.rgba, image.bytes);
        printf("{\"width\":%d,\"height\":%d,\"bytes\":%lu}", image.width, image.height,
               (unsigned long)image.bytes);
        cr_stock_image_free(&image);
        if (!ok) {
            return 1;
        }
    } else {
        printf("null");
    }
    printf("}\n");
    return 0;
}
