#ifndef CR_STOCK_BITMAP_H
#define CR_STOCK_BITMAP_H

#include <stddef.h>
#include "gl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pixel compositor for original GuidanceView artwork. All calls run on the GL
 * thread. No maneuver selection, resizing, recoloring or 3D camera is applied.
 * This is a separate pass: begin owns GL state until end. The next renderer
 * pass must bind its program, buffers, attributes and blend/depth state. */
typedef struct {
    GLuint texture;
    int width, height;
} cr_stock_bitmap_t;
typedef struct cr_stock_bitmap_pass cr_stock_bitmap_pass_t;

cr_stock_bitmap_pass_t *cr_stock_bitmap_create(void);
void cr_stock_bitmap_destroy(cr_stock_bitmap_pass_t *pass);
/* Upload decoded top-to-bottom, straight-alpha RGBA8 pixels before painting.
 * Decode/file ownership stays outside the GL pass. The caller can free pixels
 * after upload. Failure zeroes output; free any previous bitmap before reuse. */
int cr_stock_bitmap_upload(const unsigned char *pixels, int width, int height, size_t bytes,
                           cr_stock_bitmap_t *out);
void cr_stock_bitmap_free(cr_stock_bitmap_t *bitmap);
int cr_stock_bitmap_begin(cr_stock_bitmap_pass_t *pass, int width, int height);
/* Native pixel size, top-left origin; clipping is in the same canvas pixels.
 * The caller supplies positions from the stock XML, not maneuver coordinates. */
int cr_stock_bitmap_draw(cr_stock_bitmap_pass_t *pass, const cr_stock_bitmap_t *bitmap, int x,
                         int y, int clip_x, int clip_y, int clip_width, int clip_height);
void cr_stock_bitmap_end(cr_stock_bitmap_pass_t *pass);

#ifdef __cplusplus
}
#endif
#endif
