#ifndef CR_NAV_CONTEXT_H
#define CR_NAV_CONTEXT_H
#include "nav_snapshot.h"
#include "scene_decision.h"
/* Scene-slot ownership is independent of the latest transport command. Copies
 * move with current/next/pending, never by looking at the newest decoder tag. */
typedef struct {
    uint64_t route_generation, maneuver_generation;
    cr_nav_snapshot_t evidence;
    cr_stock_road_style_t style;
    unsigned valid;
    cp_guidance_view_t view;
    /* General ExitView identifier of the scene decision; "" without one. */
    char exit_identifier[CP_EXIT_IDENTIFIER_CAPACITY];
    cp_guidance_diagram_t diagram;
    cr_lane_guidance_t lanes;
    /* Static geometry belongs to this maneuver, independently of fix freshness.
     * Copies move with the animation slot; only a successfully built scene latches. */
    cr_stock_psf_scene_t confirmed_map;
    maneuver_state_t confirmed_maneuver, confirmed_phone;
    unsigned confirmed_flags;
} cr_nav_context_t;
/* Apply the semantic owner's phone schematic as the fallback accompanying native axes. The original
 * maneuver remains the transport/animation identity. */
static inline maneuver_state_t cr_nav_context_maneuver(const cr_nav_context_t *c,
                                                       const maneuver_state_t *raw) {
    maneuver_state_t result = *raw;
    if (c && c->diagram.valid) {
        result.exit_angle = (float)c->diagram.exit_angle;
        result.junction_angle_count = (int)c->diagram.count;
        for (unsigned i = 0; i < c->diagram.count; ++i) {
            result.junction_angles[i] = (float)c->diagram.sides[i];
        }
        result.bap_geometry = 1; /* retain the supplied exact-degree geometry */
    }
    return result;
}
static inline int cr_nav_same_geometry(const maneuver_state_t *a, const maneuver_state_t *b) {
    return a->icon == b->icon && a->exit_angle == b->exit_angle && a->junction_angle_count >= 0 &&
           a->junction_angle_count <= MAX_JUNCTION_ANGLES &&
           a->junction_angle_count == b->junction_angle_count &&
           !memcmp(a->junction_angles, b->junction_angles,
                   (size_t)a->junction_angle_count * sizeof(float));
}
static inline const cr_stock_psf_scene_t *cr_nav_context_map(const cr_nav_context_t *c,
                                                             const maneuver_state_t *m) {
    return c->confirmed_map.key && c->route_generation == c->confirmed_map.route_generation &&
                   c->maneuver_generation == c->confirmed_map.maneuver_generation &&
                   cr_nav_same_geometry(&c->confirmed_maneuver, m) &&
                   c->confirmed_maneuver.direction == m->direction &&
                   c->confirmed_maneuver.driving_side == m->driving_side &&
                   c->confirmed_maneuver.bap_geometry == m->bap_geometry
               ? &c->confirmed_map
               : NULL;
}
/* A position failure is not a change to an already confirmed junction. */
static inline const char *cr_nav_context_revoke_map(cr_nav_context_t *c,
                                                    const cr_nav_snapshot_t *s) {
    const char *reason = NULL;
    if (!c->confirmed_map.key) {
        return NULL;
    }
    if (!(s->flags & CR_NAV_ACTIVE)) {
        reason = "route-inactive";
    } else if (c->route_generation != s->route_generation) {
        reason = "route-changed";
    } else if (c->maneuver_generation == s->maneuver_generation &&
               (!cr_nav_same_geometry(&c->confirmed_phone, &s->maneuver) ||
                c->confirmed_flags != s->flags)) {
        reason = "phone-geometry-changed";
    }
    if (reason) {
        memset(&c->confirmed_map, 0, sizeof(c->confirmed_map));
    }
    return reason;
}
static inline int cr_nav_context_confirm_map(cr_nav_context_t *c, const maneuver_state_t *m,
                                             const cr_stock_psf_scene_t *map) {
    if (!map || !map->key || !c->valid || c->confirmed_map.key ||
        map->route_generation != c->route_generation ||
        map->maneuver_generation != c->maneuver_generation) {
        return 0;
    }
    c->confirmed_map = *map;
    c->confirmed_maneuver = *m;
    c->confirmed_phone = c->evidence.maneuver;
    c->confirmed_flags = c->evidence.flags;
    return 1;
}
static inline void cr_nav_context_forget(cr_nav_context_t *c) {
    memset(&c->evidence, 0, sizeof(c->evidence));
    c->valid = 0;
}
static inline void cr_nav_context_assign(cr_nav_context_t *c, uint64_t route, uint64_t maneuver) {
    memset(c, 0, sizeof(*c));
    c->route_generation = route;
    c->maneuver_generation = maneuver;
}
/* Current-road style needs an owned fresh fix, independently of phone distance. */
static inline int cr_nav_position_fresh(const cr_nav_snapshot_t *s, uint64_t now) {
    return s && s->route_generation && s->maneuver_generation && (s->flags & CR_NAV_ACTIVE) &&
           s->fix.valid && s->fix.source_epoch && s->fix.observed_ms && now >= s->fix.observed_ms &&
           now - s->fix.observed_ms <= CP_NAV_FRESH_MS;
}
static inline int cr_nav_evidence_fresh(const cr_nav_snapshot_t *s, uint64_t now) {
    return s->route_generation && s->maneuver_generation && (s->flags & CR_NAV_ACTIVE) &&
           s->fix.valid && s->fix.source_epoch && s->distance_ms && s->distance_m >= 0 &&
           now >= s->distance_ms && now >= s->fix.observed_ms &&
           now - s->distance_ms <= CP_NAV_FRESH_MS && now - s->fix.observed_ms <= CP_NAV_FRESH_MS;
}
static inline void cr_nav_context_observe(cr_nav_context_t *c, const cr_nav_snapshot_t *s,
                                          uint64_t now) {
    (void)cr_nav_context_revoke_map(c, s);
    if (!(s->flags & CR_NAV_ACTIVE) || !s->fix.valid || !s->fix.source_epoch ||
        (c->valid && c->evidence.fix.source_epoch != s->fix.source_epoch) ||
        c->route_generation != s->route_generation) {
        cr_nav_context_forget(c);
    }
    if (!c->route_generation || !c->maneuver_generation ||
        c->route_generation != s->route_generation ||
        c->maneuver_generation != s->maneuver_generation) {
        return;
    }
    cr_nav_context_forget(c);
    if (cr_nav_position_fresh(s, now)) {
        c->evidence = *s;
        c->valid = 1;
    }
}
static inline const cr_nav_snapshot_t *cr_nav_context_position(cr_nav_context_t *c, uint64_t now) {
    if (!c->valid || !cr_nav_position_fresh(&c->evidence, now) ||
        c->evidence.route_generation != c->route_generation ||
        c->evidence.maneuver_generation != c->maneuver_generation) {
        cr_nav_context_forget(c);
        return NULL;
    }
    return &c->evidence;
}
static inline const cr_nav_snapshot_t *cr_nav_context_current(cr_nav_context_t *c, uint64_t now) {
    const cr_nav_snapshot_t *s = cr_nav_context_position(c, now);
    return s && cr_nav_evidence_fresh(s, now) ? s : NULL;
}
#endif
