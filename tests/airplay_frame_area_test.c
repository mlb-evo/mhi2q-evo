#include "../src/carplay_video_service/view_area.h"
#include "../src/carplay_video_decoder/frame_area.h"
#include <assert.h>
#include <stdio.h>
static void word(uint8_t *p, unsigned n) {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(n >> (i * 8));
}
int main(void) {
    uint8_t h[128] = {0};
    word(h + 16, 0x44b40000);
    word(h + 20, 0x43e40000);
    word(h + 40, 0x44160000);
    word(h + 56, 0x44160000);
    word(h + 44, 0x43e30000);
    word(h + 60, 0x43e30000);
    assert(vs_view_area_width(h) == 600);
    word(h + 40, 0x44b40000);
    assert(!vs_view_area_width(h));
    word(h + 56, 0x44b40000);
    assert(vs_view_area_width(h) == 1440);
    h[32] = 1;
    assert(!vs_view_area_width(h));
    h[32] = 0;
    word(h + 40, 0x7fc00000);
    word(h + 56, 0x7fc00000);
    assert(!vs_view_area_width(h)); /* NaN/unknown geometry never scales. */
    VPFrameAreas s = {0};
    vp_area_submit(&s, 100, 600);
    vp_area_submit(&s, 200, 1440);
    assert(vp_area_output(&s, 200) == 1440); /* Reordering. */
    assert(vp_area_output(&s, 100) == 600);  /* Old picture keeps old geometry. */
    assert(!vp_area_output(&s, 100));        /* Consumed/dropped picture. */
    vp_area_submit(&s, 300, 600);
    for (unsigned i = 0; i < VP_AREA_SLOTS; ++i)
        vp_area_submit(&s, 400 + i, 1440);
    assert(!vp_area_output(&s, 300)); /* Expired association fails closed. */
    assert(vp_area_output(&s, 655) == 1440);
    puts("Frame geometry: wire validation, reordering, consumption and bounded expiry passed");
}
