#include "carplay_rgd.h"
#include "rgd_state.h"
#include "../navigation/guidance.h"
#include "../../common/carplay_bus_protocol.h"
#include "../../common/async_log.h"
#include <string.h>
#include <time.h>
#include <stdlib.h>

/* Liveness policy: an unchanged live scene is confirmed by a 4-byte signal at
 * this interval. Java GuidanceScene.LIVE_MS (3000) tolerates two lost signals. */
enum { GUIDANCE_HEARTBEAT_MS = 1000 };
enum { SCENE_FRAME_BYTES = CPHB_GUIDANCE_SCENE_OFFSET + CP_SCENE_MAX_BYTES };
/* C99 compile-time check: a complete scene always fits one CPHB frame. */
typedef char guidance_scene_fits_cphb[SCENE_FRAME_BYTES <= CPHB_MAX_PAYLOAD_BYTES ? 1 : -1];
struct carplay_rgd {
    struct rgd_state state;
    cp_guidance_t *guidance;
    carplay_rgd_publish_fn publish;
    void *context;
    size_t encoded_n;
    uint32_t sequence;
    unsigned published, scene_refused;
    uint64_t alive_at;
    /* Transport clock of the latest receive/tick; snapshots published from
     * inside rgd_state use it so scene timing never mixes clocks. */
    uint64_t now;
    unsigned have_now;
    unsigned char frame[SCENE_FRAME_BYTES], previous[CP_SCENE_MAX_BYTES];
};
static uint64_t monotonic_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t)
               ? 0
               : (uint64_t)t.tv_sec * 1000u + (unsigned)t.tv_nsec / 1000000u;
}
static void put_sequence(unsigned char *p, uint32_t v) {
    p[CPHB_GUIDANCE_SEQUENCE_OFFSET] = (unsigned char)(v >> 24);
    p[CPHB_GUIDANCE_SEQUENCE_OFFSET + 1] = (unsigned char)(v >> 16);
    p[CPHB_GUIDANCE_SEQUENCE_OFFSET + 2] = (unsigned char)(v >> 8);
    p[CPHB_GUIDANCE_SEQUENCE_OFFSET + 3] = (unsigned char)v;
}
/* The binary scene is published only when its bytes change. An unchanged
 * active scene is kept alive by a sequence signal instead of a resend. */
static void publish_guidance(struct carplay_rgd *r, uint64_t now) {
    /* The manager scene is optional evidence: an unusable scene is published
     * as withdrawn and never blocks the separate RGI text. */
    static const cp_scene_decision_t withdrawn;
    unsigned char *scene = r->frame + CPHB_GUIDANCE_SCENE_OFFSET;
    const cp_scene_decision_t *decision = cp_guidance_update(r->guidance, &r->state, now);
    size_t n = decision ? cp_scene_encode(decision, scene, CP_SCENE_MAX_BYTES) : 0;
    unsigned refused = decision && !n;
    if (refused != r->scene_refused) {
        cp_log_puts(refused ? "guidance: scene encoding refused; withdrawn"
                            : "guidance: scene publication restored");
        r->scene_refused = refused;
    }
    if (!n) {
        decision = &withdrawn;
        n = cp_scene_encode(decision, scene, CP_SCENE_MAX_BYTES);
        if (!n) {
            return;
        }
    }
    if (!r->published || n != r->encoded_n || memcmp(scene, r->previous, n)) {
        if (++r->sequence == 0) {
            ++r->sequence;
        }
        put_sequence(r->frame, r->sequence);
        r->publish(r->context, CPHB_EVT_GUIDANCE_SCENE, r->frame, CPHB_GUIDANCE_SCENE_OFFSET + n);
        memcpy(r->previous, scene, n);
        r->encoded_n = n;
        r->published = 1;
        r->alive_at = now;
        return;
    }
    if (decision->active && (now < r->alive_at || now - r->alive_at >= GUIDANCE_HEARTBEAT_MS)) {
        unsigned char alive[CPHB_GUIDANCE_ALIVE_BYTES];
        put_sequence(alive, r->sequence);
        r->publish(r->context, CPHB_EVT_GUIDANCE_ALIVE, alive, sizeof(alive));
        r->alive_at = now;
    }
}
/* RGI text goes out first and unchanged; its scene follows in a separate
 * frame, so Java applies a route-generation reset before the new scene. */
static void publish_snapshot(void *context, const char *text, size_t n) {
    struct carplay_rgd *r = context;
    r->publish(r->context, CPHB_EVT_RGD_UPDATE, text, n);
    publish_guidance(r, r->have_now ? r->now : monotonic_ms());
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
        r->now = now;
        r->have_now = 1;
        (void)rgd_state_receive(&r->state, id, m, n, now);
    }
}
void carplay_rgd_tick(struct carplay_rgd *r, uint64_t now, const struct cp_nav_fix *fix) {
    if (!r) {
        return;
    }
    r->now = now;
    r->have_now = 1;
    rgd_state_position(&r->state, fix, now);
    rgd_state_tick(&r->state, now);
    publish_guidance(r, now);
}
