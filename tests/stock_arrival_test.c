#include "../src/maneuver_render/stock_original.h"
#include <assert.h>
#include <stdint.h>
int main(void) {
    const int directions[] = {0, -1, 1};
    const size_t lengths[] = {12504, 19782, 17524};
    const unsigned char *previous = NULL;
    for (unsigned side = 0; side < 3; ++side) {
        const cr_stock_arrival_resource_t *r = cr_stock_original_arrival(directions[side]);
        cr_stock_image_t image;
        size_t opaque = 0, transparent = 0;
        assert(r->xml && r->xml_bytes > 1000 && r->png && r->bytes == lengths[side]);
        assert(r->png != previous);
        previous = r->png;
        assert(r->x == 59 && r->y == 27 && r->width == 210 && r->height == 153);
        assert(r->clip_x == 59 && r->clip_y == 27 && r->clip_width == 210 && r->clip_height == 153);
        assert(cr_stock_image_png(r->png, r->bytes, &image));
        assert(image.width == 210 && image.height == 153 && image.bytes == 210 * 153 * 4);
        for (size_t i = 3; i < image.bytes; i += 4) {
            opaque += image.rgba[i] == 255;
            transparent += image.rgba[i] == 0;
        }
        assert(opaque && transparent);
        cr_stock_image_free(&image);
        assert(!cr_stock_image_png(r->png, SIZE_MAX, &image) && !image.rgba);
        assert(!cr_stock_image_png(NULL, r->bytes, &image));
        assert(!cr_stock_image_png(r->png, r->bytes, NULL));
    }
    assert(cr_stock_original_arrival(-128) == cr_stock_original_arrival(-1));
    assert(cr_stock_original_arrival(127) == cr_stock_original_arrival(1));
    cr_stock_original_shutdown();
    return 0;
}
