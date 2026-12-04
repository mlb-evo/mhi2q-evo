#ifndef CR_STOCK_RESOURCES_H
#define CR_STOCK_RESOURCES_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resource budgets, not protocol constants or selectable deployment modes. */
enum {
    CR_STOCK_MAX_FILE_BYTES = 16 * 1024 * 1024,
    CR_STOCK_MAX_IMAGE_SIDE = 4096,
    CR_STOCK_KDK_MAX_ENTRIES = 128,
    CR_STOCK_KDK_MAX_VALUES = 32,
    CR_STOCK_KDK_NAME_BYTES = 80,
    CR_STOCK_TEXTURE_NAME_BYTES = 128
};
typedef struct {
    unsigned char *data;
    size_t size;
} cr_stock_blob_t;
typedef struct {
    unsigned char *rgba;
    int width, height;
    size_t bytes;
} cr_stock_image_t;
typedef enum {
    CR_STOCK_SIZE,
    CR_STOCK_FLOAT,
    CR_STOCK_NUMBER,
    CR_STOCK_BOOL,
    CR_STOCK_COLOR,
    CR_STOCK_SIZE_ARRAY,
    CR_STOCK_FLOAT_ARRAY,
    CR_STOCK_VAR_FLOAT_ARRAY,
    CR_STOCK_COLOR_ARRAY,
    CR_STOCK_POSITION,
    CR_STOCK_POINTS_2D,
    CR_STOCK_TEXTURE,
    CR_STOCK_VISIBILITY
} cr_stock_kdk_type_t;
typedef struct {
    char name[CR_STOCK_KDK_NAME_BYTES];
    cr_stock_kdk_type_t type;
    size_t count;
    char texture[CR_STOCK_TEXTURE_NAME_BYTES];
    float numbers[CR_STOCK_KDK_MAX_VALUES];
    uint32_t colors[CR_STOCK_KDK_MAX_VALUES]; /* Original 0xRRGGBB, no recoloring. */
} cr_stock_kdk_entry_t;
typedef struct {
    size_t count;
    cr_stock_kdk_entry_t entries[CR_STOCK_KDK_MAX_ENTRIES];
} cr_stock_kdk_t;

/* Prepared resource root, from prepare_stock_kdk_resources.py. Names use
 * case-insensitive ASCII and either separator, matching the observed CFF names.
 * Calls are read-only, independent of GL; load before painting. Free outputs
 * before reusing them. Failure clears output, with no built-in style fallback. */
int cr_stock_resource_read(const char *root, const char *name, cr_stock_blob_t *out);
void cr_stock_blob_free(cr_stock_blob_t *blob);
/* Non-TLS stb: decode PNGs on one preload thread before painting. */
int cr_stock_image_png(const void *bytes, size_t size, cr_stock_image_t *out);
int cr_stock_resource_png(const char *root, const char *name, cr_stock_image_t *out);
void cr_stock_image_free(cr_stock_image_t *image);
/* The reviewed flat ExitViewConfig XML vocabulary only: no DTD, includes,
 * nested settings or external entities. All active entries are retained. */
int cr_stock_kdk_parse(const void *xml, size_t bytes, cr_stock_kdk_t **out);
int cr_stock_kdk_load(const char *root, cr_stock_kdk_t **out);
const cr_stock_kdk_entry_t *cr_stock_kdk_find(const cr_stock_kdk_t *doc, const char *name);
void cr_stock_kdk_free(cr_stock_kdk_t *doc);

#ifdef __cplusplus
}
#endif
#endif
