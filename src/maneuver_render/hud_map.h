#ifndef CR_HUD_MAP_H
#define CR_HUD_MAP_H
#include "stock_psf_scene.h"
#include "nav_context.h"
#include <math.h>
static inline void cr_hud_u32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(value >> (24 - 8 * i));
    }
}
static inline void cr_hud_u64(uint8_t *p, uint64_t value) {
    cr_hud_u32(p, (uint32_t)(value >> 32));
    cr_hud_u32(p + 4, (uint32_t)value);
}
static inline void cr_hud_u16(uint8_t *p, unsigned value) {
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}
static inline int cr_hud_axis_angle(const cr_stock_kdk_path_t *path, int *half_degrees) {
    if (path->count < 2 || path->count > CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    double x = path->points[1].x - path->points[0].x, y = path->points[1].y - path->points[0].y;
    if (!isfinite(x) || !isfinite(y) || hypot(x, y) <= 0) {
        return 0;
    }
    double a = atan2(x, y) * (180 * CR_HUD_MAP_ANGLE_SCALE) / 3.14159265358979323846;
    *half_degrees = (int)(a < 0 ? ceil(a - .5) : floor(a + .5));
    return 1;
}
/* Latest transport owner, never the frozen outgoing animation slot. A lease
 * is remaining native acquisition freshness, not a refreshed receipt timestamp. */
static inline void cr_hud_map_packet(const cr_nav_decoder_t *decoder,
                                     const cr_stock_psf_scene_t *map, uint64_t now, cr_cmd_t *out) {
    memset(out, 0, sizeof(*out));
    out->cmd = EVT_HUD_MAP;
    out->flags = CR_HUD_MAP_WITHDRAWN;
    if (!decoder) {
        return;
    }
    cr_hud_u32(out->payload + CR_HUD_MAP_TOKEN, decoder->token);
    if (!decoder->ready) {
        return;
    }
    const cr_nav_snapshot_t *s = &decoder->current;
    cr_hud_u64(out->payload + CR_HUD_MAP_ROUTE, s->route_generation);
    cr_hud_u64(out->payload + CR_HUD_MAP_MANEUVER, s->maneuver_generation);
    if (!decoder->token || s->route_generation != decoder->owner_route ||
        s->maneuver_generation != decoder->owner_maneuver || !cr_nav_evidence_fresh(s, now) ||
        !(s->flags & CR_NAV_HAS_EXIT) || !map || !map->key ||
        map->route_generation != s->route_generation ||
        map->maneuver_generation != s->maneuver_generation ||
        map->icon != (unsigned)s->maneuver.icon ||
        (map->icon != ICON_TURN && map->icon != ICON_APPROACH) ||
        map->count < CR_HUD_MAP_MIN_SIDES + CR_HUD_MAP_ROUTE_ENDS ||
        map->count > CR_PSF_SCENE_ROADS ||
        map->count > CR_HUD_MAP_MAX_SIDES + CR_HUD_MAP_ROUTE_ENDS || map->entrance >= map->count ||
        map->exit >= map->count || map->entrance == map->exit) {
        return;
    }
    int exit, angles[CR_HUD_MAP_MAX_SIDES];
    unsigned sides = 0;
    if (!cr_hud_axis_angle(&map->roads[map->exit].axis, &exit)) {
        return;
    }
    for (size_t i = 0; i < map->count; ++i) {
        if (i != map->entrance && i != map->exit) {
            if (!cr_hud_axis_angle(&map->roads[i].axis, angles + sides)) {
                return;
            }
            ++sides;
        }
    }
    if (sides < (unsigned)s->maneuver.junction_angle_count) {
        return;
    }
    uint64_t oldest = s->fix.observed_ms < s->distance_ms ? s->fix.observed_ms : s->distance_ms;
    if (map->evidence_ms && map->evidence_ms < oldest) {
        oldest = map->evidence_ms;
    }
    uint64_t age = now - oldest;
    if (age >= CP_NAV_FRESH_MS) {
        return;
    }
    cr_hud_u16(out->payload + CR_HUD_MAP_EXIT, (unsigned)exit);
    for (unsigned i = 0; i < sides; ++i) {
        cr_hud_u16(out->payload + CR_HUD_MAP_SIDES + i * CR_HUD_MAP_ANGLE_BYTES,
                   (unsigned)angles[i]);
    }
    cr_hud_u16(out->payload + CR_HUD_MAP_LEASE_MS, (unsigned)(CP_NAV_FRESH_MS - age));
    out->payload[CR_HUD_MAP_COUNT] = (uint8_t)sides;
    out->flags = CR_HUD_MAP_VALID;
}
#endif
