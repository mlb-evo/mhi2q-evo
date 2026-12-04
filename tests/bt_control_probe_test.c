#include <assert.h>
#include "../src/common/iap2/iap2_bt_link.h"
static void ready(struct iap2_bt_link *p) {
    static const unsigned char syn[] = {0xff, 0x5a, 0,    0x17, 0xc0, 0x6b, 0x63, 0,
                                        2,    1,    0x7f, 0xff, 0xff, 0xf,  0xa0, 1,
                                        0xf4, 1,    1,    10,   0,    1,    0xd1};
    iap2_bt_link_init(p);
    static const unsigned char identity[] = {0x40, 0x40, 0, 6, 0x1d, 1};
    memcpy(p->core.identity, identity, sizeof(identity));
    p->core.identity_size = sizeof(identity);
    iap2_bt_link_feed(p, iap2_bt_detection_marker, 6);
    p->core.syn_sent = 1;
    iap2_bt_link_feed(p, syn, sizeof(syn));
    assert(!p->core.error && p->core.peer_ack && p->core.peer_syn);
}
/* Framing/control assembly test. Authentication/application dispatch has its
 * own literal-vector tests; this callback only accepts assembled messages. */
static int assembled(void *context, const unsigned char *message, unsigned size) {
    (void)context;
    (void)message;
    (void)size;
    return 1;
}
static void data(struct iap2_bt_link *p, unsigned seq, const unsigned char *payload, unsigned n) {
    unsigned char frame[128];
    unsigned i;
    assert(n + 10 <= sizeof(frame));
    memcpy(frame + 9, payload, n);
    iap2_bt_link_encode_fixture_frame(frame, n + 10, 0x40, 99);
    frame[5] = (unsigned char)seq;
    frame[7] = 10;
    frame[8] = iap2_bt_link_checksum(frame, 8);
    struct iap2_core_adapter adapter = {iap2_bt_link_on_event, assembled, p, NULL};
    for (i = 0; i < n + 10; i++) {
        if (iap2_bt_link_error_code(p)) {
            return;
        }
        iap2_core_feed(&p->core, frame + i, 1, 0, &adapter);
    }
}
int main(void) {
    struct iap2_bt_link p;
    static const unsigned char start[] = {0x40, 0x40, 0, 6, 0x1d, 0};
    static const unsigned char certificate[] = {0x40, 0x40, 0, 6, 0xaa, 0};
    unsigned char pair[12];
    unsigned i;
    ready(&p);
    data(&p, 108, start, 6);
    assert(!p.core.error && p.core.control_packets == 1 && !p.core.csm_used && p.ack_slots == 1);
    assert(p.tx_size[3] == 9 && p.tx[3][6] == 108 && !iap2_bt_link_checksum(p.tx[3], 9));
    data(&p, 108, start, 6);
    assert(p.core.control_packets == 1 && p.core.duplicate_packets == 1 && p.ack_slots == 2);
    data(&p, 109, certificate, 3);
    assert(!p.core.error && p.core.csm_used == 3 && p.core.control_packets == 2);
    data(&p, 110, certificate + 3, 3);
    assert(!p.core.error && p.core.control_packets == 3 && !p.core.csm_used);
    ready(&p);
    data(&p, 109, start, 6);
    assert(p.core.error == IAP2_CORE_ERROR_SEQUENCE_GAP);
    ready(&p);
    data(&p, 108, start, 6);
    data(&p, 108, certificate, 6);
    assert(p.core.error == IAP2_CORE_ERROR_CHANGED_DUPLICATE);
    memcpy(pair, start, 6);
    memcpy(pair + 6, certificate, 6);
    ready(&p);
    data(&p, 108, pair, 12);
    assert(!p.core.error && p.core.control_packets == 1 && !p.core.csm_used);
    ready(&p);
    p.core.rx_sequence = 255;
    data(&p, 0, start, 6);
    assert(!p.core.error && p.core.rx_sequence == 0);
    ready(&p);
    data(&p, 108, start, 6);
    for (i = 0; i < IAP2_BT_LINK_TX - 3; i++) {
        data(&p, 108, start, 6);
    }
    assert(p.error == IAP2_BT_ERROR_ACK_SLOT_LIMIT && p.core.control_packets == 1);
    assert(!p.core.error && iap2_bt_link_error_code(&p) == IAP2_BT_ERROR_ACK_SLOT_LIMIT);
    assert(!strcmp(iap2_bt_link_failure_name(&p), "IC_ERROR_ACK_SLOT_LIMIT"));
    data(&p, 109, certificate, 6);
    assert(p.core.control_packets == 1 && !p.core.error);
    ready(&p);
    memcpy(pair, start, 6);
    pair[3] = 7;
    pair[6] = 0;
    data(&p, 108, pair, 7);
    assert(p.core.error == IAP2_CORE_ERROR_INVALID_PARAMETERS);
    return 0;
}
