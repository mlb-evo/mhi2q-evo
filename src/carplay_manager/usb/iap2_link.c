#include "iap2_link.h"
#include "../private_data.h"
#include "../../common/async_log.h"
#include <string.h>
enum { CM_USB_REJECTION_LOG_FIELD_LIMIT = 32 }; /* Bounded diagnostic policy. */
static int append(struct cm_usb_link *l, const unsigned char *p, unsigned n) {
    if (n > sizeof(l->output) - l->output_size)
        return 0;
    memcpy(l->output + l->output_size, p, n);
    l->output_size += n;
    return 1;
}
static int synchronization(struct cm_usb_link *l) {
    unsigned char payload[CM_USB_SYNC_BYTES] = {0};
    unsigned char frame[IAP2_CORE_LINK_HEADER_BYTES + CM_USB_SYNC_BYTES + IAP2_LINK_TRAILER_BYTES];
    payload[0] = IAP2_LINK_SYNC_VERSION;
    payload[IAP2_LINK_SYNC_WINDOW_OFFSET] = CM_USB_WINDOW;
    payload[IAP2_LINK_SYNC_LENGTH_OFFSET] = IAP2_CORE_FRAME >> 8;
    payload[IAP2_LINK_SYNC_LENGTH_OFFSET + 1] = IAP2_CORE_FRAME & IAP2_LINK_SEQUENCE_MASK;
    payload[IAP2_LINK_SYNC_RETRANSMIT_OFFSET] = CM_USB_RETRANSMIT_MS >> 8;
    payload[IAP2_LINK_SYNC_RETRANSMIT_OFFSET + 1] = CM_USB_RETRANSMIT_MS & IAP2_LINK_SEQUENCE_MASK;
    payload[IAP2_LINK_SYNC_ACKTIME_OFFSET] = CM_USB_ACK_MS >> 8;
    payload[IAP2_LINK_SYNC_ACKTIME_OFFSET + 1] = CM_USB_ACK_MS & IAP2_LINK_SEQUENCE_MASK;
    payload[IAP2_LINK_SYNC_RETX_OFFSET] = CM_USB_RETRY_COUNT;
    payload[CM_USB_ACK_COUNT_OFFSET] = CM_USB_ACK_COUNT;
    payload[IAP2_LINK_SYNC_SESSION_OFFSET] = IAP2_LINK_CONTROL_SESSION;
    payload[IAP2_LINK_SYNC_SESSION_OFFSET + 1] = IAP2_LINK_CONTROL_TYPE;
    payload[IAP2_LINK_SYNC_SESSION_OFFSET + 2] = IAP2_LINK_CONTROL_VERSION_2;
    payload[IAP2_LINK_SYNC_SESSION_OFFSET + IAP2_LINK_SESSION_BYTES] = IAP2_LINK_LOCAL_FILE_SESSION;
    payload[IAP2_LINK_SYNC_SESSION_OFFSET + IAP2_LINK_SESSION_BYTES + 1] = IAP2_LINK_FILE_TYPE;
    payload[IAP2_LINK_SYNC_SESSION_OFFSET + IAP2_LINK_SESSION_BYTES + 2] = IAP2_LINK_FILE_VERSION;
    l->core.syn_sent = 1;
    return append(l, frame,
                  (unsigned)iap2_core_encode_frame(
                      frame, IAP2_LINK_SYN, IAP2_LINK_INITIAL_SEQUENCE, 0, 0, payload,
                      l->session_mode ? sizeof(payload) : CM_USB_CONTROL_SYNC_BYTES));
}
static int event(void *context, enum iap2_core_event event_id, int first) {
    struct cm_usb_link *l = context;
    unsigned char ack[IAP2_CORE_LINK_HEADER_BYTES];
    if (event_id == IAP2_CORE_DETECTED && first)
        return synchronization(l);
    if (event_id == IAP2_CORE_SYN) {
        /* The core calls this before consuming its validated current rx frame.
         * Keep one negotiation per attempt: identical retransmission is fine,
         * changed parameters require a fresh worker rather than stale timers. */
        unsigned size =
            iap2_core_read_u16(l->core.rx + CM_USB_FRAME_LENGTH_HIGH) - IAP2_CORE_DATA_OVERHEAD;
        const unsigned char *payload = l->core.rx + IAP2_CORE_LINK_HEADER_BYTES;
        if (size > sizeof(l->peer_sync))
            return iap2_core_fail(&l->core, IAP2_CORE_ERROR_INVALID_SYN);
        if (first) {
            memcpy(l->peer_sync, payload, size);
            l->peer_sync_size = size;
        } else if (l->peer_sync_size != size || memcmp(l->peer_sync, payload, size))
            return iap2_core_fail(&l->core, IAP2_CORE_ERROR_CHANGED_SYN);
    }
    if (event_id == IAP2_CORE_SYN || event_id == IAP2_CORE_DATA_ACK)
        return append(l, ack,
                      (unsigned)iap2_core_encode_frame(ack, IAP2_LINK_ACK, l->core.tx_sequence,
                                                       l->core.rx_sequence, 0, NULL, 0));
    return 1;
}
static void finish_reply(struct cm_usb_link *l) {
    if (!l->core.waiting && !l->data_queued) {
        if (l->pending_size)
            cm_private_wipe(l->pending, sizeof(l->pending));
        l->pending_size = 0;
        l->retransmit_at = 0;
        if (l->core.reply_size && l->core.reply_offset == l->core.reply_size) {
            cm_private_wipe(l->core.reply, sizeof(l->core.reply));
            l->core.reply_size = l->core.reply_offset = l->core.reply_id = 0;
        }
        if (l->app_submitted && !l->core.reply_size) {
            l->completed_token = l->app_token;
            l->app_size = l->app_submitted = l->app_token = 0;
            cm_private_wipe(l->app_payload, sizeof(l->app_payload));
        }
    }
}
static int message(void *context, const unsigned char *p, unsigned n) {
    struct cm_usb_link *l = context;
    /* The core has validated the complete CSM and its TLVs before dispatch.
     * Retain field numbers only: rejection values may contain private identity. */
    if (iap2_core_read_u16(p + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET) ==
        IAP2_MSG_IDENTIFICATION_REJECTED) {
        unsigned at = IAP2_CONTROL_CSM_HEADER_BYTES, fields = 0;
        while (at < n) {
            if (fields < CM_USB_REJECTION_LOG_FIELD_LIMIT) {
                cp_log_printf("carplay_manager=usb_identification_rejected field=%u\n",
                              iap2_core_read_u16(p + at + IAP2_CONTROL_TLV_TAG_OFFSET));
            }
            ++fields;
            at += iap2_core_read_u16(p + at);
        }
        cp_log_printf("carplay_manager=usb_identification_rejected fields=%u\n", fields);
    }
    finish_reply(l); /* The containing frame may ACK our final reply fragment. */
    if (!iap2_core_handle_control_message(&l->core, p, n)) {
        return 0;
    }
    return !l->application_ready || !l->application_control ||
           l->application_control(l->application_context, p, n);
}
static int file_data(void *context, unsigned session, const unsigned char *p, unsigned n) {
    struct cm_usb_link *l = context;
    return !l->application_ready || !l->core.auth_success || !l->core.identify_accepted ||
           !l->application_file || l->application_file(l->application_context, session, p, n);
}
int cm_usb_application_queue(struct cm_usb_link *l, unsigned token, unsigned session,
                             const unsigned char *p, unsigned n) {
    if (!l->application_ready || !token || token <= l->last_app_token || l->app_size ||
        l->completed_token || !p || !n || n > sizeof(l->app_payload) || !l->core.auth_success ||
        !l->core.identify_accepted ||
        (session != IAP2_LINK_CONTROL_SESSION &&
         (!l->core.file_session_present || session != l->core.file_session))) {
        return 0;
    }
    if (session == IAP2_LINK_CONTROL_SESSION) {
        /* A graceful Stop is a batch of complete CSMs, as on the WLAN link.
         * Validate every member before admitting any bytes into the queue. */
        unsigned at = 0;
        while (at < n) {
            if (n - at < IAP2_CONTROL_CSM_HEADER_BYTES ||
                memcmp(p + at, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES)) {
                return 0;
            }
            unsigned size = iap2_core_read_u16(p + at + IAP2_CONTROL_CSM_LENGTH_OFFSET);
            if (size < IAP2_CONTROL_CSM_HEADER_BYTES || size > n - at ||
                !iap2_core_parameters_valid(p + at + IAP2_CONTROL_CSM_HEADER_BYTES,
                                            size - IAP2_CONTROL_CSM_HEADER_BYTES)) {
                return 0;
            }
            at += size;
        }
    }
    if (session != IAP2_LINK_CONTROL_SESSION && n != IAP2_FILE_HEADER_BYTES) {
        return 0;
    }
    memcpy(l->app_payload, p, n);
    l->last_app_token = l->app_token = token;
    l->app_session = session;
    l->app_size = n;
    return 1;
}
void cm_usb_link_init(struct cm_usb_link *l) {
    memset(l, 0, sizeof(*l));
    /* No CONTROL/AUTH: this milestone cannot consume or acknowledge a CSM
     * exchange and cannot claim an authenticated CarPlay session. */
    iap2_core_init(&l->core, IAP2_CORE_USB);
    append(l, iap2_detection_marker, sizeof(iap2_detection_marker));
}
int cm_usb_session_init(struct cm_usb_link *l, const unsigned char *identity, unsigned size) {
    cm_usb_link_init(l);
    if (!identity || size < IAP2_CONTROL_CSM_HEADER_BYTES || size > sizeof(l->core.identity) ||
        memcmp(identity, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES) ||
        iap2_core_read_u16(identity + IAP2_CONTROL_CSM_LENGTH_OFFSET) != size ||
        iap2_core_read_u16(identity + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET) !=
            IAP2_MSG_IDENTIFICATION_INFORMATION ||
        !iap2_core_parameters_valid(identity + IAP2_CONTROL_CSM_HEADER_BYTES,
                                    size - IAP2_CONTROL_CSM_HEADER_BYTES))
        return 0;
    l->session_mode = 1;
    l->core.profile |= IAP2_CORE_CONTROL | IAP2_CORE_AUTH;
    memcpy(l->core.identity, identity, size);
    l->core.identity_size = size;
    return 1;
}
static void readiness(struct cm_usb_link *l) {
    l->ready = l->core.detected && l->core.peer_syn && l->core.peer_ack;
    l->session_ready = l->session_mode && l->ready && l->core.identify_accepted &&
                       l->core.auth_success && !l->core.auth_failure && !l->core.auth_stop &&
                       !l->core.error && !l->core.backend_request && !l->core.reply_size &&
                       !l->core.waiting && !l->output_size && !l->failure;
}
void cm_usb_link_written(struct cm_usb_link *l, uint64_t now) {
    if (l->data_queued && l->core.waiting) {
        l->core.waiting_submitted = 1;
        l->retransmit_at =
            now + (l->core.peer_retransmit ? l->core.peer_retransmit : CM_USB_RETRANSMIT_MS);
    }
    l->data_queued = l->output_size = 0;
    finish_reply(l);
    readiness(l);
}
int cm_usb_auth_complete(struct cm_usb_link *l, unsigned kind, const unsigned char *p, unsigned n) {
    if (!l->session_mode || l->core.backend_request != kind)
        return 0;
    l->core.backend_request = 0;
    cm_private_wipe(l->core.challenge, sizeof(l->core.challenge));
    return iap2_core_complete_auth_backend(&l->core, kind, 1, p, n);
}
int cm_usb_link_feed(struct cm_usb_link *l, const unsigned char *p, unsigned n, uint64_t now) {
    struct iap2_core_adapter a = {event, l->session_mode ? message : NULL, l,
                                  l->session_mode ? file_data : NULL};
    unsigned detected = l->core.detected;
    if (!iap2_core_feed(&l->core, p, n, now, &a))
        return 0;
    if (!detected && l->core.detected)
        l->next_send = now + CM_USB_SYNC_RETRY_MS;
    finish_reply(l);
    readiness(l);
    return !l->core.auth_stop && !l->core.auth_failure;
}
int cm_usb_link_tick(struct cm_usb_link *l, uint64_t now) {
    if (l->failure || l->core.error || l->core.auth_stop || l->core.auth_failure)
        return 0;
    finish_reply(l);
    readiness(l);
    if (l->output_size)
        return 1;
    if (l->ready) {
        if (l->pending_size && l->core.waiting_submitted && now >= l->retransmit_at) {
            if (l->retries >= l->core.peer_retx) {
                l->failure = CM_USB_FAILURE_RETRY_EXHAUSTED;
                l->session_ready = 0;
                return 0;
            }
            l->retries++;
            l->data_queued = 1;
            return append(l, l->pending, l->pending_size);
        }
        if (l->session_mode && !l->core.waiting) {
            if (l->app_size && !l->app_submitted && !l->core.reply_size) {
                l->app_submitted = 1;
                if (l->app_session == IAP2_LINK_CONTROL_SESSION) {
                    memcpy(l->core.reply, l->app_payload, l->app_size);
                    l->core.reply_size = l->app_size;
                    l->core.reply_offset = 0;
                    l->core.reply_id =
                        iap2_core_read_u16(l->app_payload + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
                } else {
                    l->core.tx_sequence = (l->core.tx_sequence + 1u) & IAP2_LINK_SEQUENCE_MASK;
                    l->pending_size = (unsigned)iap2_core_encode_frame(
                        l->pending, IAP2_LINK_ACK, l->core.tx_sequence, l->core.rx_sequence,
                        l->app_session, l->app_payload, l->app_size);
                    if (l->core.peer_retx) {
                        l->core.waiting = 1;
                        l->core.waiting_submitted = 0;
                        l->core.waiting_sequence = l->core.tx_sequence;
                    }
                    l->data_queued = 1;
                    l->retries = 0;
                    return append(l, l->pending, l->pending_size);
                }
            }
            unsigned n = iap2_core_prepare_reply(&l->core, l->pending, sizeof(l->pending));
            if (n) {
                l->pending_size = n;
                l->data_queued = 1;
                l->retries = 0;
                return append(l, l->pending, n);
            }
        }
        return !l->core.error && !l->core.auth_stop;
    }
    if (now < l->next_send)
        return 1;
    l->next_send = now + (l->core.detected ? CM_USB_SYNC_RETRY_MS : CM_USB_MARKER_RETRY_MS);
    return l->core.detected ? synchronization(l)
                            : append(l, iap2_detection_marker, sizeof(iap2_detection_marker));
}
