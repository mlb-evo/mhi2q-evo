#ifndef CR_MAP_DIAGNOSTICS_H
#define CR_MAP_DIAGNOSTICS_H
#include "nav_snapshot.h"
#include "map_match.h"
#include <math.h>

/* Observability only: these labels never authorize or reject a map result. */
enum { CR_MAP_DIAGNOSTIC_INTERVAL_MS = 5000 };
typedef struct {
    uint64_t at;
    unsigned status, reported;
} cr_map_diagnostic_t;
static inline int cr_map_diagnostic_changed(cr_map_diagnostic_t *d, unsigned status, uint64_t now) {
    if (d->reported &&
        (d->status == status || (now >= d->at && now - d->at < CR_MAP_DIAGNOSTIC_INTERVAL_MS))) {
        return 0;
    }
    d->reported = 1;
    d->status = status;
    d->at = now;
    return 1;
}
static inline const char *cr_map_diagnostic_time(uint64_t at, uint64_t now) {
    if (!at) {
        return "missing";
    }
    if (at > now) {
        return "future";
    }
    return now - at > CP_NAV_FRESH_MS ? "stale" : "fresh";
}
static inline const char *cr_map_diagnostic_exit(const cr_nav_snapshot_t *s) {
    if (!(s->flags & CR_NAV_HAS_EXIT)) {
        return "missing";
    }
    return !isfinite(s->maneuver.exit_angle) || fabs(s->maneuver.exit_angle) > 180 ? "unknown"
                                                                                   : "present";
}
static inline const char *cr_map_diagnostic_sides(const cr_nav_snapshot_t *s) {
    if (!(s->flags & CR_NAV_HAS_SIDES)) {
        return "missing";
    }
    if (!s->maneuver.junction_angle_count) {
        return "empty";
    }
    if (s->maneuver.junction_angle_count < 0 ||
        s->maneuver.junction_angle_count > MAX_JUNCTION_ANGLES) {
        return "invalid";
    }
    for (int i = 0; i < s->maneuver.junction_angle_count; ++i) {
        if (!isfinite(s->maneuver.junction_angles[i]) ||
            fabs(s->maneuver.junction_angles[i]) > 180) {
            return "unknown";
        }
    }
    return "present";
}
/* Lossless categorical signature; values and owner identities are excluded. */
static inline unsigned cr_map_diagnostic_time_status(uint64_t at, uint64_t now) {
    return !at ? 0u : at > now ? 1u : now - at > CP_NAV_FRESH_MS ? 2u : 3u;
}
static inline unsigned cr_map_diagnostic_status(const cr_nav_decoder_t *d, uint64_t now) {
    const cr_nav_snapshot_t *s = &d->current;
    unsigned status = !s->route_generation || !s->maneuver_generation ||
                      s->route_generation != d->owner_route ||
                      s->maneuver_generation != d->owner_maneuver;
    status |= (unsigned)!(s->flags & CR_NAV_ACTIVE) << 1;
    status |= (unsigned)(!s->fix.valid || !s->fix.source_epoch) << 2;
    status |= cr_map_diagnostic_time_status(s->fix.observed_ms, now) << 3;
    status |= cr_map_diagnostic_time_status(s->distance_ms, now) << 5;
    status |= (unsigned)!(s->flags & CR_NAV_HAS_EXIT) << 7;
    status |= (unsigned)(!isfinite(s->maneuver.exit_angle) || fabs(s->maneuver.exit_angle) > 180)
              << 8;
    status |= (unsigned)!(s->flags & CR_NAV_HAS_SIDES) << 9;
    /* String labels are fixed categories. Encode sides exactly, without a hash. */
    const char *side = cr_map_diagnostic_sides(s);
    unsigned sides = !strcmp(side, "missing")   ? 0u
                     : !strcmp(side, "empty")   ? 1u
                     : !strcmp(side, "invalid") ? 2u
                     : !strcmp(side, "unknown") ? 3u
                                                : 4u;
    status |= sides << 10;
    status |= (unsigned)(s->distance_m < 0) << 13;
    status |= (unsigned)(s->distance_m > CR_MAP_MAX_LOOKAHEAD_M) << 14;
    status |= (unsigned)(s->maneuver.icon != ICON_TURN && s->maneuver.icon != ICON_APPROACH) << 15;
    unsigned count =
        s->maneuver.junction_angle_count < 0 ? 0u : (unsigned)s->maneuver.junction_angle_count + 1u;
    status |= count << 16;
    return status;
}
#endif
