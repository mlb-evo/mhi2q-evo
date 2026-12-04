#include "../src/carplay_manager/usb/iap2_link.h"
#include <assert.h>
#include <string.h>
/* Independent literal LSP: version 1, window 4, frame 4096, timer zero,
 * control session 10 version 2. This is a fixture, not a HU capture. */
static const unsigned char peer[] = {1, 4, 0x10, 0, 0, 0, 0, 0, 0, 0, 10, 0, 2};
static const unsigned char expected_local[] = {1,    1, 0x10, 0,  0x07, 0xd0, 0x01,
                                               0xf4, 4, 1,    10, 0,    2};
static unsigned packet(unsigned char *p, unsigned flags, const unsigned char *body, unsigned n) {
    return (unsigned)iap2_core_encode_frame(p, flags, 7, 99, 0, body, n);
}
static void application_batches(void) {
    struct cm_usb_link l;
    static const unsigned char batch[] = {0x40, 0x40, 0, 6, 0x50, 2, 0x40, 0x40, 0,
                                          12,   0x52, 3, 0, 6,    0, 0,    0,    0x10};
    unsigned char damaged[sizeof(batch) + 1];
    memcpy(damaged, batch, sizeof(batch));
    for (unsigned variant = 0; variant < 5; ++variant) {
        cm_usb_link_init(&l);
        l.application_ready = l.core.identify_accepted = l.core.auth_success = 1;
        memcpy(damaged, batch, sizeof(batch));
        unsigned n = sizeof(batch);
        if (variant == 0) {
            damaged[6] = 0; /* Bad second marker. */
        }
        if (variant == 1) {
            damaged[9] = 13; /* Second message extends past buffer. */
        }
        if (variant == 2) {
            damaged[9] = 5; /* Length below the CSM header. */
        }
        if (variant == 3) {
            damaged[13] = 7; /* TLV extends past second message. */
        }
        if (variant == 4) {
            damaged[n++] = 0x40; /* Incomplete trailing CSM. */
        }
        assert(!cm_usb_application_queue(&l, 1, 10, damaged, n));
        assert(!l.app_size && !l.last_app_token);
    }
    assert(cm_usb_application_queue(&l, 1, 10, batch, sizeof(batch)));
    assert(l.app_size == sizeof(batch) && !memcmp(l.app_payload, batch, sizeof(batch)));
}
int main(void) {
    application_batches();
    struct cm_usb_link l;
    unsigned char frame[64];
    cm_usb_link_init(&l);
    assert(l.output_size == 6 && !memcmp(l.output, "\xff\x55\x02\x00\xee\x10", 6));
    l.output_size = 0;
    unsigned i;
    for (i = 0; i < 6; ++i) {
        assert(cm_usb_link_feed(&l, iap2_detection_marker + i, 1, 10));
    }
    assert(!l.ready && l.output_size == 23);
    assert(!memcmp(l.output + 9, expected_local, sizeof(expected_local)));
    assert(!iap2_core_checksum(l.output, 9));
    assert(!iap2_core_checksum(l.output + 9, 14));
    l.output_size = 0;
    unsigned size = packet(frame, 0x80, peer, sizeof(peer));
    for (i = 0; i < size; ++i) {
        assert(cm_usb_link_feed(&l, frame + i, 1, 11));
    }
    assert(l.core.peer_syn && !l.ready); /* A SYN is not completed negotiation. */
    l.output_size = 0;
    size = packet(frame, 0x40, NULL, 0);
    assert(cm_usb_link_feed(&l, frame, size, 12) && l.ready);
    assert(!l.core.identify_accepted && !l.core.auth_success);

    cm_usb_link_init(&l);
    l.output_size = 0;
    assert(cm_usb_link_feed(&l, iap2_detection_marker, 6, 0));
    l.output_size = 0;
    size = packet(frame, 0xc0, peer, sizeof(peer));
    frame[9] ^= 1;
    assert(!cm_usb_link_feed(&l, frame, size, 1) && !l.ready);

    struct iap2_core bt;
    struct iap2_core_adapter adapter = {0};
    iap2_core_init(&bt, 0);
    assert(iap2_core_feed(&bt, iap2_detection_marker, 6, 0, &adapter));
    size = packet(frame, 0xc0, peer, sizeof(peer));
    assert(!iap2_core_feed(&bt, frame, size, 1, &adapter));
    assert(bt.error == IAP2_CORE_ERROR_UNSUPPORTED_CONTROL_SESSION);

    cm_usb_link_init(&l);
    l.output_size = 0;
    memcpy(frame, iap2_detection_marker, 6);
    size = packet(frame + 6, 0xc0, peer, sizeof(peer));
    assert(cm_usb_link_feed(&l, frame, size + 6, 0) && l.ready);
    /* Repeated SYN is idempotent; changing timers under the same sequence
     * must not leave the USB adapter running with stale negotiated values. */
    l.output_size = 0;
    size = packet(frame, 0xc0, peer, sizeof(peer));
    assert(cm_usb_link_feed(&l, frame, size, 1) && l.ready);
    l.output_size = 0;
    unsigned char changed[sizeof(peer)];
    memcpy(changed, peer, sizeof(peer));
    changed[4] = 1; /* Independent literal retransmit timer high byte. */
    size = packet(frame, 0xc0, changed, sizeof(changed));
    assert(!cm_usb_link_feed(&l, frame, size, 2));
    assert(l.core.error == IAP2_CORE_ERROR_CHANGED_SYN);

    /* New attempts discard cached negotiation, including added descriptors. */
    cm_usb_link_init(&l);
    l.output_size = 0;
    assert(cm_usb_link_feed(&l, iap2_detection_marker, 6, 0));
    l.output_size = 0;
    unsigned char extra[sizeof(peer) + 3];
    memcpy(extra, peer, sizeof(peer));
    memcpy(extra + sizeof(peer), "\x0b\x02\x01", 3);
    size = packet(frame, 0xc0, extra, sizeof(extra));
    assert(cm_usb_link_feed(&l, frame, size, 1) && l.ready);
    l.output_size = 0;
    size = packet(frame, 0xc0, peer, sizeof(peer));
    assert(!cm_usb_link_feed(&l, frame, size, 2));
    assert(l.core.error == IAP2_CORE_ERROR_CHANGED_SYN);
    return 0;
}
