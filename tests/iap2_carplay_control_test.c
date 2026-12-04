#include "../src/common/iap2/iap2_carplay_control.h"
#include "../src/carplay_manager/iap2/iap2_subscriptions.h"
#include "../src/common/carplay_usb_target.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#define T(s)                                                                                       \
    { (const unsigned char *)(s), sizeof(s) - 1 }
static struct iap2_control_endpoint ep = {T("test"),
                                          T("secret123"),
                                          T("02:00:00:00:00:01"),
                                          T("public"),
                                          T("210.81"),
                                          {T("192.0.2.1")},
                                          1,
                                          1,
                                          7000};
int main(void) {
    struct iap2_carplay_state s = {0};
    unsigned char out[1024];
    {
        /* Field 1 is a Bluetooth identifier, not a display name. */
        const unsigned char available_id[] = {0,   26,  0,   1,   0,   5,   0,   0,   1,
                                              0,   17,  0,   1,   '0', '1', '0', '2', '0',
                                              '3', '0', '4', '0', '5', '0', '6', 0};
        struct iap2_carplay_state peer = {0};
        iap2_carplay_receive(&peer, 0x4300, available_id, sizeof(available_id));
        assert(!peer.error && peer.carplay_available);
    }
    unsigned i;
    const unsigned ids[] = {0x5000, 0xae00, 0x4157, 0x4154, 0x5200, 0x4170};
    const unsigned char start[] = {0, 9, 0, 1, 0, 5, 0, 0, 1}, unavailable[] = {0, 5, 0, 0, 0};
    const unsigned char duplicate[] = {0, 5, 0, 0, 1, 0, 5, 0, 0, 1},
                        transport[] = {0, 6, 0, 0, 'x', 0};
    /* Independent wire IDs: six subscriptions, lists after route guidance. */
    for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        assert(iap2_carplay_subscription(i, out, sizeof(out)));
        assert(((unsigned)out[4] * 256 + out[5]) == ids[i]);
    }
    assert(!iap2_carplay_subscription(i, out, sizeof(out)));
    {
        /* Component 0x0010, then source name / supports-RG / exit-info requests. */
        const unsigned char rgi_start[] = {0x40, 0x40, 0, 24, 0x52, 0, 0, 6, 0, 0, 0, 0x10,
                                           0,    4,    0, 1,  0,    4, 0, 2, 0, 4, 0, 3};
        const unsigned char rgi_stop[] = {0x40, 0x40, 0, 12, 0x52, 3, 0, 6, 0, 0, 0, 0x10};
        assert(iap2_carplay_subscription(4, out, sizeof(out)) == sizeof(rgi_start));
        assert(!memcmp(out, rgi_start, sizeof(rgi_start)));
        assert(iap2_carplay_route_guidance_stop(out, sizeof(out)) == sizeof(rgi_stop));
        assert(!memcmp(out, rgi_stop, sizeof(rgi_stop)));
        assert(!iap2_carplay_route_guidance_stop(out, sizeof(rgi_stop) - 1));
    }
    /* Independent literal Wi-Fi response must pass while CarPlay Start waits. */
    iap2_carplay_receive(&s, 0x5702, NULL, 0);
    iap2_carplay_receive(&s, 0x4300, start, sizeof(start));
    assert(iap2_carplay_next_gated(&s, 1, 1, 0, &ep, out, sizeof(out)));
    assert(out[4] == 0x57 && out[5] == 0x03 && !s.starts && s.pending_start);
    assert(!iap2_carplay_next_gated(&s, 1, 1, 0, &ep, out, sizeof(out)));
    assert(iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)));
    assert(out[4] == 0x43 && out[5] == 0x01 && s.starts == 1);
    memset(&s, 0, sizeof(s));
    /* An authorized idle Bluetooth session must not subscribe. */
    assert(!iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)));
    assert(!s.carplay_seen && !s.wireless_seen);
    iap2_carplay_receive(&s, 0x5702, NULL, 0);
    assert(!iap2_carplay_next_gated(&s, 0, 1, 1, &ep, out, sizeof(out)) &&
           !iap2_carplay_next_gated(&s, 1, 0, 0, &ep, out, sizeof(out)));
    assert(!s.subscriptions && s.pending_wifi == 1);
    /* The first Bluetooth response is credentials, with no subscription prelude. */
    assert(iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)));
    assert(out[4] == 0x57 && out[5] == 0x03);
    for (i = 0; i < 20; i++) {
        iap2_carplay_receive(&s, 0x5702, NULL, 0);
        iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out));
    }
    assert(s.pre_wifi == 5 && !s.subscriptions);
    iap2_carplay_receive(&s, 0x4e0e, transport, sizeof(transport));
    for (i = 0; i < 10; i++) {
        iap2_carplay_receive(&s, 0x5702, NULL, 0);
        iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out));
    }
    assert(s.post_wifi == 2);
    iap2_carplay_receive(&s, 0x4300, start, sizeof(start));
    assert(iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)) && out[4] == 0x43 &&
           out[5] == 1);
    iap2_carplay_receive(&s, 0x4300, start, sizeof(start));
    assert(!iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)) && s.starts == 1);
    memset(&s, 0, sizeof(s));
    iap2_carplay_receive(&s, 0x5702, NULL, 0);
    iap2_carplay_receive(&s, 0x4300, start, sizeof(start));
    iap2_carplay_receive(&s, 0x4e0d, unavailable, sizeof(unavailable));
    assert(s.carplay_seen && s.carplay_available && s.wireless_seen);
    assert(s.unavailable && !s.pending_wifi && !s.pending_start &&
           !iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)));
    for (i = 1; i < sizeof(start); i++) {
        memset(&s, 0, sizeof(s));
        iap2_carplay_receive(&s, 0x4300, start, i);
        assert(s.error);
    }
    memset(&s, 0, sizeof(s));
    iap2_carplay_receive(&s, 0x4e0d, duplicate, sizeof(duplicate));
    assert(s.error);
    assert(!iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)));
    {
        memset(&s, 0, sizeof(s));
        s.pending_wifi = 2;
        s.pending_start = 1;
        iap2_carplay_finish(&s);
        assert(!s.pending_wifi && !s.pending_start);
        assert(!iap2_carplay_next_gated(&s, 1, 1, 1, &ep, out, sizeof(out)));
        assert(!s.subscriptions && !s.stops);
        iap2_carplay_receive(&s, 0x5702, NULL, 0);
        assert(!s.pending_wifi);
    }
    {
        /* Literal CSM body, independent of the transport tag declarations. */
        const unsigned char phone[] = {0,   22,  0,   0,   '0', '2', ':', 'a', 'b', ':', '0',
                                       '0', ':', '0', '0', ':', '0', '0', ':', '0', '2', 0};
        unsigned char changed[sizeof(phone)];
        memset(&s, 0, sizeof(s));
        iap2_carplay_receive(&s, 0x4e0e, phone, sizeof(phone));
        assert(!s.error && !strcmp(s.phone_id, "02AB00000002"));
        iap2_carplay_receive(&s, 0x4e0e, phone, sizeof(phone));
        assert(!s.error);
        memcpy(changed, phone, sizeof(changed));
        changed[sizeof(changed) - 2] = '3';
        iap2_carplay_receive(&s, 0x4e0e, changed, sizeof(changed));
        assert(s.error && !strcmp(s.phone_id, "02AB00000002"));
    }
    {
        /* Literal field1 with a non-normalized opaque USB identifier. */
        const unsigned char usb[] = {0, 12, 0, 1, 'A', '-', 'b', 'C', '0', '1', '2', 0};
        unsigned char changed[sizeof(usb)], record[WCU_RECORD_MAX_BYTES];
        size_t n;
        memset(&s, 0, sizeof(s));
        iap2_carplay_receive(&s, 0x4e0e, usb, sizeof(usb));
        assert(!s.error && s.usb_transport_id_size == 7);
        assert(!memcmp(s.usb_transport_id, "A-bC012", 8) && !s.phone_id[0]);
        iap2_carplay_receive(&s, 0x4e0e, usb, sizeof(usb));
        assert(!s.error);
        n = wcu_encode("0123456789abcdef0123456789abcdef", s.usb_transport_id,
                       s.usb_transport_id_size, record, sizeof(record));
        assert(n == 48 && !memcmp(record, "0123456789abcdef0123456789abcdef\n412d6243303132\n", n));
        assert(!wcu_encode("0123456789abcdef0123456789abcdef", s.usb_transport_id,
                           s.usb_transport_id_size, record, n - 1));
        memcpy(changed, usb, sizeof(changed));
        changed[sizeof(changed) - 2] = '3';
        iap2_carplay_receive(&s, 0x4e0e, changed, sizeof(changed));
        assert(s.error && !memcmp(s.usb_transport_id, "A-bC012", 8));
    }
    {
        /* Maximum accepted string: literal TLV length260, field1. */
        unsigned char usb[260], record[WCU_RECORD_MAX_BYTES];
        memset(usb, 'A', sizeof(usb));
        usb[0] = 1;
        usb[1] = 4;
        usb[2] = 0;
        usb[3] = 1;
        usb[259] = 0;
        memset(&s, 0, sizeof(s));
        iap2_carplay_receive(&s, 0x4e0e, usb, sizeof(usb));
        assert(!s.error && s.usb_transport_id_size == 255);
        assert(wcu_encode("0123456789abcdef0123456789abcdef", s.usb_transport_id,
                          s.usb_transport_id_size, record, sizeof(record)) == sizeof(record));
        /* Omission preserves the earlier optional USB field. */
        iap2_carplay_receive(&s, 0x4e0e, (const unsigned char[]){0, 6, 0, 0, 'X', 0}, 6);
        assert(!s.error && s.usb_transport_id_size == 255);
    }
    puts("Wireless control gates, budgets, revocation and malformed TLVs: PASS");
    return 0;
}
