/* BT adapter: bounded immutable SDK send slots and application dispatch.
 * All link parsing, sequence and authentication state lives in iap2_core. */
#ifndef IAP2_BT_LINK_H
#define IAP2_BT_LINK_H
#include "iap2_core.h"
/* Internal diagnostics; explicit values preserve existing logs, not wire codes. */
enum iap2_bt_error {
    IAP2_BT_ERROR_NONE = 0,
    IAP2_BT_ERROR_ACK_SLOT_LIMIT = 31,
    IAP2_BT_ERROR_TX_SLOT_LIMIT = 42,
    IAP2_BT_ERROR_CONTROL_APPLICATION = 43,
    IAP2_BT_ERROR_WIRELESS_UNAVAILABLE = 44
};

static inline const char *iap2_bt_error_name(enum iap2_bt_error error) {
    switch (error) {
    case IAP2_BT_ERROR_NONE:
        return "IC_ERROR_NONE";
    case IAP2_BT_ERROR_ACK_SLOT_LIMIT:
        return "IC_ERROR_ACK_SLOT_LIMIT";
    case IAP2_BT_ERROR_TX_SLOT_LIMIT:
        return "IC_ERROR_TX_SLOT_LIMIT";
    case IAP2_BT_ERROR_CONTROL_APPLICATION:
        return "IC_ERROR_CONTROL_APPLICATION";
    case IAP2_BT_ERROR_WIRELESS_UNAVAILABLE:
        return "IC_ERROR_WIRELESS_UNAVAILABLE";
    default:
        return "IC_ERROR_UNKNOWN";
    }
}

#define IAP2_BT_LINK_RX IAP2_CORE_FRAME
#define IAP2_BT_LINK_TX 128
#define IAP2_BT_LINK_TX_BYTES 250
struct iap2_bt_link {
    struct iap2_core core;
    void (*application_message)(struct iap2_bt_link *, unsigned, const unsigned char *, unsigned);
    enum iap2_bt_error error;
    enum iap2_bt_error auth_stop;
    unsigned char tx[IAP2_BT_LINK_TX][IAP2_BT_LINK_TX_BYTES];
    unsigned tx_size[IAP2_BT_LINK_TX], ack_ready;
    unsigned ack_slots;
    unsigned next_slot, backend_error;
    unsigned reject_count, reject_invalid, reject_tags[32];
};
static inline unsigned iap2_bt_link_error_code(const struct iap2_bt_link *p) {
    return p->core.error ? (unsigned)p->core.error : (unsigned)p->error;
}
static inline unsigned iap2_bt_link_auth_stop_code(const struct iap2_bt_link *p) {
    return p->core.auth_stop ? (unsigned)p->core.auth_stop : (unsigned)p->auth_stop;
}
static inline const char *iap2_bt_link_failure_name(const struct iap2_bt_link *p) {
    return p->core.error ? iap2_core_error_name(p->core.error) : iap2_bt_error_name(p->error);
}
static inline const char *iap2_bt_link_auth_stop_name(const struct iap2_bt_link *p) {
    return p->core.auth_stop ? iap2_core_error_name(p->core.auth_stop)
                             : iap2_bt_error_name(p->auth_stop);
}
static inline int iap2_bt_link_fail(struct iap2_bt_link *p, enum iap2_bt_error error) {
    if (!iap2_bt_link_error_code(p)) {
        p->error = error;
    }
    return 0;
}
static inline void iap2_bt_link_stop_auth(struct iap2_bt_link *p, enum iap2_bt_error error) {
    if (!iap2_bt_link_auth_stop_code(p)) {
        p->auth_stop = error;
    }
}
#define iap2_bt_detection_marker iap2_detection_marker
static inline unsigned iap2_bt_link_read_u16(const unsigned char *p) {
    return iap2_core_read_u16(p);
}
static inline unsigned char iap2_bt_link_checksum(const unsigned char *p, unsigned n) {
    return iap2_core_checksum(p, n);
}
/* Legacy test/adapter API: body has already been copied to p+9. */
static inline void iap2_bt_link_encode_fixture_frame(unsigned char *p, unsigned n, unsigned ctl,
                                                     unsigned ack) {
    (void)iap2_core_encode_frame(p, ctl, 99, ack, 0, n > 9 ? p + 9 : NULL, n > 9 ? n - 10 : 0);
}
static inline void iap2_bt_link_init(struct iap2_bt_link *p) {
    unsigned profile = 0;
    memset(p, 0, sizeof(*p));
    profile |= IAP2_CORE_CONTROL;
    profile |= IAP2_CORE_AUTH;
    p->next_slot = 3;
    profile |= IAP2_CORE_WIRELESS;
    iap2_core_init(&p->core, profile);
    memcpy(p->tx[0], iap2_detection_marker, 6);
    p->tx_size[0] = 6;
}
#include "iap2_bt_auth.h"
static int iap2_bt_link_on_event(void *context, enum iap2_core_event event, int first) {
    struct iap2_bt_link *p = context;
    if (event == IAP2_CORE_DETECTED && first) {
        static const unsigned char sync[13] = {1, 1, 0x10, 0, 0x0f, 0xa0, 1, 0xf4, 1, 1, 10, 0, 1};
        p->tx_size[1] =
            (unsigned)iap2_core_encode_frame(p->tx[1], 0x80, 99, 0, 0, sync, sizeof(sync));
    } else if (event == IAP2_CORE_SYN && first) {
        p->tx_size[2] =
            (unsigned)iap2_core_encode_frame(p->tx[2], 0x40, 99, p->core.peer_sequence, 0, NULL, 0);
        p->ack_ready = 1;
    } else if (event == IAP2_CORE_DATA_ACK) {
        unsigned slot, seq = 99;
        if (p->next_slot == IAP2_BT_LINK_TX) {
            return iap2_bt_link_fail(p, IAP2_BT_ERROR_ACK_SLOT_LIMIT);
        }
        slot = p->next_slot++;
        p->ack_slots++;
        seq = p->core.tx_sequence;
        p->tx_size[slot] = (unsigned)iap2_core_encode_frame(p->tx[slot], 0x40, seq,
                                                            p->core.rx_sequence, 0, NULL, 0);
    }
    return 1;
}
static int iap2_bt_link_on_message(void *context, const unsigned char *m, unsigned n) {
    struct iap2_bt_link *p = context;
    iap2_bt_auth_handle_message(p, m, n);
    return !iap2_bt_link_auth_stop_code(p);
}
static inline void iap2_bt_link_feed(struct iap2_bt_link *p, const unsigned char *data,
                                     unsigned n) {
    struct iap2_core_adapter a = {iap2_bt_link_on_event, NULL, p, NULL};
    if (iap2_bt_link_error_code(p) || iap2_bt_link_auth_stop_code(p)) {
        return;
    }
    a.message = iap2_bt_link_on_message;
    (void)iap2_core_feed(&p->core, data, n, 0, &a);
}
#endif
