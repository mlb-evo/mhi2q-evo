#include "carplay_rgd.h"
#include "rgd_state.h"
#include <stdlib.h>

struct carplay_rgd {
    struct rgd_state state;
};
struct carplay_rgd *carplay_rgd_start(carplay_rgd_publish_fn publish, void *context) {
    if (!publish) {
        return NULL;
    }
    struct carplay_rgd *r = calloc(1, sizeof(*r));
    if (!r) {
        return NULL;
    }
    rgd_state_init(&r->state, publish, context);
    rgd_state_clear(&r->state, "init");
    return r;
}
void carplay_rgd_stop(struct carplay_rgd *r) {
    free(r);
}
void carplay_rgd_begin(struct carplay_rgd *r) {
    if (r) {
        rgd_state_clear(&r->state, "session_start");
    }
}
void carplay_rgd_reset(struct carplay_rgd *r, const char *reason) {
    if (r) {
        rgd_state_clear(&r->state, reason);
    }
}
void carplay_rgd_receive(struct carplay_rgd *r, unsigned id, const unsigned char *m, size_t n,
                         uint64_t now) {
    if (r) {
        (void)rgd_state_receive(&r->state, id, m, n, now);
    }
}
void carplay_rgd_tick(struct carplay_rgd *r, uint64_t now, const struct cp_nav_fix *fix) {
    if (!r) {
        return;
    }
    rgd_state_position(&r->state, fix, now);
    rgd_state_tick(&r->state, now);
}
