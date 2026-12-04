/* Synthetic, non-private before/after wire vectors for both adapters.
 * IAP2_BASELINE permits compiling this harness against the pre-extraction
 * headers; the checked-in fixture was produced by that implementation. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/common/iap2/iap2_bt_link.h"
#include "../src/carplay_manager/wlan/iap2_tunnel_session.h"
#ifdef IAP2_BASELINE
#define B(p, f) ((p)->f)
#define N(p, old, f) ((p)->old)
#else
#define B(p, f) ((p)->core.f)
#define N(p, old, f) ((p)->core.f)
#endif
static const unsigned char identity[] = {64, 64, 0, 6, 29, 1};
static unsigned char checksum(const unsigned char *p, size_t n) {
    unsigned v = 0;
    while (n--) {
        v += *p++;
    }
    return (unsigned char)-v;
}
static unsigned wire(unsigned char *p, unsigned ctl, unsigned seq, unsigned ack, unsigned session,
                     const unsigned char *b, unsigned n) {
    unsigned len = n ? n + 10 : 9;
    p[0] = 255;
    p[1] = 90;
    p[2] = (unsigned char)(len >> 8);
    p[3] = (unsigned char)len;
    p[4] = (unsigned char)ctl;
    p[5] = (unsigned char)seq;
    p[6] = (unsigned char)ack;
    p[7] = (unsigned char)session;
    p[8] = checksum(p, 8);
    if (n) {
        memcpy(p + 9, b, n);
        p[len - 1] = checksum(b, n);
    }
    return len;
}
static unsigned csm(unsigned char *p, unsigned id, const unsigned char *b, unsigned n) {
    p[0] = p[1] = 64;
    p[2] = (unsigned char)((n + 6) >> 8);
    p[3] = (unsigned char)(n + 6);
    p[4] = (unsigned char)(id >> 8);
    p[5] = (unsigned char)id;
    if (n) {
        memcpy(p + 6, b, n);
    }
    return n + 6;
}
static void dump(const char *kind, const unsigned char *p, size_t n) {
    size_t i;
    printf("%s ", kind);
    for (i = 0; i < n; i++) {
        printf("%02x", p[i]);
    }
    puts("");
}
static void bt_flush(struct iap2_bt_link *p, unsigned *seen) {
    while (*seen < p->next_slot) {
        unsigned slot = (*seen)++;
        if (p->tx_size[slot]) {
            dump("bt", p->tx[slot], p->tx_size[slot]);
        }
    }
}
static void bt_drain(struct iap2_bt_link *p, unsigned *seen) {
    unsigned i = 0;
    unsigned char a[9];
    while (B(p, reply_size) || B(p, waiting)) {
        assert(++i < 100);
        iap2_bt_auth_tick(p);
        assert(!B(p, auth_stop));
        bt_flush(p, seen);
        B(p, waiting_submitted) = 1;
        wire(a, 0x40, B(p, rx_sequence), B(p, waiting_sequence), 0, NULL, 0);
        iap2_bt_link_feed(p, a, 9);
    }
}
static void bt_message(struct iap2_bt_link *p, unsigned id, const unsigned char *body, unsigned n,
                       int split) {
    unsigned char m[64], f[96];
    unsigned len = csm(m, id, body, n), k;
    if (split) {
        k = wire(f, 0x40, (B(p, rx_sequence) + 1) & 255, B(p, tx_sequence), 10, m, 3);
        iap2_bt_link_feed(p, f, k);
        k = wire(f, 0x40, (B(p, rx_sequence) + 1) & 255, B(p, tx_sequence), 10, m + 3, len - 3);
    } else {
        k = wire(f, 0x40, (B(p, rx_sequence) + 1) & 255, B(p, tx_sequence), 10, m, len);
    }
    iap2_bt_link_feed(p, f, k);
    assert(!B(p, error));
    iap2_bt_link_feed(p, f, k);
    assert(!B(p, error)); /* byte-identical duplicate: ACK only */
}
static void bt_round(unsigned auth_first) {
    struct iap2_bt_link p;
    unsigned seen = 0, i;
    unsigned char f[64], cert[640], signature[128], challenge[24] = {0, 24, 0, 0};
    unsigned char syn[] = {1, 1, 0, 250, 15, 160, 1, 244, 1, 1, 10, 0, 1};
    printf("BT order=%u\n", auth_first);
    iap2_bt_link_init(&p);
    memcpy(B(&p, identity), identity, sizeof(identity));
    B(&p, identity_size) = sizeof(identity);
    for (i = 0; i < 6; i++) {
        iap2_bt_link_feed(&p, iap2_bt_detection_marker + i, 1);
    }
    B(&p, syn_sent) = 1;
    iap2_bt_link_feed(&p, f, wire(f, 0xc0, 255, 99, 0, syn, sizeof(syn)));
    assert(!B(&p, error));
    bt_flush(&p, &seen);
    for (i = 0; i < sizeof(cert); i++) {
        cert[i] = (unsigned char)i;
    }
    memset(signature, 0x3c, sizeof(signature));
    for (i = 4; i < 24; i++) {
        challenge[i] = (unsigned char)i;
    }
    if (!auth_first) {
        bt_message(&p, 0x1d00, NULL, 0, 1);
        bt_drain(&p, &seen);
        bt_message(&p, 0x1d02, NULL, 0, 0);
    }
    bt_message(&p, 0xaa00, NULL, 0, 1);
    assert(B(&p, backend_request) == 1);
    iap2_bt_auth_backend_result(&p, 1, cert, sizeof(cert));
    bt_drain(&p, &seen);
    bt_message(&p, 0xaa02, challenge, sizeof(challenge), 0);
    assert(B(&p, backend_request) == 2);
    iap2_bt_auth_backend_result(&p, 1, signature, sizeof(signature));
    bt_drain(&p, &seen);
    bt_message(&p, 0xaa05, NULL, 0, 0);
    if (auth_first) {
        bt_message(&p, 0x1d00, NULL, 0, 1);
        bt_drain(&p, &seen);
        bt_message(&p, 0x1d02, NULL, 0, 0);
    }
    bt_flush(&p, &seen);
    assert(B(&p, auth_success) && B(&p, identify_accepted) && !B(&p, auth_stop));
    printf("bt state %u %u %u %u %u %u %u\n", B(&p, detected), B(&p, peer_syn), B(&p, peer_ack),
           B(&p, duplicate_packets), B(&p, control_packets), p.next_slot, B(&p, tx_sequence));
}
static uint64_t tick;
static void net_drain(struct wlan_iap2_tunnel_session *s) {
    unsigned i = 0;
    const unsigned char *out;
    size_t n;
    unsigned char a[9];
    while ((n = wlan_iap2_tunnel_prepare_send(s, &out, ++tick)) != 0) {
        unsigned ack_needed = out[1] == 90 && n > 9 && out[7] == 10;
        unsigned seq = n > 5 ? out[5] : 0;
        assert(++i < 100);
        dump("net", out, n);
        wlan_iap2_tunnel_complete_send(s, 1, ++tick);
        assert(!N(s, error, error));
        if (ack_needed) {
            wire(a, 0x40, N(s, rx_seq, rx_sequence), seq, 0, NULL, 0);
            assert(wlan_iap2_tunnel_feed(s, a, 9, ++tick));
        }
    }
    assert(!N(s, error, error));
}
static void net_message(struct wlan_iap2_tunnel_session *s, unsigned id, const unsigned char *body,
                        unsigned n, int split) {
    unsigned char m[64], f[96];
    unsigned len = csm(m, id, body, n), k;
    if (split) {
        k = wire(f, 0x40, (N(s, rx_seq, rx_sequence) + 1) & 255, N(s, tx_seq, tx_sequence), 10, m,
                 3);
        assert(wlan_iap2_tunnel_feed(s, f, k, ++tick));
        k = wire(f, 0x40, (N(s, rx_seq, rx_sequence) + 1) & 255, N(s, tx_seq, tx_sequence), 10,
                 m + 3, len - 3);
    } else {
        k = wire(f, 0x40, (N(s, rx_seq, rx_sequence) + 1) & 255, N(s, tx_seq, tx_sequence), 10, m,
                 len);
    }
    assert(wlan_iap2_tunnel_feed(s, f, k, ++tick));
    assert(wlan_iap2_tunnel_feed(s, f, k, ++tick));
}
static void net_round(unsigned version, unsigned auth_first, unsigned retx) {
    struct wlan_iap2_tunnel_session s;
    unsigned i;
    unsigned char f[64], cert[640], signature[128], challenge[24] = {0, 24, 0, 0};
    unsigned char syn[] = {1, 1, 0, 250, 0, 0, 0, 0, 0, 0, 10, 0, 2};
    tick = 0;
    syn[8] = (unsigned char)retx;
    syn[12] = (unsigned char)version;
    printf("NET version=%u order=%u retx=%u\n", version, auth_first, retx);
    assert(wlan_iap2_tunnel_init(&s, identity, sizeof(identity), 0));
    net_drain(&s);
    for (i = 0; i < 6; i++) {
        assert(wlan_iap2_tunnel_feed(&s, iap2_bt_detection_marker + i, 1, ++tick));
    }
    net_drain(&s);
    assert(wlan_iap2_tunnel_feed(&s, f, wire(f, 0xc0, 255, 99, 0, syn, sizeof(syn)), ++tick));
    net_drain(&s);
    for (i = 0; i < sizeof(cert); i++) {
        cert[i] = (unsigned char)i;
    }
    memset(signature, 0x3c, sizeof(signature));
    for (i = 4; i < 24; i++) {
        challenge[i] = (unsigned char)i;
    }
    if (!auth_first) {
        net_message(&s, 0x1d00, NULL, 0, 1);
        net_drain(&s);
        net_message(&s, 0x1d02, NULL, 0, 0);
        net_drain(&s);
    }
    net_message(&s, 0xaa00, NULL, 0, 1);
    assert(N(&s, backend, backend_request) == 1);
    wlan_iap2_tunnel_complete_auth_backend(&s, 1, cert, sizeof(cert), ++tick);
    net_drain(&s);
    net_message(&s, 0xaa02, challenge, sizeof(challenge), 0);
    assert(N(&s, backend, backend_request) == 2);
    wlan_iap2_tunnel_complete_auth_backend(&s, 1, signature, sizeof(signature), ++tick);
    net_drain(&s);
    net_message(&s, 0xaa05, NULL, 0, 0);
    net_drain(&s);
    if (auth_first) {
        net_message(&s, 0x1d00, NULL, 0, 1);
        net_drain(&s);
        net_message(&s, 0x1d02, NULL, 0, 0);
        net_drain(&s);
    }
    assert(s.ready && N(&s, identified, identify_accepted) && N(&s, authenticated, auth_success));
    printf("net state %u %u %u %u %u %u %u\n", N(&s, detected, detected), N(&s, syn, peer_syn),
           N(&s, ack, peer_ack), N(&s, duplicates, duplicate_packets), s.messages,
           s.scheduler.subscriptions, N(&s, tx_seq, tx_sequence));
    wlan_iap2_tunnel_clear(&s);
}
int main(void) {
    unsigned order, v, r;
    for (order = 0; order < 2; order++) {
        bt_round(order);
    }
    for (v = 1; v <= 2; v++) {
        for (order = 0; order < 2; order++) {
            for (r = 0; r < 2; r++) {
                net_round(v, order, r);
            }
        }
    }
    return 0;
}
