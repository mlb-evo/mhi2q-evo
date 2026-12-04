#ifndef CR_NAV_CONTEXT_H
#define CR_NAV_CONTEXT_H
#include "nav_snapshot.h"
/* Scene-slot ownership is independent of the latest transport command. Copies
 * move with current/next/pending, never by looking at the newest decoder tag. */
typedef struct {
    uint64_t route_generation, maneuver_generation;
    cr_nav_snapshot_t evidence;
    unsigned valid;
} cr_nav_context_t;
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
/* Frozen outgoing evidence may be used only for animation with a fresh next
 * owner on the same route/location source. Reserve the complete XML duration. */
static inline int cr_nav_pair_fresh(const cr_nav_snapshot_t *a, const cr_nav_snapshot_t *b,
                                    uint64_t now, uint32_t duration) {
    return a && b && now <= UINT64_MAX - duration && a->route_generation == b->route_generation &&
           a->fix.source_epoch == b->fix.source_epoch &&
           a->maneuver_generation != b->maneuver_generation && cr_nav_evidence_fresh(a, now) &&
           cr_nav_evidence_fresh(b, now) && cr_nav_evidence_fresh(a, now + duration) &&
           cr_nav_evidence_fresh(b, now + duration);
}
#endif
