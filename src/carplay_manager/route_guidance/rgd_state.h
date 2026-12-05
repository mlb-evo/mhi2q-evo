#ifndef CM_RGD_STATE_H
#define CM_RGD_STATE_H
/*
 * Route guidance state for the Java RouteGuidance/BAPBridge consumer.
 *
 * Decodes 0x5201/0x5202/0x5204, maps monotonically increasing iOS maneuver
 * and lane-event indexes onto bounded slots, and publishes complete
 * "key:type:value" snapshots (EVT_RGD_UPDATE text). Single-threaded: the
 * owning transport loop calls every function and supplies monotonic time.
 *
 * Behaviour and keys follow the upstream luka-dev/mib2q-carplay-rgi
 * routeguidance hook (2026-11-06), which the ported Java consumer expects:
 * route_generation, reserved maneuver slots with mN_full, lane events keyed
 * by their own index with lgN_lane_complete, and the route_state=0 debounce.
 */
#include "rgd_tlv.h"
#include "../../common/carplay_nav.h"
#include "../../common/carplay_nav_diagnostic.h"
#include <stddef.h>
#include <stdint.h>

/* Must match Java RouteGuidance.MAX_MANEUVERS. */
#define RGD_SLOT_COUNT 32u
#define RGD_VERSION_MODULUS 65535u
/* Snapshot text bound; a full 32-slot route stays well below it. */
#define RGD_TEXT_CAPACITY_BYTES (64u * 1024u)
/* Non-reroute route_state=0 is held this long before Java sees it. Reroute
 * resets have no timeout (Maps can stay in REROUTING with poor network). */
#define RGD_ROUTE_ZERO_GRACE_MS 800u
#define RGD_SLOT_EMPTY 0xffffu

typedef void (*rgd_publish_fn)(void *context, const char *text, size_t n);

struct rgd_state {
    rgd_publish_fn publish;
    void *context;
    int have_update;
    uint8_t last_route_state, emitted_route_state;
    uint64_t zero_started_ms, zero_deadline_ms;
    int zero_from_reroute;
    /* Distinguishes reused slot versions across resets, including a new
     * manager process while the Java session is still alive. */
    uint64_t route_generation;
    uint16_t current_list[RGD_MAX_MANEUVER_LIST];
    uint16_t current_list_count;
    int current_list_present;
    uint16_t slot_index[RGD_SLOT_COUNT];
    uint32_t slot_seq[RGD_SLOT_COUNT], slot_version[RGD_SLOT_COUNT];
    uint32_t seq_counter, version_counter;
    uint16_t lane_slot_index[RGD_SLOT_COUNT];
    uint32_t lane_slot_born[RGD_SLOT_COUNT]; /* insertion order; lookups never touch it */
    uint32_t lane_born_counter;
    struct rgd_lane_guidance lane_cache[RGD_SLOT_COUNT];
    struct rgd_maneuver slot_cache[RGD_SLOT_COUNT];
    struct rgd_update update_cache;
    struct cp_nav_fix fix;
    uint64_t distance_observed_ms;
    struct cp_nav_diagnostic position_diagnostic;
    unsigned unknown_tlvs, rejected_messages, published, text_overflows;
    char text[RGD_TEXT_CAPACITY_BYTES];
};

void rgd_state_init(struct rgd_state *, rgd_publish_fn, void *context);
/* Reset every cache and publish route_state=0/maneuver_count=0 (with
 * disconnect_reason when given) so Java performs a hard clear. */
void rgd_state_clear(struct rgd_state *, const char *reason);
/* Whole control CSM; ignores other message IDs. Returns 1 if consumed.
 * A malformed message is rejected whole and publishes nothing. */
int rgd_state_receive(struct rgd_state *, unsigned id, const unsigned char *message, size_t n,
                      uint64_t now_ms);
/* Flushes an expired non-reroute route_state=0. */
void rgd_state_tick(struct rgd_state *, uint64_t now_ms);
void rgd_state_position(struct rgd_state *, const struct cp_nav_fix *, uint64_t now_ms);
#endif
