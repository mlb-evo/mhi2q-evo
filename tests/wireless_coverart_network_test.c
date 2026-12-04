#include "../src/carplay_manager/wlan/iap2_tunnel_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned deliveries;
static unsigned reply_opcode;
static int reply(void *context, unsigned *session, unsigned char out[2]) {
    (void)context;
    if (!reply_opcode)
        return 0;
    *session = 17;
    out[0] = 129;
    out[1] = (unsigned char)reply_opcode;
    reply_opcode = 0;
    return 1;
}
static void image(void *context, unsigned session, const unsigned char *p, size_t n) {
    assert(context == &deliveries && session == 17 && n == 5);
    assert(!memcmp(p, "\3\300\377\330\377", 5));
    ++deliveries;
}
/* Independent frame encoding, including both checksums. */
static size_t frame(unsigned char *p, unsigned flags, unsigned seq, unsigned session,
                    const unsigned char *body, size_t n) {
    size_t bytes = n + 10;
    unsigned sum = 0;
    p[0] = 255;
    p[1] = 90;
    p[2] = 0;
    p[3] = (unsigned char)bytes;
    p[4] = (unsigned char)flags;
    p[5] = (unsigned char)seq;
    p[6] = 99;
    p[7] = (unsigned char)session;
    for (unsigned i = 0; i < 8; ++i)
        sum += p[i];
    p[8] = (unsigned char)-sum;
    memcpy(p + 9, body, n);
    sum = 0;
    for (size_t i = 0; i < n; ++i)
        sum += body[i];
    p[bytes - 1] = (unsigned char)-sum;
    return bytes;
}
int main(void) {
    struct wlan_iap2_tunnel_session s;
    const unsigned char identity[] = {64, 64, 0, 6, 29, 1};
    const unsigned char marker[] = {255, 85, 2, 0, 238, 16};
    /* Peer offers an arbitrary file ID, distinct from local policy ID11. */
    const unsigned char sync[] = {1, 1, 0, 64, 0, 0, 0, 0, 0, 0, 10, 0, 2, 17, 1, 1};
    const unsigned char payload[] = {3, 0xc0, 255, 216, 255};
    unsigned char wire[64];
    const unsigned char *out;
    assert(wlan_iap2_tunnel_init(&s, identity, sizeof(identity), 0));
    s.artwork_data = image;
    s.artwork_context = &deliveries;
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 1) == 6);
    wlan_iap2_tunnel_complete_send(&s, 1, 2);
    assert(wlan_iap2_tunnel_feed(&s, marker, sizeof(marker), 3));
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 4) == 26);
    const unsigned char file_descriptor[] = {11, 1, 1};
    assert(!memcmp(out + 22, file_descriptor, 3));
    wlan_iap2_tunnel_complete_send(&s, 1, 5);
    size_t n = frame(wire, 0xc0, 255, 0, sync, sizeof(sync));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 6));
    assert(s.core.file_session_present && s.core.file_session == 17);
    /* Consume but never decode artwork before Identify/Auth. */
    n = frame(wire, 0x40, 0, 17, payload, sizeof(payload));
    for (size_t i = 0; i < n; ++i)
        assert(wlan_iap2_tunnel_feed(&s, wire + i, 1, 7));
    assert(!deliveries && s.ack_due && s.core.rx_sequence == 0);
    assert(s.artwork_packets == 1 && s.artwork_dropped == 1 && s.artwork_bytes == sizeof(payload));
    s.core.identify_accepted = s.core.auth_success = 1;
    n = frame(wire, 0x40, 1, 17, payload, sizeof(payload));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 8) && deliveries == 1);
    assert(s.artwork_packets == 2 && s.artwork_dropped == 1);
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 8) && deliveries == 1);
    assert(s.core.duplicate_packets == 1 && !s.core.csm_used);
    assert(s.artwork_packets == 2);
    /* Control and file packets share sequence, but never share reassembly storage. */
    const unsigned char control_first[] = {64, 64, 0};
    n = frame(wire, 0x40, 2, 10, control_first, sizeof(control_first));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 9) && s.core.csm_used == 3);
    n = frame(wire, 0x40, 3, 17, payload, sizeof(payload));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 10) && deliveries == 2 && s.core.csm_used == 3);
    const unsigned char control_last[] = {6, 0x12, 0x34};
    n = frame(wire, 0x40, 4, 10, control_last, sizeof(control_last));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 11) && !s.core.csm_used && s.last_message == 0x1234);
    wlan_iap2_tunnel_finish(&s);
    n = frame(wire, 0x40, 5, 17, payload, sizeof(payload));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, 12) && deliveries == 2);
    /* Same sequence/payload in another session is not an accepted duplicate. */
    n = frame(wire, 0x40, 5, 10, payload, sizeof(payload));
    assert(!wlan_iap2_tunnel_feed(&s, wire, n, 13));
    assert(s.core.error == IAP2_CORE_ERROR_CHANGED_DUPLICATE);
    wlan_iap2_tunnel_clear(&s);
    /* Independent outgoing Start/Success literals: shared sequence wraps,
     * ACK gating is retained, and file replies do not modify CSM storage. */
    assert(wlan_iap2_tunnel_init(&s, identity, sizeof(identity), 0));
    s.core.detected = s.core.syn_sent = s.core.peer_syn = s.core.peer_ack = 1;
    s.core.identify_accepted = s.core.auth_success = 1;
    s.core.peer_length = 64;
    s.core.peer_retx = 1;
    s.core.file_session_present = 1;
    s.core.file_session = 17;
    s.core.tx_sequence = 254;
    s.core.rx_sequence = 9;
    s.marker_sent = s.bootstrap_complete = 1;
    s.scheduler.subscriptions = IAP2_CARPLAY_SUBSCRIPTION_COUNT;
    s.artwork_reply = reply;
    reply_opcode = 1;
    const unsigned char start_wire[] = {255, 90, 0, 12, 64, 255, 9, 17, 66, 129, 1, 126};
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 1) == sizeof(start_wire));
    assert(!memcmp(out, start_wire, sizeof(start_wire)) && !s.core.reply_size);
    wlan_iap2_tunnel_complete_send(&s, 1, 2);
    reply_opcode = 5;
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 3));
    const unsigned char ack_wire[] = {255, 90, 0, 9, 64, 9, 255, 0, 86};
    assert(wlan_iap2_tunnel_feed(&s, ack_wire, sizeof(ack_wire), 4));
    const unsigned char success_wire[] = {255, 90, 0, 12, 64, 0, 9, 17, 65, 129, 5, 122};
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 5) == sizeof(success_wire));
    assert(!memcmp(out, success_wire, sizeof(success_wire)) && !s.core.reply_size);
    wlan_iap2_tunnel_complete_send(&s, 1, 6);
    wlan_iap2_tunnel_finish(&s);
    reply_opcode = 1;
    s.core.waiting = 0;
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 7) && reply_opcode == 1);
    wlan_iap2_tunnel_clear(&s);
    puts("Cover art: SYN negotiation, auth gating, split frames, shared ACK/sequence, duplicates "
         "and finish PASS");
    return 0;
}
