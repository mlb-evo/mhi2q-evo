#ifndef IAP2_CORE_H
#define IAP2_CORE_H
/* Transport-independent iAP2 link/control/auth state. No I/O, clocks, allocation
 * or SDK ownership here. Each adapter serializes access and owns send buffers.
 * Profiles preserve the proven BT v1 stop-and-wait and network v1/v2 behavior;
 * internal errors use IAP2_CORE_ERROR_* and are not protocol message IDs. */
#include "iap2_messages.h"
#include "iap2_control_codec.h"
#include "iap2_file_transfer.h"
#include "iap2_core_errors.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define IAP2_CORE_FRAME 4096
#define IAP2_CORE_CSM 8202
#define IAP2_CORE_BT_CSM 4096
#define IAP2_CORE_LINK_HEADER_BYTES 9u
#define IAP2_CORE_DATA_OVERHEAD (IAP2_CORE_LINK_HEADER_BYTES + IAP2_LINK_TRAILER_BYTES)
#define IAP2_CORE_MIN_DATA_FRAME (IAP2_CORE_DATA_OVERHEAD + 1u)
#define IAP2_CORE_CONTROL 1u
#define IAP2_CORE_AUTH 2u
#define IAP2_CORE_NETWORK 4u
#define IAP2_CORE_WIRELESS 8u
/* Direct USB transport: control v2 and peer ackless negotiation are allowed;
 * negotiated file sessions are supported; network-only message semantics remain disabled. */
#define IAP2_CORE_USB 16u
struct iap2_core {
    unsigned char rx[IAP2_CORE_FRAME], csm[IAP2_CORE_CSM], previous[IAP2_CORE_FRAME];
    unsigned char identity[1024], reply[IAP2_CORE_CSM], challenge[20], peer_sync[256];
    unsigned profile, used, csm_used, previous_size, identity_size, reply_size, reply_offset,
        reply_id, sync_size;
    unsigned detected, peer_syn, peer_ack, syn_sent;
    unsigned file_session, file_session_present, previous_session;
    enum iap2_core_error error, auth_stop;
    unsigned peer_sequence, rx_sequence, tx_sequence, peer_window, peer_length, peer_retransmit,
        peer_acktime, peer_retx, version;
    unsigned control_packets, duplicate_packets, unhandled_data_packets;
    unsigned waiting, waiting_submitted, waiting_sequence, backend_request;
    /* Diagnostic metadata only; never retains control/auth payload bytes. */
    unsigned received_packets, last_packet_flags, last_packet_sequence, last_packet_ack;
    unsigned identify_requested, identify_sent, identify_accepted, certificate_sent, signature_sent,
        auth_success, auth_failure;
    unsigned certificate_requests, challenge_requests;
    uint64_t partial_at;
};
static const unsigned char iap2_detection_marker[6] = {255, 85, 2, 0, 238, 16};
static inline unsigned iap2_core_read_u16(const unsigned char *p) {
    return (unsigned)p[0] * 256 + p[1];
}
static inline unsigned char iap2_core_checksum(const unsigned char *p, size_t n) {
    unsigned sum = 0;
    while (n--)
        sum += *p++;
    return (unsigned char)(0 - sum);
}
static inline int iap2_core_network(const struct iap2_core *s) {
    return (s->profile & IAP2_CORE_NETWORK) != 0;
}
static inline unsigned iap2_core_control_capacity(const struct iap2_core *s) {
    return s->profile & (IAP2_CORE_NETWORK | IAP2_CORE_USB) ? IAP2_CORE_CSM : IAP2_CORE_BT_CSM;
}
static inline int iap2_core_fail(struct iap2_core *s, enum iap2_core_error error) {
    if (!s->error)
        s->error = error;
    return 0;
}
static inline int iap2_core_auth_fail(struct iap2_core *s, enum iap2_core_error error) {
    if (iap2_core_network(s))
        return iap2_core_fail(s, error);
    s->auth_stop = error;
    return 0;
}
static inline void iap2_core_init(struct iap2_core *s, unsigned profile) {
    memset(s, 0, sizeof(*s));
    s->profile = profile;
    s->tx_sequence = 99;
}
static inline int iap2_core_parameters_valid(const unsigned char *p, size_t n) {
    size_t at = 0;
    while (at < n) {
        unsigned k;
        if (n - at < 4 || (k = iap2_core_read_u16(p + at)) < 4 || k > n - at)
            return 0;
        at += k;
    }
    return 1;
}
static inline size_t iap2_core_encode_frame(unsigned char *t, unsigned ctl, unsigned seq,
                                            unsigned ack, unsigned session, const unsigned char *p,
                                            size_t n) {
    size_t len = n ? n + 10 : 9;
    t[0] = 255;
    t[1] = 90;
    t[2] = (unsigned char)(len >> 8);
    t[3] = (unsigned char)len;
    t[4] = (unsigned char)ctl;
    t[5] = (unsigned char)seq;
    t[6] = (unsigned char)ack;
    t[7] = (unsigned char)session;
    t[8] = iap2_core_checksum(t, 8);
    if (n) {
        if (t + 9 != p)
            memcpy(t + 9, p, n);
        t[len - 1] = iap2_core_checksum(t + 9, n);
    }
    return len;
}
static inline int iap2_core_queue_reply(struct iap2_core *s, unsigned id, const unsigned char *p,
                                        size_t n, int parameter) {
    unsigned h = parameter ? 10 : 6;
    if (s->reply_size || n > sizeof(s->reply) - h || (!p && n))
        return iap2_core_auth_fail(s, IAP2_CORE_ERROR_REPLY_UNAVAILABLE);
    s->reply[0] = s->reply[1] = '@';
    s->reply[2] = (unsigned char)((n + h) >> 8);
    s->reply[3] = (unsigned char)(n + h);
    s->reply[4] = (unsigned char)(id >> 8);
    s->reply[5] = (unsigned char)id;
    if (parameter) {
        s->reply[6] = (unsigned char)((n + 4) >> 8);
        s->reply[7] = (unsigned char)(n + 4);
        s->reply[8] = s->reply[9] = 0;
    }
    if (n)
        memcpy(s->reply + h, p, n);
    s->reply_size = (unsigned)n + h;
    s->reply_offset = 0;
    s->reply_id = id;
    return 1;
}
/* Dispatch a complete, parser-validated control-session message. Application
 * updates without a core consumer are accepted without changing auth state. */
static inline int iap2_core_handle_control_message(struct iap2_core *s, const unsigned char *m,
                                                   unsigned n) {
    unsigned id = iap2_core_read_u16(m + 4);
    int network = iap2_core_network(s);
    if ((network || (s->profile & (IAP2_CORE_WIRELESS | IAP2_CORE_USB))) &&
        (id == IAP2_MSG_IDENTIFICATION_REJECTED || id == IAP2_MSG_AUTHENTICATION_FAILED)) {
        s->auth_failure = id;
        return network ? iap2_core_fail(s, id == IAP2_MSG_IDENTIFICATION_REJECTED
                                               ? IAP2_CORE_ERROR_IDENTIFICATION_REJECTED
                                               : IAP2_CORE_ERROR_AUTHENTICATION_REJECTED)
                       : 1;
    }
    if (s->auth_stop || s->auth_failure || (!network && s->auth_success && s->identify_accepted))
        return 1;
    switch (id) {
    case IAP2_MSG_START_IDENTIFICATION:
        if (n != 6 || (network ? s->identify_requested++ : s->identify_sent) ||
            s->identity_size < 6 || (!network && (s->reply_size || s->backend_request)))
            return iap2_core_auth_fail(s, IAP2_CORE_ERROR_INVALID_IDENTIFICATION_REQUEST);
        return iap2_core_queue_reply(s, IAP2_MSG_IDENTIFICATION_INFORMATION, s->identity + 6,
                                     s->identity_size - 6, 0);
    case IAP2_MSG_IDENTIFICATION_ACCEPTED:
        if (n != 6 || !s->identify_sent || (network ? s->identify_accepted : s->waiting))
            return iap2_core_auth_fail(s, IAP2_CORE_ERROR_INVALID_IDENTIFICATION_ACCEPTANCE);
        s->identify_accepted = 1;
        break;
    case IAP2_MSG_IDENTIFICATION_REJECTED:
        s->auth_failure = id;
        break;
    case IAP2_MSG_REQUEST_AUTHENTICATION_CERTIFICATE:
        if (n != 6 || s->certificate_requests++ || s->backend_request || s->reply_size)
            return iap2_core_auth_fail(s, IAP2_CORE_ERROR_INVALID_CERTIFICATE_REQUEST);
        s->backend_request = 1;
        break;
    case IAP2_MSG_REQUEST_AUTHENTICATION_CHALLENGE_RESPONSE:
        if (n != 30 || iap2_core_read_u16(m + 6) != 24 || iap2_core_read_u16(m + 8) ||
            !s->certificate_sent || (!network && s->waiting) || s->challenge_requests++ ||
            s->backend_request || s->reply_size)
            return iap2_core_auth_fail(s, IAP2_CORE_ERROR_INVALID_CHALLENGE_REQUEST);
        memcpy(s->challenge, m + 10, 20);
        s->backend_request = 2;
        break;
    case IAP2_MSG_AUTHENTICATION_FAILED:
        s->auth_failure = id;
        break;
    case IAP2_MSG_AUTHENTICATION_SUCCEEDED:
        if (n != 6 || !s->signature_sent || (network ? s->auth_success : s->waiting))
            return iap2_core_auth_fail(s, IAP2_CORE_ERROR_INVALID_AUTHENTICATION_SUCCESS);
        s->auth_success = 1;
        break;
    case IAP2_MSG_NOW_PLAYING_UPDATE:
    case IAP2_MSG_ROUTE_GUIDANCE_UPDATE:
    case IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE:
    case IAP2_MSG_POWER_UPDATE:
    case IAP2_MSG_COMMUNICATIONS_UPDATE:
    case IAP2_MSG_CALL_STATE_UPDATE:
        /* Subscription updates belong to application consumers, not the
         * Identification/MFi state machine. No consumer is installed here. */
        break;
    default:
        if (!network)
            return iap2_core_auth_fail(s, IAP2_CORE_ERROR_UNEXPECTED_AUTH_MESSAGE);
        /* Unsupported network messages retain nonfatal handling without a
         * lifetime quota. Framing/TLV validation remains in the core parser. */
        break;
    }
    return 1;
}
/* kind is captured by the adapter before it releases its backend request. */
static inline int iap2_core_complete_auth_backend(struct iap2_core *s, unsigned kind, int ok,
                                                  const unsigned char *p, size_t n) {
    if (!iap2_core_network(s) && (s->auth_stop || s->auth_failure || s->auth_success))
        return 1;
    if (!ok || !p || !n || (kind != 1 && kind != 2) || n > (kind == 1 ? 8192u : 1024u))
        return iap2_core_auth_fail(s, IAP2_CORE_ERROR_AUTH_BACKEND);
    return iap2_core_queue_reply(s,
                                 kind == 1 ? IAP2_MSG_AUTHENTICATION_CERTIFICATE
                                           : IAP2_MSG_AUTHENTICATION_CHALLENGE_RESPONSE,
                                 p, n, 1);
}
/* The adapter supplies a frame-size limit, stores the returned bytes, and then
 * explicitly marks BT submission. Network offering to the event sender is its
 * submission boundary. Only adapters decide when to release reply storage. */
static inline unsigned iap2_core_prepare_reply(struct iap2_core *s, unsigned char *out,
                                               unsigned cap) {
    unsigned n, limit;
    if (!s->reply_size || s->reply_offset >= s->reply_size || s->waiting || s->auth_stop ||
        s->auth_failure || s->error)
        return 0;
    if (s->peer_length < IAP2_CORE_MIN_DATA_FRAME || cap < IAP2_CORE_MIN_DATA_FRAME) {
        iap2_core_auth_fail(s, IAP2_CORE_ERROR_FRAME_CAPACITY);
        return 0;
    }
    limit = s->peer_length < cap ? s->peer_length : cap;
    n = s->reply_size - s->reply_offset;
    if (n > limit - IAP2_CORE_DATA_OVERHEAD)
        n = limit - IAP2_CORE_DATA_OVERHEAD;
    s->tx_sequence = (s->tx_sequence + 1) & IAP2_LINK_SEQUENCE_MASK;
    iap2_core_encode_frame(out, IAP2_LINK_ACK, s->tx_sequence, s->rx_sequence,
                           IAP2_LINK_CONTROL_SESSION, s->reply + s->reply_offset, n);
    s->reply_offset += n;
    if (!(s->profile & (IAP2_CORE_NETWORK | IAP2_CORE_USB)) || s->peer_retx) {
        s->waiting = 1;
        s->waiting_submitted = iap2_core_network(s);
        s->waiting_sequence = s->tx_sequence;
    }
    if (s->reply_offset == s->reply_size) {
        if (s->reply_id == IAP2_MSG_IDENTIFICATION_INFORMATION)
            s->identify_sent = 1;
        if (s->reply_id == IAP2_MSG_AUTHENTICATION_CERTIFICATE)
            s->certificate_sent = 1;
        if (s->reply_id == IAP2_MSG_AUTHENTICATION_CHALLENGE_RESPONSE)
            s->signature_sent = 1;
    }
    return n + IAP2_CORE_DATA_OVERHEAD;
}
enum iap2_core_event { IAP2_CORE_DETECTED, IAP2_CORE_SYN, IAP2_CORE_DATA_ACK };
struct iap2_core_adapter {
    int (*event)(void *, enum iap2_core_event, int first);
    int (*message)(void *, const unsigned char *, unsigned);
    void *context;
    int (*file_data)(void *, unsigned session, const unsigned char *, unsigned);
};
static inline int iap2_core_event_call(const struct iap2_core_adapter *a,
                                       enum iap2_core_event event, int first) {
    return !a->event || a->event(a->context, event, first);
}
static inline int iap2_core_consume(struct iap2_core *s, const unsigned char *p, unsigned n,
                                    const struct iap2_core_adapter *a) {
    unsigned capacity = iap2_core_control_capacity(s);
    if (n > capacity - s->csm_used)
        return iap2_core_fail(s, IAP2_CORE_ERROR_CONTROL_OVERFLOW);
    if (n)
        memcpy(s->csm + s->csm_used, p, n);
    s->csm_used += n;
    while (s->csm_used >= IAP2_CONTROL_CSM_HEADER_BYTES) {
        unsigned len = iap2_core_read_u16(s->csm + IAP2_CONTROL_CSM_LENGTH_OFFSET);
        if (memcmp(s->csm, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES)) {
            return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_CONTROL_MARKER);
        }
        if (len < IAP2_CONTROL_CSM_HEADER_BYTES || len > capacity) {
            return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_CONTROL_LENGTH);
        }
        if (s->csm_used < len)
            break;
        /* HTTP completion can race a reply; defer it until storage is free. */
        if (iap2_core_network(s) && (s->reply_size || s->backend_request))
            break;
        if (!iap2_core_parameters_valid(s->csm + IAP2_CONTROL_CSM_HEADER_BYTES,
                                        len - IAP2_CONTROL_CSM_HEADER_BYTES)) {
            return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_PARAMETERS);
        }
        if (a->message && !a->message(a->context, s->csm, len))
            return 0;
        s->csm_used -= len;
        memmove(s->csm, s->csm + len, s->csm_used);
    }
    return 1;
}
static inline int iap2_core_handle_packet(struct iap2_core *s, const unsigned char *p, unsigned n,
                                          const struct iap2_core_adapter *a) {
    unsigned ctl = p[IAP2_LINK_FLAGS_OFFSET], seq = p[IAP2_LINK_SEQUENCE_OFFSET],
             ack = p[IAP2_LINK_ACK_OFFSET];
    const unsigned char *payload = p + IAP2_CORE_LINK_HEADER_BYTES;
    unsigned payload_size = n > IAP2_CORE_LINK_HEADER_BYTES
                                ? n - IAP2_CORE_LINK_HEADER_BYTES - IAP2_LINK_TRAILER_BYTES
                                : 0;
    int network = iap2_core_network(s);
    if (ctl & IAP2_LINK_RST)
        return iap2_core_fail(s, IAP2_CORE_ERROR_PEER_RESET);
    if (ctl != IAP2_LINK_SYN && ctl != (IAP2_LINK_SYN | IAP2_LINK_ACK) && ctl != IAP2_LINK_ACK)
        return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_LINK_FLAGS);
    s->received_packets++;
    s->last_packet_flags = ctl;
    s->last_packet_sequence = seq;
    s->last_packet_ack = ack;
    if (s->waiting && s->waiting_submitted && (ctl & IAP2_LINK_ACK) && ack == s->waiting_sequence)
        s->waiting = 0;
    if (ctl & IAP2_LINK_SYN) {
        unsigned i, found = 0, version = 0;
        int first = !s->peer_syn;
        if (n < IAP2_CORE_LINK_HEADER_BYTES + IAP2_LINK_SYNC_SESSION_OFFSET +
                    IAP2_LINK_SESSION_BYTES + IAP2_LINK_TRAILER_BYTES ||
            (network && n > 256) ||
            (payload_size - IAP2_LINK_SYNC_SESSION_OFFSET) % IAP2_LINK_SESSION_BYTES ||
            p[IAP2_LINK_SESSION_OFFSET] || payload[0] != IAP2_LINK_SYNC_VERSION ||
            !payload[IAP2_LINK_SYNC_WINDOW_OFFSET] ||
            iap2_core_read_u16(payload + IAP2_LINK_SYNC_LENGTH_OFFSET) <
                IAP2_CORE_LINK_HEADER_BYTES + IAP2_LINK_SYNC_SESSION_OFFSET +
                    IAP2_LINK_SESSION_BYTES + IAP2_LINK_TRAILER_BYTES)
            return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_SYN);
        unsigned file_found = 0, file_session = 0;
        for (i = IAP2_CORE_LINK_HEADER_BYTES + IAP2_LINK_SYNC_SESSION_OFFSET;
             i + IAP2_LINK_SESSION_BYTES < n; i += IAP2_LINK_SESSION_BYTES) {
            if (p[i] == IAP2_LINK_CONTROL_SESSION && p[i + 1] == IAP2_LINK_CONTROL_TYPE &&
                (network || (s->profile & IAP2_CORE_USB) ||
                 p[i + 2] == IAP2_LINK_CONTROL_VERSION_1)) {
                found++;
                version = p[i + 2];
            }
            if ((network || (s->profile & IAP2_CORE_USB)) && p[i + 1] == IAP2_LINK_FILE_TYPE &&
                p[i + 2] == IAP2_LINK_FILE_VERSION) {
                file_found++;
                file_session = p[i];
            }
        }
        if (file_found > 1 ||
            (file_found && (!file_session || file_session == IAP2_LINK_CONTROL_SESSION)))
            return iap2_core_fail(s, IAP2_CORE_ERROR_UNSUPPORTED_CONTROL_SESSION);
        if (found != 1 || (version != IAP2_LINK_CONTROL_VERSION_1 &&
                           ((!network && !(s->profile & IAP2_CORE_USB)) ||
                            version != IAP2_LINK_CONTROL_VERSION_2)))
            return iap2_core_fail(s, IAP2_CORE_ERROR_UNSUPPORTED_CONTROL_SESSION);
        if (s->peer_syn) {
            if (seq != (network ? s->rx_sequence : s->peer_sequence) ||
                (network &&
                 (s->sync_size != payload_size || memcmp(s->peer_sync, payload, payload_size))))
                return iap2_core_fail(s, IAP2_CORE_ERROR_CHANGED_SYN);
        } else {
            s->peer_syn = 1;
            s->peer_sequence = s->rx_sequence = seq;
            s->version = version;
            s->file_session = file_session;
            s->file_session_present = file_found;
            s->peer_window = payload[IAP2_LINK_SYNC_WINDOW_OFFSET];
            s->peer_length = iap2_core_read_u16(payload + IAP2_LINK_SYNC_LENGTH_OFFSET);
            s->peer_retransmit = iap2_core_read_u16(payload + IAP2_LINK_SYNC_RETRANSMIT_OFFSET);
            s->peer_acktime = iap2_core_read_u16(payload + IAP2_LINK_SYNC_ACKTIME_OFFSET);
            s->peer_retx = payload[IAP2_LINK_SYNC_RETX_OFFSET];
            if (network) {
                s->sync_size = payload_size;
                memcpy(s->peer_sync, payload, payload_size);
            }
        }
        if (!iap2_core_event_call(a, IAP2_CORE_SYN, first))
            return 0;
    }
    if ((!network || s->peer_syn) && s->syn_sent && (ctl & IAP2_LINK_ACK) &&
        ack == IAP2_LINK_INITIAL_SEQUENCE)
        s->peer_ack = 1;
    if (!(ctl & IAP2_LINK_SYN) && n > IAP2_CORE_LINK_HEADER_BYTES) {
        if (!s->peer_syn)
            return iap2_core_fail(s, IAP2_CORE_ERROR_DATA_BEFORE_SYN);
        if (!(s->profile & IAP2_CORE_CONTROL)) {
            s->unhandled_data_packets++;
            return 1;
        }
        int file = (network || (s->profile & IAP2_CORE_USB)) && s->file_session_present &&
                   p[IAP2_LINK_SESSION_OFFSET] == s->file_session;
        if (!s->peer_ack || (p[IAP2_LINK_SESSION_OFFSET] != IAP2_LINK_CONTROL_SESSION && !file))
            return iap2_core_fail(s, IAP2_CORE_ERROR_CONTROL_NOT_READY);
        if (seq == ((s->rx_sequence + 1) & IAP2_LINK_SEQUENCE_MASK)) {
            /* Duplicate storage and sequence are committed only for this frame. */
            if (!file && payload_size > iap2_core_control_capacity(s) - s->csm_used) {
                return iap2_core_fail(s, IAP2_CORE_ERROR_CONTROL_OVERFLOW);
            }
            memcpy(s->previous, payload, payload_size);
            s->previous_size = payload_size;
            s->previous_session = p[IAP2_LINK_SESSION_OFFSET];
            s->rx_sequence = seq;
            if (file) {
                if (a->file_data &&
                    !a->file_data(a->context, p[IAP2_LINK_SESSION_OFFSET], payload, payload_size))
                    return 0;
            } else {
                s->control_packets++;
                if (!iap2_core_consume(s, payload, payload_size, a))
                    return 0;
            }
        } else if (seq == s->rx_sequence && s->previous_session == p[IAP2_LINK_SESSION_OFFSET] &&
                   s->previous_size == payload_size && !memcmp(s->previous, payload, payload_size))
            s->duplicate_packets++;
        else
            return iap2_core_fail(s, seq == s->rx_sequence ? IAP2_CORE_ERROR_CHANGED_DUPLICATE
                                                           : IAP2_CORE_ERROR_SEQUENCE_GAP);
        if (!iap2_core_event_call(a, IAP2_CORE_DATA_ACK, 0))
            return 0;
    }
    return 1;
}
static inline int iap2_core_feed(struct iap2_core *s, const unsigned char *p, size_t n,
                                 uint64_t now, const struct iap2_core_adapter *a) {
    if (s->error)
        return 0;
    if (!p && n)
        return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_INPUT);
    while (n) {
        size_t take = sizeof(s->rx) - s->used;
        if (!take)
            return iap2_core_fail(s, IAP2_CORE_ERROR_RX_OVERFLOW);
        if (take > n)
            take = n;
        if (!s->used && !s->csm_used)
            s->partial_at = now;
        memcpy(s->rx + s->used, p, take);
        s->used += (unsigned)take;
        p += take;
        n -= take;
        while (s->used) {
            unsigned len;
            if (s->rx[0] != 255)
                return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_FRAME_PREFIX);
            if (s->used < 2)
                break;
            if (s->rx[1] == 85) {
                int first = !s->detected;
                if (s->used < 6)
                    break;
                if (memcmp(s->rx, iap2_detection_marker, 6))
                    return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_DETECTION);
                s->detected = 1;
                len = 6;
                if (!iap2_core_event_call(a, IAP2_CORE_DETECTED, first))
                    return 0;
            } else {
                if (!s->detected || s->rx[1] != 90)
                    return iap2_core_fail(s, IAP2_CORE_ERROR_UNEXPECTED_FRAME);
                if (s->used < 9)
                    break;
                len = iap2_core_read_u16(s->rx + 2);
                if (len < 9 || len == 10 || len > sizeof(s->rx) || iap2_core_checksum(s->rx, 9))
                    return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_FRAME_HEADER);
                if (s->used < len)
                    break;
                if (len > 9 && iap2_core_checksum(s->rx + 9, len - 9))
                    return iap2_core_fail(s, IAP2_CORE_ERROR_INVALID_PAYLOAD_CHECKSUM);
                if (!iap2_core_handle_packet(s, s->rx, len, a))
                    return 0;
            }
            s->used -= len;
            memmove(s->rx, s->rx + len, s->used);
            if (!s->csm_used)
                s->partial_at = now;
        }
    }
    return 1;
}
#endif
