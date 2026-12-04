#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/carplay_video_service/view_area.h"
#include "../src/carplay_video_decoder/layout.h"
static void put_float(uint8_t *h, unsigned offset, unsigned value) {
    unsigned word = vs_view_area_float_word(value);
    for (unsigned i = 0; i < 4; ++i)
        h[offset + i] = (uint8_t)(word >> (i * 8));
}
int main(void) {
#if CARPLAY_SS_PERCENT == 125
    assert(CP_VIDEO_W == 1800 && CP_VIDEO_H == 570 && CP_CODED_H == 570);
    assert(CP_WIRE_PIXEL(454) == 568 && CP_WIRE_PIXEL(600) == 750);
    assert(CP_WIRE_PIXEL(85) == 106 && CP_WIRE_PIXEL(115) == 144);
#endif
    uint8_t h[128] = {0};
    put_float(h, 16, CP_VIDEO_W);
    put_float(h, 20, CP_CODED_H);
    put_float(h, 44, CP_WIRE_PIXEL(454));
    put_float(h, 60, CP_WIRE_PIXEL(454));
    put_float(h, 40, CP_VIDEO_W);
    put_float(h, 56, CP_VIDEO_W);
    assert(vs_view_area_width(h) == 1440);
    put_float(h, 40, CP_WIRE_PIXEL(600));
    put_float(h, 56, CP_WIRE_PIXEL(600));
    assert(vs_view_area_width(h) == 600);
    put_float(h, 56, CP_VIDEO_W);
    assert(!vs_view_area_width(h));
    put_float(h, 56, CP_WIRE_PIXEL(600));
    put_float(h, 16, CARPLAY_SS_PERCENT == 100 ? 2880 : 1440);
    assert(!vs_view_area_width(h));
    assert(vp_plane_bytes(1536, 480) == 737280);
    assert(vp_layout_bytes(1536, 480) == 1130496);
    unsigned stride = (CP_VIDEO_W + 127u) & ~127u, slice = (CP_CODED_H + 31u) & ~31u;
    unsigned bytes = vp_layout_bytes(stride, slice);
    assert(vp_layout_valid(CP_VIDEO_W, CP_CODED_H, stride, slice, bytes + 48));
    assert(!vp_layout_valid(CP_VIDEO_W, CP_CODED_H, stride, slice, bytes - 1));
    assert(!vp_layout_valid(CP_VIDEO_W, CP_CODED_H, stride - 1, slice, bytes));
    assert(!vp_layout_valid(CP_VIDEO_W, CP_CODED_H, stride, 4096, bytes));
    assert(!vp_layout_valid(CP_VIDEO_W, CP_CODED_H, -1, slice, bytes));
    assert(!vp_layout_valid(CP_VIDEO_W, CP_CODED_H + 2, stride, slice, bytes));
    printf("SSAA %sx: wire geometry, logical metadata and bounded tiled storage passed\n",
           CP_SS_LABEL);
    return 0;
}
