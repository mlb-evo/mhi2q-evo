#ifndef VP_LAYOUT_H
#define VP_LAYOUT_H
#include "../common/carplay_video_config.h"
/* QCOM 64x32 tiled NV12: 128-byte stride, 32-row tiles, 8KiB planes.
 * Do not guess allocation size: compare Screen capacity against OMX's request. */
static unsigned vp_plane_bytes(unsigned stride, unsigned rows) {
    return (stride * rows + 8191u) & ~8191u;
}
static unsigned vp_layout_bytes(unsigned stride, unsigned slice) {
    return vp_plane_bytes(stride, slice) + vp_plane_bytes(stride, ((slice + 1u) / 2u + 31u) & ~31u);
}
static int vp_layout_valid(unsigned width, unsigned height, int stride, unsigned slice,
                           unsigned bytes) {
    return width == CP_VIDEO_W && height == CP_CODED_H && stride >= CP_VIDEO_W && stride <= 4096 &&
           !(stride % 128) && slice >= CP_CODED_H && slice <= 1024 && !(slice % 32) &&
           bytes >= vp_layout_bytes((unsigned)stride, slice) && bytes <= 8u * 1024u * 1024u;
}
#endif
