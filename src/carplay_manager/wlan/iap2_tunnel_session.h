#ifndef WLAN_IAP2_TUNNEL_SESSION_H
#define WLAN_IAP2_TUNNEL_SESSION_H
#include "../iap2/iap2_scheduler.h"
#include "../../common/iap2/iap2_core.h"
#include "../iap2/iap2_application_router.h"
#include "../../common/iap2/iap2_carplay_control.h"
#include "../vehicle_session.h"
/* Internal diagnostics; explicit values preserve existing logs, not wire codes. */
enum wlan_iap2_tunnel_error {
    IAP2_NETWORK_ERROR_NONE = 0,
    IAP2_NETWORK_ERROR_INVALID_LOCAL_IDENTITY = 35,
    IAP2_NETWORK_ERROR_CLOCK_ROLLBACK = 36,
    IAP2_NETWORK_ERROR_SEND_ACK_TIMEOUT = 37,
    IAP2_NETWORK_ERROR_PARTIAL_FRAME_TIMEOUT = 38,
    IAP2_NETWORK_ERROR_SESSION_TIMEOUT = 39,
    IAP2_NETWORK_ERROR_SUBSCRIPTION_BUILD = 40,
    IAP2_NETWORK_ERROR_SEND_COMPLETION = 41,
    IAP2_NETWORK_ERROR_WIRELESS_CONTROL = 43
};

static inline const char *wlan_iap2_tunnel_error_name(enum wlan_iap2_tunnel_error error) {
    switch (error) {
    case IAP2_NETWORK_ERROR_NONE:
        return "IC_ERROR_NONE";
    case IAP2_NETWORK_ERROR_INVALID_LOCAL_IDENTITY:
        return "IC_ERROR_INVALID_LOCAL_IDENTITY";
    case IAP2_NETWORK_ERROR_CLOCK_ROLLBACK:
        return "IC_ERROR_CLOCK_ROLLBACK";
    case IAP2_NETWORK_ERROR_SEND_ACK_TIMEOUT:
        return "IC_ERROR_SEND_ACK_TIMEOUT";
    case IAP2_NETWORK_ERROR_PARTIAL_FRAME_TIMEOUT:
        return "IC_ERROR_PARTIAL_FRAME_TIMEOUT";
    case IAP2_NETWORK_ERROR_SESSION_TIMEOUT:
        return "IC_ERROR_SESSION_TIMEOUT";
    case IAP2_NETWORK_ERROR_SUBSCRIPTION_BUILD:
        return "IC_ERROR_SUBSCRIPTION_BUILD";
    case IAP2_NETWORK_ERROR_WIRELESS_CONTROL:
        return "IC_ERROR_WIRELESS_CONTROL";
    case IAP2_NETWORK_ERROR_SEND_COMPLETION:
        return "IC_ERROR_SEND_COMPLETION";
    default:
        return "IC_ERROR_UNKNOWN";
    }
}

#define IAP2_NETWORK_FRAME IAP2_CORE_FRAME
#define IAP2_NETWORK_CSM IAP2_CORE_CSM
/* Single event-loop owner. The core owns link/auth state; this adapter owns
 * HTTP/event send completion and link deadlines; the shared scheduler owns
 * application priorities, subscription completion and Stop. */
struct wlan_iap2_tunnel_session {
    struct cm_vehicle_session vehicle;
    unsigned vehicle_status_fields, vehicle_location_fields;
    int (*vehicle_read)(void *, struct cm_vehicle_measurements *);
    void *vehicle_context;
    struct iap2_core core;
    void (*artwork_data)(void *, unsigned session, const unsigned char *, size_t);
    void *artwork_context;
    int (*artwork_reply)(void *, unsigned *session, unsigned char[IAP2_FILE_HEADER_BYTES]);
    struct iap2_app_router app;
    int (*now_playing_update)(void *, uint64_t, const struct iap2_now_playing_state *);
    void *now_playing_context;
    /* Whole route-guidance CSM (0x5201/0x5202/0x5204) after Identify/auth. */
    void (*route_guidance_update)(void *, unsigned id, const unsigned char *, size_t);
    void *route_guidance_context;
    void (*phone_lists_update)(void *, const unsigned char *, size_t);
    void *phone_lists_context;
    unsigned now_playing_rejected;
    unsigned artwork_metadata_logs, artwork_packets, artwork_dropped;
    uint64_t artwork_bytes;
    uint64_t phone_epoch;
    int (*phone_update)(void *, uint64_t, const struct iap2_phone_state *, enum iap2_phone_family);
    void *phone_context;
    unsigned phone_rejected;
    struct iap2_scheduler scheduler;
    size_t (*phone_command)(void *, uint64_t, unsigned char *, size_t);
    void *phone_command_context;
    struct iap2_carplay_state wireless;
    /* Immutable endpoint views owned by the caller for this session lifetime. */
    struct iap2_control_endpoint endpoint;
    unsigned endpoint_set;
    enum wlan_iap2_tunnel_error error;
    unsigned char tx[IAP2_NETWORK_FRAME];
    size_t tx_n;
    unsigned marker_sent, ack_due, tx_kind, tx_final, ready;
    unsigned application_written;
    /* Latched at first readiness; pending sends/ACKs do not undo bootstrap. */
    unsigned bootstrap_complete;
    unsigned messages, last_message;
    uint64_t now, start, last_progress, pending_at, wait_at;
};
/* Aggregate diagnostics for callers; storage stays with its owning layer. */
static inline unsigned wlan_iap2_tunnel_error_code(const struct wlan_iap2_tunnel_session *s) {
    return s->core.error ? (unsigned)s->core.error : (unsigned)s->error;
}
static inline const char *wlan_iap2_tunnel_failure_name(const struct wlan_iap2_tunnel_session *s) {
    return s->core.error ? iap2_core_error_name(s->core.error)
                         : wlan_iap2_tunnel_error_name(s->error);
}
int wlan_iap2_tunnel_init(struct wlan_iap2_tunnel_session *, const unsigned char *identity, size_t,
                          uint64_t now);
int wlan_iap2_tunnel_set_endpoint(struct wlan_iap2_tunnel_session *,
                                  const struct iap2_control_endpoint *);
int wlan_iap2_tunnel_feed(struct wlan_iap2_tunnel_session *, const unsigned char *, size_t,
                          uint64_t now);
/* Prepared bytes stay immutable until complete_send. Zero length means no send. */
size_t wlan_iap2_tunnel_prepare_send(struct wlan_iap2_tunnel_session *, const unsigned char **,
                                     uint64_t now);
void wlan_iap2_tunnel_complete_send(struct wlan_iap2_tunnel_session *, int success, uint64_t now);
void wlan_iap2_tunnel_complete_auth_backend(struct wlan_iap2_tunnel_session *, int success,
                                            const unsigned char *, size_t, uint64_t now);
int wlan_iap2_tunnel_tick(struct wlan_iap2_tunnel_session *, uint64_t now);
/* One bounded report, serialized after existing control replies. Completion is
 * counted after all bytes and any negotiated link ACK, as on USB. */
void wlan_iap2_tunnel_finish(struct wlan_iap2_tunnel_session *);
void wlan_iap2_tunnel_clear(struct wlan_iap2_tunnel_session *);
#endif
