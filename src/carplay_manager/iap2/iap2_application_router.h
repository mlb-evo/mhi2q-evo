#ifndef CM_IAP2_APPLICATION_ROUTER_H
#define CM_IAP2_APPLICATION_ROUTER_H
#include "iap2_now_playing.h"
#include "iap2_phone.h"
#include <stddef.h>

/* Transport-independent iAP2 application dispatch shared by the USB and WLAN
 * adapters. Each transport validates link framing, authentication and its own
 * lifetime before routing one complete control-session message (CSM header
 * plus parameters). The router owns the decoded Now Playing/phone state and
 * the once-only stub bookkeeping; vehicle data and logging stay with the
 * transport, which applies its own failure policy to the returned status. */
enum iap2_app_kind {
    IAP2_APP_UNHANDLED,
    IAP2_APP_NOW_PLAYING,
    IAP2_APP_PHONE,
    IAP2_APP_ROUTE_GUIDANCE,
    IAP2_APP_PHONE_LISTS,
    IAP2_APP_STUB
};
enum iap2_app_status {
    IAP2_APP_IGNORED,
    IAP2_APP_APPLIED,
    IAP2_APP_REJECTED,
    IAP2_APP_SINK_FAILED
};
struct iap2_app_sinks {
    void *context;
    /* Return zero when publication fails; NULL means no publisher. */
    int (*now_playing)(void *, const struct iap2_now_playing_state *);
    int (*phone)(void *, const struct iap2_phone_state *, enum iap2_phone_family);
    /* Receives the whole CSM, including its header. */
    void (*route_guidance)(void *, unsigned id, const unsigned char *message, size_t size);
    /* ListUpdate parameters only; kept separate from navigation dispatch. */
    void (*phone_lists)(void *, const unsigned char *payload, size_t size);
};
struct iap2_app_router {
    struct iap2_now_playing_state now_playing;
    struct iap2_phone_state phone;
    unsigned stub_seen;
};
struct iap2_app_result {
    enum iap2_app_kind kind;
    enum iap2_app_status status;
    unsigned id;
    /* Valid for IAP2_APP_PHONE after a successful decode. */
    enum iap2_phone_family family;
    /* IAP2_APP_STUB: set only on the first occurrence of this placeholder. */
    unsigned first;
};

void iap2_app_router_reset(struct iap2_app_router *);
/* admitted is the transport's Identify/authentication gate. Without it, Now
 * Playing and phone updates are rejected undecoded, and route guidance and
 * stubs are ignored. A message shorter than its CSM header is unhandled. */
struct iap2_app_result iap2_app_route(struct iap2_app_router *, const struct iap2_app_sinks *,
                                      int admitted, const unsigned char *message, size_t size);
/* A Start/Stop vehicle-status or location request supersedes a queued reply of
 * the same family that has not been submitted yet. */
int iap2_app_vehicle_reply_superseded(unsigned request_id, unsigned queued_reply_id);
#endif
