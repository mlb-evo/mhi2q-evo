#include "carplay_rgd.h"
#include "rgd_state.h"
#include "../navigation/guidance.h"
#include "../../common/carplay_bus_protocol.h"
#include "../../common/async_log.h"
#include <string.h>
#include <time.h>
#include <stdlib.h>

enum { GUIDANCE_HEARTBEAT_MS = 1000 };
enum { SCENE_PUBLISHED, SCENE_OVER_CAPACITY, SCENE_ENCODE_REFUSED };
struct carplay_rgd {
    struct rgd_state state;
    cp_guidance_t *guidance;
    carplay_rgd_publish_fn publish;
    void *context;
    size_t base_n, encoded_n;
    unsigned scene_refused;
    uint64_t published_at;
    unsigned char encoded[CP_SCENE_MAX_BYTES], previous[CP_SCENE_MAX_BYTES];
    char base[RGD_TEXT_CAPACITY_BYTES], output[CPHB_MAX_PAYLOAD_BYTES];
};
static uint64_t monotonic_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t)
               ? 0
               : (uint64_t)t.tv_sec * 1000u + (unsigned)t.tv_nsec / 1000000u;
}
static void publish_guidance(struct carplay_rgd *r, uint64_t now, int force) {
    /* The manager scene is optional evidence. It must never suppress the
     * ordinary RGI snapshot: an unusable scene is published as withdrawn. */
    static const cp_scene_decision_t withdrawn;
    static const char prefix[] = CP_SCENE_TEXT_KEY ":s:";
    const cp_scene_decision_t *decision = cp_guidance_update(r->guidance, &r->state, now);
    size_t n = decision ? cp_scene_encode(decision, r->encoded, sizeof(r->encoded)) : 0;
    unsigned refused = SCENE_PUBLISHED;
    if (n && r->base_n + sizeof(prefix) - 1 + n * 2 + 1 > sizeof(r->output)) {
        refused = SCENE_OVER_CAPACITY;
        n = 0;
    } else if (decision && !n) {
        refused = SCENE_ENCODE_REFUSED;
    }
    if (refused != r->scene_refused) {
        cp_log_puts(
            refused == SCENE_OVER_CAPACITY ? "guidance: scene exceeds transport capacity; withdrawn"
            : refused == SCENE_ENCODE_REFUSED ? "guidance: scene encoding refused; withdrawn"
                                              : "guidance: scene publication restored");
        r->scene_refused = refused;
    }
    if (!n) {
        decision = &withdrawn;
        n = cp_scene_encode(decision, r->encoded, sizeof(r->encoded));
    }
    if (!r->base_n || !n ||
        (!force && n == r->encoded_n && !memcmp(r->encoded, r->previous, n) &&
         (!decision->active ||
          (now >= r->published_at && now - r->published_at < GUIDANCE_HEARTBEAT_MS)))) {
        return;
    }
    memcpy(r->output, r->base, r->base_n);
    size_t at = r->base_n;
    memcpy(r->output + at, prefix, sizeof(prefix) - 1);
    at += sizeof(prefix) - 1;
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        r->output[at++] = hex[r->encoded[i] >> 4];
        r->output[at++] = hex[r->encoded[i] & 15];
    }
    r->output[at++] = '\n';
    r->publish(r->context, r->output, at);
    memcpy(r->previous, r->encoded, n);
    r->encoded_n = n;
    r->published_at = now;
}
static void publish_snapshot(void *context, const char *text, size_t n) {
    struct carplay_rgd *r = context;
    if (n > sizeof(r->base)) {
        return;
    }
    memcpy(r->base, text, n);
    r->base_n = n;
    publish_guidance(r, monotonic_ms(), 1);
}
struct carplay_rgd *carplay_rgd_start(carplay_rgd_publish_fn publish, void *context) {
    if (!publish) {
        return NULL;
    }
    struct carplay_rgd *r = calloc(1, sizeof(*r));
    if (!r) {
        return NULL;
    }
    r->publish = publish;
    r->context = context;
    r->guidance = cp_guidance_create();
    if (!r->guidance) {
        free(r);
        return NULL;
    }
    rgd_state_init(&r->state, publish_snapshot, r);
    rgd_state_clear(&r->state, "init");
    return r;
}
void carplay_rgd_stop(struct carplay_rgd *r) {
    if (r) {
        cp_guidance_destroy(r->guidance);
    }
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
    publish_guidance(r, now, 0);
}
