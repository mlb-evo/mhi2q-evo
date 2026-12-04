#include "geometry.h"
#include "../common/carplay_geometry.h"
#include "../common/carplay_video_config.h"

void probe_geometry_profile(probe_geometry *geometry, int mode) {
    const probe_geometry full = {{0, 0, 1440, CP_VIEW_H},
                                 {CP_FULL_SAFE_X, CP_FULL_SAFE_Y, CP_FULL_SAFE_W, CP_FULL_SAFE_H},
                                 1,
                                 1};
    const probe_geometry narrow = {
        {0, 0, 1440, CP_VIEW_H},
        {CP_SMALL_SAFE_X, CP_SMALL_SAFE_Y, CP_SMALL_SAFE_W, CP_SMALL_SAFE_H},
        1,
        1};
    const probe_geometry classic = {
        {0, 0, 1440, CP_VIEW_H},
        {CP_CLASSIC_SAFE_X, CP_CLASSIC_SAFE_Y, CP_CLASSIC_SAFE_W, CP_CLASSIC_SAFE_H},
        1,
        1};
    *geometry = mode == 2 ? classic : mode == 1 ? narrow : full;
    /* Mirror wire rounding and the decoder resolve, including 1.25x height. */
    geometry->safe.x = (CP_WIRE_PIXEL(geometry->safe.x) * 1440 + CP_VIDEO_W / 2) / CP_VIDEO_W;
    geometry->safe.y = (CP_WIRE_PIXEL(geometry->safe.y) * 455 + CP_VIDEO_H / 2) / CP_VIDEO_H;
    geometry->safe.w = (CP_WIRE_PIXEL(geometry->safe.w) * 1440 + CP_VIDEO_W / 2) / CP_VIDEO_W;
    geometry->safe.h = (CP_WIRE_PIXEL(geometry->safe.h) * 455 + CP_VIDEO_H / 2) / CP_VIDEO_H;
}
