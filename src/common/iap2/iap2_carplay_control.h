#ifndef IAP2_CARPLAY_CONTROL_H
#define IAP2_CARPLAY_CONTROL_H
#include "iap2_control_codec.h"
#include "iap2_messages.h"
#include "../carplay_control_target.h"
struct iap2_carplay_state {
    /* Legacy report counters: Bluetooth sends no subscriptions or stops. */
    unsigned subscriptions, pre_wifi, post_wifi, starts, transport, pending_wifi, pending_start;
    unsigned unavailable, error, finishing, stops;
    char phone_id[WCC_ID_HEX_BYTES + 1];
    /* Opaque field1 bytes, excluding NUL. Identity equivalence is not assumed. */
    unsigned char usb_transport_id[IAP2_CONTROL_STRING_MAX_BYTES];
    size_t usb_transport_id_size;
    unsigned carplay_seen, carplay_available, wireless_seen;
};
/* Caller accepts only complete, validated CSM under the live iAP session lock.
 * Auth state is supplied by the verified Identify/MFi engine, never from a
 * standalone aa05. No send until receiver readiness and authorization hold. */
void iap2_carplay_restart(struct iap2_carplay_state *);
void iap2_carplay_finish(struct iap2_carplay_state *);
void iap2_carplay_receive(struct iap2_carplay_state *, unsigned, const unsigned char *, size_t);
/* Per-transport scheduler. Each BT/network owner keeps a separate state. */
size_t iap2_carplay_next_gated(struct iap2_carplay_state *, int authorized, int receiver_ready,
                               int start_ready, const struct iap2_control_endpoint *,
                               unsigned char *, size_t);
#endif
