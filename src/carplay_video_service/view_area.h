#ifndef VS_VIEW_AREA_H
#define VS_VIEW_AREA_H
#include <stdint.h>
#include <string.h>
#include "../common/carplay_video_config.h"
/* Only configured zero-origin layouts are accepted. Metadata stays logical. */
static unsigned vs_view_area_float_word(unsigned n) {
    float f = (float)n;
    uint32_t word;
    memcpy(&word, &f, sizeof(word));
    return word;
}
static unsigned vs_view_area_read_word(const uint8_t *p) {
    return (unsigned)p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24;
}
static unsigned vs_view_area_width(const uint8_t *h) {
    if (vs_view_area_read_word(h + 16) != vs_view_area_float_word(CP_VIDEO_W) ||
        vs_view_area_read_word(h + 20) != vs_view_area_float_word(CP_CODED_H) ||
        vs_view_area_read_word(h + 32) || vs_view_area_read_word(h + 36) ||
        vs_view_area_read_word(h + 48) || vs_view_area_read_word(h + 52) ||
        vs_view_area_read_word(h + 44) != vs_view_area_float_word(CP_WIRE_PIXEL(454)) ||
        vs_view_area_read_word(h + 60) != vs_view_area_float_word(CP_WIRE_PIXEL(454)) ||
        vs_view_area_read_word(h + 40) != vs_view_area_read_word(h + 56))
        return 0;
    unsigned w = vs_view_area_read_word(h + 40);
    return w == vs_view_area_float_word(CP_WIRE_PIXEL(600)) ? 600
           : w == vs_view_area_float_word(CP_VIDEO_W)       ? 1440
                                                            : 0;
}
#endif
