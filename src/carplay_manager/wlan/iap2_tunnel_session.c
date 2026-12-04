#include "iap2_tunnel_session.h"
#include "../iap2/iap2_application_router.h"
#include "../../common/iap2/route_guidance.h"
#include "../../common/async_log.h"
#include "../../common/iap2/iap2_carplay_control.h"
#include "../../common/iap2/iap2_application_profile.h"
#include "../../../third_party/monocypher/monocypher.h"
/* Adapter scheduling policy, in milliseconds. */
enum {
    IAP2_NETWORK_SEND_ACK_TIMEOUT_MS = 5000,
    IAP2_NETWORK_PARTIAL_FRAME_TIMEOUT_MS = 5000,
    IAP2_NETWORK_BOOTSTRAP_TIMEOUT_MS = 120000
};
static int wlan_iap2_tunnel_fail(struct wlan_iap2_tunnel_session *s,
                                 enum wlan_iap2_tunnel_error error) {
    cm_vehicle_session_reset(&s->vehicle);
    if (!wlan_iap2_tunnel_error_code(s)) {
        s->error = error;
    }
    s->ready = 0;
    return 0;
}
void wlan_iap2_tunnel_clear(struct wlan_iap2_tunnel_session *s) {
    crypto_wipe(s, sizeof(*s));
}
void wlan_iap2_tunnel_finish(struct wlan_iap2_tunnel_session *s) {
    cm_vehicle_session_reset(&s->vehicle);
    s->vehicle_read = NULL;
    iap2_scheduler_finish(&s->scheduler);
    s->phone_command = NULL;
    s->artwork_data = NULL;
    s->phone_update = NULL;
    s->now_playing_update = NULL;
    s->route_guidance_update = NULL;
    s->phone_lists_update = NULL;
    iap2_app_router_reset(&s->app);
    iap2_carplay_finish(&s->wireless);
}
int wlan_iap2_tunnel_init(struct wlan_iap2_tunnel_session *s, const unsigned char *id, size_t n,
                          uint64_t now) {
    memset(s, 0, sizeof(*s));
    iap2_core_init(&s->core, IAP2_CORE_CONTROL | IAP2_CORE_AUTH | IAP2_CORE_NETWORK);
    s->now = s->start = s->last_progress = now;
    if (!id || n < 6 || n > sizeof(s->core.identity) || memcmp(id, "@@", 2) ||
        iap2_core_read_u16(id + 2) != n ||
        iap2_core_read_u16(id + 4) != IAP2_MSG_IDENTIFICATION_INFORMATION ||
        !iap2_core_parameters_valid(id + 6, n - 6)) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_INVALID_LOCAL_IDENTITY);
    }
    memcpy(s->core.identity, id, n);
    s->core.identity_size = (unsigned)n;
    if (!iap2_vehicle_identity_masks(id, n, &s->vehicle_status_fields,
                                     &s->vehicle_location_fields)) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_INVALID_LOCAL_IDENTITY);
    }
    return 1;
}
static int vehicle_admitted(struct wlan_iap2_tunnel_session *s) {
    int admitted = !s->scheduler.finishing && s->core.identify_accepted && s->core.auth_success &&
                   s->phone_epoch && s->vehicle_read;
    if (admitted && !s->vehicle.epoch) {
        cm_vehicle_session_begin(&s->vehicle, s->phone_epoch, s->vehicle_status_fields,
                                 s->vehicle_location_fields, s->now);
    }
    return admitted;
}
static int vehicle_tick(struct wlan_iap2_tunnel_session *s, struct iap2_schedule_message *output) {
    if (!vehicle_admitted(s)) {
        return 1;
    }
    struct cm_vehicle_measurements measurements;
    memset(&measurements, 0, sizeof(measurements));
    (void)s->vehicle_read(s->vehicle_context, &measurements);
    int rc = output
                 ? cm_vehicle_session_tick(&s->vehicle, s->phone_epoch, &measurements, s->now,
                                           iap2_schedule_copy, output)
                 : cm_vehicle_session_observe(&s->vehicle, s->phone_epoch, &measurements, s->now);
    return rc >= 0;
}
int wlan_iap2_tunnel_set_endpoint(struct wlan_iap2_tunnel_session *s,
                                  const struct iap2_control_endpoint *endpoint) {
    unsigned char encoded[IAP2_CONTROL_MAX_FRAME];
    if (!endpoint || s->endpoint_set || wlan_iap2_tunnel_error_code(s) ||
        !iap2_control_encode(IAP2_CONTROL_CARPLAY_START, endpoint, encoded, sizeof(encoded))) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_WIRELESS_CONTROL);
    }
    s->endpoint = *endpoint;
    s->endpoint_set = 1;
    crypto_wipe(encoded, sizeof(encoded));
    return 1;
}
static int wlan_iap2_tunnel_on_event(void *context, enum iap2_core_event what, int first) {
    struct wlan_iap2_tunnel_session *s = context;
    (void)first;
    if (what == IAP2_CORE_SYN || what == IAP2_CORE_DATA_ACK) {
        s->ack_due = 1;
    }
    if (what == IAP2_CORE_SYN && first) {
        cp_log_printf("network_iap_file stage=negotiated peer_present=%u session=%u "
                      "consumer=%d control_version=%u\n",
                      s->core.file_session_present, s->core.file_session, s->artwork_data != NULL,
                      s->core.version);
    }
    return 1;
}
/* Only TLV tags and lengths are logged; no track text or image bytes. */
static void artwork_metadata_diagnostic(struct wlan_iap2_tunnel_session *s, const unsigned char *m,
                                        unsigned n) {
    if (s->artwork_metadata_logs >= IAP2_NP_REJECTION_LOG_LIMIT) {
        return;
    }
    ++s->artwork_metadata_logs;
    unsigned fields = 0, artwork = 0;
    const unsigned char *p = m + IAP2_CONTROL_CSM_HEADER_BYTES;
    size_t left = n - IAP2_CONTROL_CSM_HEADER_BYTES;
    while (left >= IAP2_CONTROL_TLV_HEADER_BYTES) {
        unsigned len = iap2_core_read_u16(p);
        unsigned group = iap2_core_read_u16(p + IAP2_CONTROL_TLV_TAG_OFFSET);
        if (len < IAP2_CONTROL_TLV_HEADER_BYTES || len > left) {
            break;
        }
        if (group == IAP2_NP_MEDIA_GROUP) {
            const unsigned char *q = p + IAP2_CONTROL_TLV_HEADER_BYTES;
            size_t remaining = len - IAP2_CONTROL_TLV_HEADER_BYTES;
            while (remaining >= IAP2_CONTROL_TLV_HEADER_BYTES) {
                unsigned size = iap2_core_read_u16(q);
                unsigned tag = iap2_core_read_u16(q + IAP2_CONTROL_TLV_TAG_OFFSET);
                if (size < IAP2_CONTROL_TLV_HEADER_BYTES || size > remaining) {
                    break;
                }
                ++fields;
                if (tag == IAP2_NP_ARTWORK_TRANSFER) {
                    artwork = 1;
                    cp_log_printf("network_iap_artwork stage=metadata tag=%u bytes=%u\n", tag,
                                  size - IAP2_CONTROL_TLV_HEADER_BYTES);
                }
                q += size;
                remaining -= size;
            }
        }
        p += len;
        left -= len;
    }
    cp_log_printf("network_iap_artwork stage=metadata_summary media_fields=%u artwork=%u\n", fields,
                  artwork);
}
/* One routed CSM; the raw bytes feed transport-only diagnostics. */
struct wlan_iap2_routed_message {
    struct wlan_iap2_tunnel_session *session;
    const unsigned char *message;
    unsigned size;
};
static int publish_now_playing(void *context, const struct iap2_now_playing_state *state) {
    struct wlan_iap2_routed_message *r = context;
    struct wlan_iap2_tunnel_session *s = r->session;
    cp_log_printf("network_iap_now_playing stage=decoded revisions=%llu,%llu,%llu\n",
                  (unsigned long long)state->revisions[IAP2_NP_TRACK],
                  (unsigned long long)state->revisions[IAP2_NP_PLAYBACK],
                  (unsigned long long)state->revisions[IAP2_NP_POSITION]);
    artwork_metadata_diagnostic(s, r->message, r->size);
    return !s->now_playing_update ||
           s->now_playing_update(s->now_playing_context, s->phone_epoch, state);
}
static int publish_phone(void *context, const struct iap2_phone_state *state,
                         enum iap2_phone_family family) {
    struct wlan_iap2_tunnel_session *s = ((struct wlan_iap2_routed_message *)context)->session;
    cp_log_printf("network_iap_phone stage=decoded family=%u revision=%llu\n", (unsigned)family,
                  (unsigned long long)state->revisions[family]);
    return !s->phone_update || s->phone_update(s->phone_context, s->phone_epoch, state, family);
}
static void publish_route_guidance(void *context, unsigned id, const unsigned char *message,
                                   size_t size) {
    struct wlan_iap2_tunnel_session *s = ((struct wlan_iap2_routed_message *)context)->session;
    if (s->route_guidance_update) {
        s->route_guidance_update(s->route_guidance_context, id, message, size);
    }
}
static void publish_phone_lists(void *context, const unsigned char *p, size_t n) {
    struct wlan_iap2_tunnel_session *s = ((struct wlan_iap2_routed_message *)context)->session;
    if (s->phone_lists_update) {
        s->phone_lists_update(s->phone_lists_context, p, n);
    }
}
static int wlan_iap2_tunnel_on_message(void *context, const unsigned char *m, unsigned n) {
    struct wlan_iap2_tunnel_session *s = context;
    s->last_message = iap2_core_read_u16(m + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
    s->messages++;
    s->last_progress = s->now;
    if (s->last_message == IAP2_MSG_START_IDENTIFICATION ||
        s->last_message == IAP2_MSG_IDENTIFICATION_REJECTED ||
        s->last_message == IAP2_MSG_AUTHENTICATION_FAILED) {
        cm_vehicle_session_reset(&s->vehicle);
    }
    if (!iap2_core_handle_control_message(&s->core, m, n)) {
        s->ready = 0;
        return 0;
    }
    if (vehicle_admitted(s)) {
        int handled = cm_vehicle_session_receive(&s->vehicle, s->last_message,
                                                 m + IAP2_CONTROL_CSM_HEADER_BYTES,
                                                 n - IAP2_CONTROL_CSM_HEADER_BYTES);
        if (handled) {
            if (iap2_app_vehicle_reply_superseded(s->last_message, s->core.reply_id) && !s->tx_n &&
                !s->core.reply_offset) {
                s->core.reply_size = 0;
                iap2_scheduler_cancel_vehicle(&s->scheduler);
            }
            return 1;
        }
    }
    if (s->last_message == IAP2_CONTROL_WIFI_REQUEST ||
        s->last_message == IAP2_CONTROL_CARPLAY_AVAILABILITY ||
        s->last_message == IAP2_CONTROL_WIRELESS_AVAILABILITY ||
        s->last_message == IAP2_CONTROL_TRANSPORT_NOTIFICATION) {
        iap2_carplay_receive(&s->wireless, s->last_message, m + IAP2_CONTROL_CSM_HEADER_BYTES,
                             n - IAP2_CONTROL_CSM_HEADER_BYTES);
        cp_log_printf("network_iap_control stage=receive id=0x%04x valid=%u "
                      "carplay_seen=%u carplay_available=%u unavailable=%u "
                      "pending_wifi=%u pending_start=%u\n",
                      s->last_message, !s->wireless.error, s->wireless.carplay_seen,
                      s->wireless.carplay_available, s->wireless.unavailable,
                      s->wireless.pending_wifi, s->wireless.pending_start);
        if (s->wireless.error) {
            return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_WIRELESS_CONTROL);
        }
    }
    if (!s->scheduler.finishing) {
        struct wlan_iap2_routed_message routed_message = {s, m, n};
        const struct iap2_app_sinks sinks = {&routed_message, publish_now_playing, publish_phone,
                                             publish_route_guidance, publish_phone_lists};
        int admitted = s->core.identify_accepted && s->core.auth_success;
        struct iap2_app_result routed = iap2_app_route(&s->app, &sinks, admitted, m, n);
        if (routed.status == IAP2_APP_SINK_FAILED) {
            return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_WIRELESS_CONTROL);
        }
        if (routed.kind == IAP2_APP_NOW_PLAYING && routed.status == IAP2_APP_REJECTED &&
            ++s->now_playing_rejected <= IAP2_NP_REJECTION_LOG_LIMIT) {
            cp_log_printf("network_iap_now_playing stage=rejected count=%u\n",
                          s->now_playing_rejected);
        }
        if (routed.kind == IAP2_APP_PHONE && routed.status == IAP2_APP_REJECTED &&
            ++s->phone_rejected <= IAP2_PHONE_REJECTION_LOG_LIMIT) {
            cp_log_printf("network_iap_phone stage=rejected id=0x%04x count=%u\n", s->last_message,
                          s->phone_rejected);
        }
        if (routed.kind == IAP2_APP_STUB && routed.first) {
            cp_log_printf("network_iap_application stage=stub id=0x%04x bytes=%u action=ignored\n",
                          s->last_message, n - IAP2_CONTROL_CSM_HEADER_BYTES);
        }
    }
    return 1;
}
static int wlan_iap2_tunnel_on_file(void *context, unsigned session, const unsigned char *p,
                                    unsigned n) {
    struct wlan_iap2_tunnel_session *s = context;
    ++s->artwork_packets;
    s->artwork_bytes += n;
    int deliver = !s->scheduler.finishing && s->core.identify_accepted && s->core.auth_success &&
                  s->artwork_data;
    if (s->artwork_packets <= IAP2_NP_REJECTION_LOG_LIMIT) {
        cp_log_printf("network_iap_file stage=receive session=%u bytes=%u delivered=%d "
                      "identified=%u authenticated=%u finishing=%u\n",
                      session, n, deliver, s->core.identify_accepted, s->core.auth_success,
                      s->scheduler.finishing);
    }
    if (deliver) {
        s->artwork_data(s->artwork_context, session, p, n);
    } else {
        ++s->artwork_dropped;
    }
    return 1; /* Artwork failures must not terminate the control/audio session. */
}
int wlan_iap2_tunnel_feed(struct wlan_iap2_tunnel_session *s, const unsigned char *p, size_t n,
                          uint64_t now) {
    struct iap2_core_adapter a = {wlan_iap2_tunnel_on_event, wlan_iap2_tunnel_on_message, s,
                                  wlan_iap2_tunnel_on_file};
    if (!wlan_iap2_tunnel_tick(s, now)) {
        return 0;
    }
    if (!iap2_core_feed(&s->core, p, n, now, &a)) {
        cm_vehicle_session_reset(&s->vehicle);
        s->ready = 0;
        return 0;
    }
    return 1;
}
static void wlan_iap2_tunnel_encode_frame(struct wlan_iap2_tunnel_session *s, unsigned ctl,
                                          unsigned session, const unsigned char *p, size_t n) {
    s->tx_n =
        iap2_core_encode_frame(s->tx, ctl, s->core.tx_sequence, s->core.rx_sequence, session, p, n);
}
int wlan_iap2_tunnel_tick(struct wlan_iap2_tunnel_session *s, uint64_t now) {
    struct iap2_core_adapter a = {wlan_iap2_tunnel_on_event, wlan_iap2_tunnel_on_message, s,
                                  wlan_iap2_tunnel_on_file};
    struct iap2_core *c = &s->core;
    if (wlan_iap2_tunnel_error_code(s)) {
        return 0;
    }
    if (now < s->now) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_CLOCK_ROLLBACK);
    }
    s->now = now;
    if ((s->tx_n && now - s->pending_at > IAP2_NETWORK_SEND_ACK_TIMEOUT_MS) ||
        (c->waiting && now - s->wait_at > IAP2_NETWORK_SEND_ACK_TIMEOUT_MS)) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_SEND_ACK_TIMEOUT);
    }
    if ((c->used ||
         (c->csm_used && (c->csm_used < 6 || iap2_core_read_u16(c->csm + 2) > c->csm_used))) &&
        now - c->partial_at > IAP2_NETWORK_PARTIAL_FRAME_TIMEOUT_MS) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_PARTIAL_FRAME_TIMEOUT);
    }
    if (!s->bootstrap_complete && now - s->start > IAP2_NETWORK_BOOTSTRAP_TIMEOUT_MS) {
        return wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_SESSION_TIMEOUT);
    }
    if (!iap2_core_consume(c, NULL, 0, &a)) {
        cm_vehicle_session_reset(&s->vehicle);
        s->ready = 0;
        return 0;
    }
    if (s->application_written && !s->tx_n && !c->waiting) {
        cp_log_printf("network_iap_schedule stage=completed kind=%u\n", s->scheduler.pending);
        iap2_scheduler_complete(&s->scheduler);
        s->application_written = 0;
    }
    s->ready = iap2_scheduler_ready(&s->scheduler) && c->identify_accepted && c->auth_success &&
               !c->waiting && !s->tx_n && !c->reply_size && !s->wireless.pending_wifi &&
               !s->wireless.pending_start;
    if (s->ready) {
        s->bootstrap_complete = 1;
    }
    return vehicle_tick(s, NULL);
}
static int schedule_artwork(void *context, struct iap2_schedule_message *m) {
    struct wlan_iap2_tunnel_session *s = context;
    if (!s->artwork_reply || !s->artwork_reply(s->artwork_context, &m->session, m->data)) {
        return 0;
    }
    if (!s->core.file_session_present || m->session != s->core.file_session) {
        return -1;
    }
    m->size = IAP2_FILE_HEADER_BYTES;
    return 1;
}
static int schedule_control(void *context, struct iap2_schedule_message *m) {
    struct wlan_iap2_tunnel_session *s = context;
    if (!s->endpoint_set) {
        return 0;
    }
    /* Drain early Wi-Fi replies before CarPlay Start. BT owns its Start gate. */
    m->size = iap2_carplay_next_gated(&s->wireless, 1, 1, !s->wireless.pending_wifi, &s->endpoint,
                                      m->data, m->capacity);
    return s->wireless.error ? -1 : m->size != 0;
}
static int schedule_phone(void *context, struct iap2_schedule_message *m) {
    struct wlan_iap2_tunnel_session *s = context;
    if (!s->bootstrap_complete || !s->phone_command) {
        return 0;
    }
    m->size = s->phone_command(s->phone_command_context, s->now, m->data, m->capacity);
    return m->size != 0;
}
static int schedule_vehicle(void *context, struct iap2_schedule_message *m) {
    struct wlan_iap2_tunnel_session *s = context;
    if (!s->bootstrap_complete) {
        return 0;
    }
    int ok = vehicle_tick(s, m);
    return ok ? m->size != 0 : -1;
}
size_t wlan_iap2_tunnel_prepare_send(struct wlan_iap2_tunnel_session *s, const unsigned char **out,
                                     uint64_t now) {
    static const unsigned char syn[] = {1, 1, 16, 0, 0, 0, 0, 0, 0, 0, 10, 0, 2};
    struct iap2_core *c = &s->core;
    *out = NULL;
    if (!wlan_iap2_tunnel_tick(s, now) || s->tx_n) {
        return 0;
    }
    s->tx_final = 0;
    if (!s->marker_sent) {
        memcpy(s->tx, iap2_detection_marker, 6);
        s->tx_n = 6;
        s->tx_kind = 1;
    } else if (c->detected && !c->syn_sent) {
        unsigned char offered[sizeof(syn) + IAP2_LINK_SESSION_BYTES];
        memcpy(offered, syn, sizeof(syn));
        size_t bytes = sizeof(syn);
        if (c->file_session_present || s->artwork_data) {
            offered[bytes++] =
                (unsigned char)(c->file_session_present ? c->file_session
                                                        : IAP2_LINK_LOCAL_FILE_SESSION);
            offered[bytes++] = IAP2_LINK_FILE_TYPE;
            offered[bytes++] = IAP2_LINK_FILE_VERSION;
        }
        wlan_iap2_tunnel_encode_frame(s, IAP2_LINK_SYN, 0, offered, bytes);
        s->tx_kind = 2;
        c->syn_sent = 1;
    } else if (s->ack_due) {
        wlan_iap2_tunnel_encode_frame(s, IAP2_LINK_ACK, 0, NULL, 0);
        s->ack_due = 0;
        s->tx_kind = 3;
    } else if (c->peer_ack && !c->waiting) {
        if (!c->reply_size && c->identify_accepted && c->auth_success) {
            struct iap2_schedule_message message = {c->reply, sizeof(c->reply), 0, 0};
            const struct iap2_schedule_sources sources = {s, schedule_artwork, schedule_control,
                                                          schedule_phone, schedule_vehicle};
            int rc = iap2_scheduler_next(&s->scheduler, &sources, &message);
            if (rc < 0) {
                wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_WIRELESS_CONTROL);
                return 0;
            }
            if (rc && message.session != IAP2_LINK_CONTROL_SESSION) {
                c->tx_sequence = (c->tx_sequence + 1) & IAP2_LINK_SEQUENCE_MASK;
                wlan_iap2_tunnel_encode_frame(s, IAP2_LINK_ACK, message.session, message.data,
                                              message.size);
                s->tx_kind = 5;
                if (c->peer_retx) {
                    c->waiting = c->waiting_submitted = 1;
                    c->waiting_sequence = c->tx_sequence;
                    s->wait_at = now;
                }
                s->pending_at = now;
                *out = s->tx;
                return s->tx_n;
            }
            if (rc) {
                cp_log_printf("network_iap_schedule stage=queued kind=%u bytes=%u\n",
                              s->scheduler.pending, (unsigned)message.size);
                c->reply_size = (unsigned)message.size;
                c->reply_offset = 0;
                c->reply_id = iap2_core_read_u16(c->reply + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
            }
        }
        if (!c->reply_size) {
            return 0;
        }
        s->tx_n = iap2_core_prepare_reply(c, s->tx, IAP2_NETWORK_FRAME);
        if (!s->tx_n) {
            return 0;
        }
        s->tx_kind = 4;
        s->tx_final = c->reply_offset == c->reply_size;
        if (c->waiting) {
            s->wait_at = now;
        }
    } else {
        return 0;
    }
    s->pending_at = now;
    *out = s->tx;
    return s->tx_n;
}
void wlan_iap2_tunnel_complete_send(struct wlan_iap2_tunnel_session *s, int ok, uint64_t now) {
    if (!wlan_iap2_tunnel_tick(s, now) || !ok || !s->tx_n) {
        wlan_iap2_tunnel_fail(s, IAP2_NETWORK_ERROR_SEND_COMPLETION);
        return;
    }
    if (s->tx_kind == 1) {
        s->marker_sent = 1;
    }
    if (s->tx_kind == 4 && s->tx_final) {
        if (s->scheduler.pending) {
            s->application_written = 1;
        }
        s->core.reply_size = s->core.reply_offset = 0;
    }
    s->tx_n = 0;
    if (s->tx_kind == 5) {
        s->application_written = 1;
    }
    s->tx_kind = 0;
    (void)wlan_iap2_tunnel_tick(s, now);
}
void wlan_iap2_tunnel_complete_auth_backend(struct wlan_iap2_tunnel_session *s, int ok,
                                            const unsigned char *p, size_t n, uint64_t now) {
    unsigned kind = s->core.backend_request;
    s->core.backend_request = 0;
    if (!wlan_iap2_tunnel_tick(s, now)) {
        return;
    }
    if (!iap2_core_complete_auth_backend(&s->core, kind, ok, p, n)) {
        cm_vehicle_session_reset(&s->vehicle);
        s->ready = 0;
    }
}
