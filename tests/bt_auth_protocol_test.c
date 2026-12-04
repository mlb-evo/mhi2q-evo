#include <assert.h>
#include "../src/common/iap2/iap2_bt_link.h"
static struct iap2_bt_link p;
static void ready(void) {
    static const unsigned char syn[] = {0xff, 0x5a, 0,    0x17, 0xc0, 0x6b, 0x63, 0,
                                        2,    1,    0x7f, 0xff, 0xff, 0xf,  0xa0, 1,
                                        0xf4, 1,    1,    10,   0,    1,    0xd1};
    static const unsigned char identity[] = {0x40, 0x40, 0, 6, 0x1d, 1};
    iap2_bt_link_init(&p);
    iap2_bt_link_feed(&p, iap2_bt_detection_marker, 6);
    p.core.syn_sent = 1;
    iap2_bt_link_feed(&p, syn, sizeof(syn));
    memcpy(p.core.identity, identity, sizeof(identity));
    p.core.identity_size = sizeof(identity);
    assert(!p.core.error);
}
static void message(unsigned id, const unsigned char *body, unsigned n) {
    unsigned char f[512];
    unsigned len = n + 16;
    f[9] = 0x40;
    f[10] = 0x40;
    f[11] = 0;
    f[12] = (unsigned char)(n + 6);
    f[13] = (unsigned char)(id >> 8);
    f[14] = (unsigned char)id;
    if (n) {
        memcpy(f + 15, body, n);
    }
    iap2_bt_link_encode_fixture_frame(f, len, 0x40, p.core.tx_sequence);
    f[5] = (unsigned char)((p.core.rx_sequence + 1) & 255);
    f[7] = 10;
    f[8] = iap2_bt_link_checksum(f, 8);
    iap2_bt_link_feed(&p, f, len);
    assert(!p.core.error);
}
static void ack(void) {
    unsigned char f[9];
    iap2_bt_link_encode_fixture_frame(f, 9, 0x40, p.core.waiting_sequence);
    f[5] = (unsigned char)p.core.rx_sequence;
    f[8] = iap2_bt_link_checksum(f, 8);
    iap2_bt_link_feed(&p, f, 9);
}
static void drain(void) {
    unsigned count = 0;
    while (p.core.reply_size || p.core.waiting) {
        if (!p.core.waiting) {
            iap2_bt_auth_tick(&p);
        }
        assert(!p.core.auth_stop);
        assert(++count < 100);
        assert(p.tx_size[p.next_slot - 1] <= 250);
        assert(!iap2_bt_link_checksum(p.tx[p.next_slot - 1], 9));
        assert(!iap2_bt_link_checksum(p.tx[p.next_slot - 1] + 9, p.tx_size[p.next_slot - 1] - 9));
        p.core.waiting_submitted = 1;
        ack();
        assert(!p.core.waiting);
    }
}
int main(void) {
    unsigned char cert[8192], sig[128], challenge[24] = {0, 24, 0, 0};
    unsigned i;
    memset(cert, 0x5a, sizeof(cert));
    memset(sig, 0xc3, sizeof(sig));
    for (i = 4; i < 24; i++) {
        challenge[i] = (unsigned char)i;
    }
    ready();
    message(0x1d00, NULL, 0);
    drain();
    assert(p.core.identify_sent);
    message(0x1d02, NULL, 0);
    assert(p.core.identify_accepted);
    message(0xaa00, NULL, 0);
    assert(p.core.backend_request == 1);
    iap2_bt_auth_backend_result(&p, 1, cert, sizeof(cert));
    drain();
    assert(p.core.certificate_sent);
    message(0xaa02, challenge, 24);
    assert(p.core.backend_request == 2 && !memcmp(p.core.challenge, challenge + 4, 20));
    iap2_bt_auth_backend_result(&p, 1, sig, sizeof(sig));
    drain();
    message(0xaa05, NULL, 0);
    assert(p.core.auth_success && !p.core.auth_stop && !p.core.auth_failure && p.next_slot < 128);
    message(0x5702, NULL, 0);
    assert(!p.core.auth_stop); /* Preserve subsequent requests, no reply. */
    /* Continue past the former 64-message diagnostic limit. */
    enum { SESSION_UPDATE_TEST_COUNT = 70 };
    unsigned packets_before = p.core.control_packets;
    for (unsigned update_index = 0; update_index < SESSION_UPDATE_TEST_COUNT; ++update_index) {
        message(0x5702, NULL, 0);
    }
    assert(p.core.control_packets == packets_before + SESSION_UPDATE_TEST_COUNT);
    assert(!p.error && !p.core.auth_stop && !p.core.csm_used);
    /* Authentication can precede identification. */
    ready();
    message(0xaa00, NULL, 0);
    iap2_bt_auth_backend_result(&p, 1, cert, 500);
    drain();
    message(0xaa02, challenge, 24);
    iap2_bt_auth_backend_result(&p, 1, sig, 128);
    drain();
    message(0xaa05, NULL, 0);
    message(0x1d00, NULL, 0);
    drain();
    message(0x1d02, NULL, 0);
    assert(p.core.auth_success && p.core.identify_accepted && !p.core.auth_stop);
    ready();
    message(0xaa05, NULL, 0);
    assert(p.core.auth_stop && !p.core.auth_success);
    ready();
    message(0xaa02, challenge, 24);
    assert(p.core.auth_stop && !p.core.backend_request);
    ready();
    message(0xaa00, NULL, 0);
    iap2_bt_auth_backend_result(&p, 0, NULL, 0);
    assert(p.core.auth_stop == IAP2_CORE_ERROR_AUTH_BACKEND);
    ready();
    message(0x1d00, NULL, 0);
    iap2_bt_auth_tick(&p);
    ack();
    assert(p.core.waiting); /* ACK before submit cannot advance. */
    ready();
    p.core.tx_sequence = 255;
    message(0x1d00, NULL, 0);
    drain();
    assert(p.core.tx_sequence == 0);
    ready();
    message(0x1d03, NULL, 0);
    assert(p.core.auth_failure == 0x1d03);
    ready();
    message(0xaa04, NULL, 0);
    assert(p.core.auth_failure == 0xaa04);
    ready();
    message(0xaa00, NULL, 0);
    message(0xaa00, NULL, 0);
    assert(p.core.auth_stop);
    ready();
    message(0x1d00, NULL, 0);
    p.next_slot = IAP2_BT_LINK_TX;
    iap2_bt_auth_tick(&p);
    assert(p.auth_stop == IAP2_BT_ERROR_TX_SLOT_LIMIT && !p.core.auth_stop && !p.core.error);
    assert(!strcmp(iap2_bt_link_auth_stop_name(&p), "IC_ERROR_TX_SLOT_LIMIT"));
    iap2_bt_link_stop_auth(&p, IAP2_BT_ERROR_CONTROL_APPLICATION);
    iap2_bt_auth_backend_result(&p, 0, NULL, 0);
    iap2_bt_auth_tick(&p);
    assert(p.auth_stop == IAP2_BT_ERROR_TX_SLOT_LIMIT && !p.core.auth_stop);
    /* Known subscription updates are harmless during Identification/MFi.
     * Literal IDs keep this test independent of the message declarations. */
    ready();
    {
        const unsigned updates[] = {0x5001, 0x5201, 0x5202, 0xae01, 0x4158, 0x4155};
        for (unsigned update_index = 0; update_index < sizeof(updates) / sizeof(updates[0]);
             ++update_index) {
            message(updates[update_index], NULL, 0);
            assert(!p.error && !p.core.auth_stop && !p.core.auth_failure);
            assert(!p.core.identify_sent && !p.core.identify_accepted && !p.core.auth_success);
            assert(!p.core.backend_request && !p.core.reply_size && !p.core.waiting);
        }
    }
    message(0xaa00, NULL, 0);
    assert(p.core.backend_request == 1 && !p.core.auth_stop);
    ready();
    message(0x7ffe, NULL, 0);
    assert(p.core.auth_stop == IAP2_CORE_ERROR_UNEXPECTED_AUTH_MESSAGE);
    return 0;
}
