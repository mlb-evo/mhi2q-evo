#ifndef CP_CARPLAY_NAV_H
#define CP_CARPLAY_NAV_H
#include <stdint.h>
#define CP_NAV_KEY_DISTANCE_AT "nav_distance_at"
#define CP_NAV_KEY_FIX_VALID "nav_fix_valid"
#define CP_NAV_KEY_FIX_EPOCH "nav_fix_epoch"
#define CP_NAV_KEY_FIX_AT "nav_fix_at"
#define CP_NAV_KEY_LAT_E7 "nav_lat_e7"
#define CP_NAV_KEY_LON_E7 "nav_lon_e7"
#define CP_NAV_KEY_COURSE_MDEG "nav_course_mdeg"
#define CP_NAV_KEY_SPEED_MM_S "nav_speed_mm_s"
/* Owned semantic fix. CLOCK_MONOTONIC acquisition times are never refreshed by
 * forwarding/replay. source_epoch belongs to the location provider, not phone. */
struct cp_nav_fix {
    uint64_t source_epoch, observed_ms;
    int32_t latitude_e7, longitude_e7;
    uint32_t course_mdeg, speed_mm_s;
    unsigned valid;
};
enum {
    CP_NAV_COORD_SCALE = 10000000,
    CP_NAV_COURSE_SCALE = 1000,
    CP_NAV_SPEED_SCALE = 1000,
    CP_NAV_FRESH_MS = 2000
};
#endif
