#include "iap2_carplay_control.h"
#include "../utf8.h"
#include <string.h>
struct iap2_carplay_field {
    const unsigned char *p;
    size_t n;
};
#define IAP2_CARPLAY_PENDING_WIFI_LIMIT 7u
static unsigned iap2_carplay_read_u16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}
static int iap2_carplay_parse_fields(const unsigned char *p, size_t n,
                                     struct iap2_carplay_field out[IAP2_CONTROL_PARSE_FIELDS]) {
    size_t at = 0;
    memset(out, 0, IAP2_CONTROL_PARSE_FIELDS * sizeof(*out));
    while (at < n) {
        unsigned size, tag;
        if (n - at < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        size = iap2_carplay_read_u16(p + at);
        tag = iap2_carplay_read_u16(p + at + sizeof(uint16_t));
        if (size < IAP2_CONTROL_TLV_HEADER_BYTES || size > n - at ||
            tag >= IAP2_CONTROL_PARSE_FIELDS || out[tag].p)
            return 0;
        out[tag].p = p + at + IAP2_CONTROL_TLV_HEADER_BYTES;
        out[tag].n = size - IAP2_CONTROL_TLV_HEADER_BYTES;
        at += size;
    }
    return 1;
}
static int iap2_carplay_string_valid(struct iap2_carplay_field f) {
    return f.p && f.n > sizeof(unsigned char) && f.n <= IAP2_CONTROL_STRING_MAX_BYTES &&
           f.p[f.n - 1] == 0 && !memchr(f.p, 0, f.n - 1);
}
void iap2_carplay_receive(struct iap2_carplay_state *s, unsigned id, const unsigned char *p,
                          size_t n) {
    struct iap2_carplay_field f[IAP2_CONTROL_PARSE_FIELDS], group[IAP2_CONTROL_PARSE_FIELDS];
    if (s->error || s->finishing)
        return;
    if (id != IAP2_CONTROL_WIFI_REQUEST && id != IAP2_CONTROL_CARPLAY_AVAILABILITY &&
        id != IAP2_CONTROL_WIRELESS_AVAILABILITY && id != IAP2_CONTROL_TRANSPORT_NOTIFICATION)
        return;
    if (!iap2_carplay_parse_fields(p, n, f))
        goto bad;
    if (id == IAP2_CONTROL_WIRELESS_AVAILABILITY) {
        if (!f[IAP2_CONTROL_WIRELESS_AVAILABLE].p ||
            f[IAP2_CONTROL_WIRELESS_AVAILABLE].n != sizeof(unsigned char) ||
            f[IAP2_CONTROL_WIRELESS_AVAILABLE].p[0] > IAP2_CONTROL_TRUE)
            goto bad;
        s->wireless_seen = 1;
        s->unavailable = !f[IAP2_CONTROL_WIRELESS_AVAILABLE].p[0];
        if (s->unavailable)
            s->pending_wifi = s->pending_start = 0;
        return;
    }
    if (id == IAP2_CONTROL_CARPLAY_AVAILABILITY) {
        if (!f[IAP2_CONTROL_AVAILABILITY_WIRELESS_GROUP].p)
            return;
        if (!iap2_carplay_parse_fields(f[IAP2_CONTROL_AVAILABILITY_WIRELESS_GROUP].p,
                                       f[IAP2_CONTROL_AVAILABILITY_WIRELESS_GROUP].n, group))
            goto bad;
        if (group[IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER].p &&
            (!iap2_carplay_string_valid(group[IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER]) ||
             !wcp_utf8_valid(group[IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER].p,
                             group[IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER].n - 1)))
            goto bad;
        if (!group[IAP2_CONTROL_CARPLAY_AVAILABLE].p)
            return;
        if (group[IAP2_CONTROL_CARPLAY_AVAILABLE].n != sizeof(unsigned char) ||
            group[IAP2_CONTROL_CARPLAY_AVAILABLE].p[0] > IAP2_CONTROL_TRUE)
            goto bad;
        s->carplay_seen = 1;
        s->carplay_available = group[IAP2_CONTROL_CARPLAY_AVAILABLE].p[0];
        if (!group[IAP2_CONTROL_CARPLAY_AVAILABLE].p[0]) {
            s->pending_start = 0;
            return;
        }
        if (!s->starts && !s->unavailable)
            s->pending_start = 1;
        return;
    }
    if (id == IAP2_CONTROL_TRANSPORT_NOTIFICATION) {
        char phone[WCC_ID_HEX_BYTES + 1] = {0};
        struct iap2_carplay_field usb = f[IAP2_CONTROL_TRANSPORT_USB];
        if ((!f[IAP2_CONTROL_TRANSPORT_BLUETOOTH].p && !f[IAP2_CONTROL_TRANSPORT_USB].p) ||
            (f[IAP2_CONTROL_TRANSPORT_BLUETOOTH].p &&
             !iap2_carplay_string_valid(f[IAP2_CONTROL_TRANSPORT_BLUETOOTH])) ||
            (f[IAP2_CONTROL_TRANSPORT_USB].p &&
             !iap2_carplay_string_valid(f[IAP2_CONTROL_TRANSPORT_USB])))
            goto bad;
        if (f[IAP2_CONTROL_TRANSPORT_BLUETOOTH].p) {
            struct iap2_carplay_field bt = f[IAP2_CONTROL_TRANSPORT_BLUETOOTH];
            if (wcc_normalize_id(bt.p, bt.n - 1, phone)) {
                if (s->phone_id[0] && strcmp(s->phone_id, phone))
                    goto bad;
            }
        }
        if (usb.p && s->usb_transport_id_size &&
            (s->usb_transport_id_size != usb.n - 1 ||
             memcmp(s->usb_transport_id, usb.p, usb.n - 1)))
            goto bad;
        /* Commit both fields only after all epoch-consistency checks pass. */
        if (phone[0])
            memcpy(s->phone_id, phone, sizeof(phone));
        if (usb.p) {
            memcpy(s->usb_transport_id, usb.p, usb.n);
            s->usb_transport_id_size = usb.n - 1;
        }
        s->transport = 1;
    }
    if (!s->unavailable && s->pending_wifi < IAP2_CARPLAY_PENDING_WIFI_LIMIT)
        s->pending_wifi++;
    return;
bad:
    s->error = 1;
    s->pending_wifi = s->pending_start = 0;
}
void iap2_carplay_finish(struct iap2_carplay_state *s) {
    s->finishing = 1;
    s->pending_wifi = s->pending_start = 0;
}
size_t iap2_carplay_next_gated(struct iap2_carplay_state *s, int authorized, int ready,
                               int start_ready, const struct iap2_control_endpoint *ep,
                               unsigned char *out, size_t cap) {
    size_t n;
    if (!authorized || !ready || s->error)
        return 0;
    if (s->finishing || s->unavailable)
        return 0;
    if (start_ready && s->pending_start && !s->starts) {
        n = iap2_control_encode(IAP2_CONTROL_CARPLAY_START, ep, out, cap);
        if (n) {
            s->starts++;
            s->pending_start = 0;
        }
        return n;
    }
    while (s->pending_wifi) {
        unsigned *count = s->transport ? &s->post_wifi : &s->pre_wifi;
        unsigned max = s->transport ? 2 : 5;
        s->pending_wifi--;
        if (*count >= max)
            continue;
        n = iap2_control_encode(IAP2_CONTROL_WIFI_RESPONSE, ep, out, cap);
        if (n)
            (*count)++;
        return n;
    }
    return 0;
}


void iap2_carplay_restart(struct iap2_carplay_state *s) {
    s->starts = 0;
    s->pending_start =
        s->carplay_seen && s->carplay_available && !s->unavailable && !s->finishing && !s->error;
}
