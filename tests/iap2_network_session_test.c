#include "../src/carplay_manager/wlan/iap2_tunnel_session.h"
#include "../src/common/iap2/iap2_carplay_control.h"
#include "../src/common/iap2/iap2_identity.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static const unsigned char id[] = {64, 64, 0, 6, 29, 1};
static unsigned char check(const unsigned char *p, size_t n) {
    unsigned s = 0;
    while (n--) {
        s += *p++;
    }
    return (unsigned char)-s;
}
static size_t frame(unsigned char *p, unsigned ctl, unsigned seq, unsigned ack, unsigned session,
                    const unsigned char *body, size_t n) {
    size_t len = n ? n + 10 : 9;
    p[0] = 255;
    p[1] = 90;
    p[2] = (unsigned char)(len >> 8);
    p[3] = (unsigned char)len;
    p[4] = (unsigned char)ctl;
    p[5] = (unsigned char)seq;
    p[6] = (unsigned char)ack;
    p[7] = (unsigned char)session;
    p[8] = check(p, 8);
    if (n) {
        memcpy(p + 9, body, n);
        p[len - 1] = check(body, n);
    }
    return len;
}
static void start_identity(struct wlan_iap2_tunnel_session *s, unsigned version,
                           unsigned retransmissions, const unsigned char *identity,
                           size_t identity_n) {
    const unsigned char *out;
    unsigned char wire[32], sync[] = {1, 1, 0, 64, 0, 0, 0, 0, 0, 0, 10, 0, 2};
    size_t n, i;
    assert(wlan_iap2_tunnel_init(s, identity, identity_n, 0));
    n = wlan_iap2_tunnel_prepare_send(s, &out, 1);
    assert(n == 6);
    memcpy(wire, out, 6);
    wlan_iap2_tunnel_complete_send(s, 1, 2);
    for (i = 0; i < 6; i++) {
        assert(wlan_iap2_tunnel_feed(s, wire + i, 1, 3));
    }
    assert(wlan_iap2_tunnel_prepare_send(s, &out, 4) == 23);
    assert(out[21] == 2);
    wlan_iap2_tunnel_complete_send(s, 1, 5);
    sync[12] = (unsigned char)version;
    sync[8] = (unsigned char)retransmissions;
    n = frame(wire, 0xc0, 255, 99, 0, sync, sizeof(sync));
    assert(wlan_iap2_tunnel_feed(s, wire, n, 6));
    assert(s->core.received_packets == 1 && s->core.last_packet_flags == 0xc0 &&
           s->core.last_packet_sequence == 255 && s->core.last_packet_ack == 99);
    assert(wlan_iap2_tunnel_prepare_send(s, &out, 7) == 9);
    wlan_iap2_tunnel_complete_send(s, 1, 8);
    assert(s->core.peer_ack && s->core.version == version);
    assert(s->core.peer_retx == retransmissions);
}
static void start_with_retransmissions(struct wlan_iap2_tunnel_session *s, unsigned version,
                                       unsigned retransmissions) {
    start_identity(s, version, retransmissions, id, sizeof(id));
}
static void start(struct wlan_iap2_tunnel_session *s, unsigned version) {
    start_with_retransmissions(s, version, 0);
}
static int message(struct wlan_iap2_tunnel_session *s, unsigned seq, unsigned mid) {
    unsigned char wire[32], body[] = {64, 64, 0, 6, 0, 0};
    size_t n;
    body[4] = (unsigned char)(mid >> 8);
    body[5] = (unsigned char)mid;
    n = frame(wire, 0x40, seq, 99, 10, body, 6);
    return wlan_iap2_tunnel_feed(s, wire, n, 10);
}
static void negotiated_ack_policy(unsigned version) {
    struct wlan_iap2_tunnel_session s;
    const unsigned char *out;
    unsigned char wire[9];
    unsigned retransmissions;
    for (retransmissions = 0; retransmissions <= 1; retransmissions++) {
        start_with_retransmissions(&s, version, retransmissions);
        assert(message(&s, 0, 0x1d00));
        assert(wlan_iap2_tunnel_prepare_send(&s, &out, 11) == 9);
        wlan_iap2_tunnel_complete_send(&s, 1, 12);
        assert(wlan_iap2_tunnel_prepare_send(&s, &out, 13) == 16);
        assert(s.core.waiting == retransmissions);
        wlan_iap2_tunnel_complete_send(&s, 1, 14);
        if (retransmissions) {
            /* An old ACK cannot complete the newly sent sequence 100. */
            assert(wlan_iap2_tunnel_feed(&s, wire, frame(wire, 0x40, 0, 99, 0, NULL, 0), 15));
            assert(s.core.waiting && s.core.waiting_sequence == 100);
            assert(wlan_iap2_tunnel_feed(&s, wire, frame(wire, 0x40, 0, 100, 0, NULL, 0), 16));
        }
        assert(!s.core.waiting && !s.tx_n);
        /* Zero-retransmission peer sent no link ACK at all; no ACK timeout. */
        assert(wlan_iap2_tunnel_tick(&s, 5014) && !wlan_iap2_tunnel_error_code(&s));
        assert(!s.core.auth_success && !s.ready); /* Never infer MFi success. */
        wlan_iap2_tunnel_clear(&s);
    }
}
static void application_ack_completion(unsigned version) {
    for (unsigned acknowledgments = 0; acknowledgments <= 1; ++acknowledgments) {
        struct wlan_iap2_tunnel_session s;
        const unsigned char *out;
        unsigned char wire[9];
        start_with_retransmissions(&s, version, acknowledgments);
        s.core.identify_accepted = s.core.auth_success = 1;
        uint64_t now = 10;
        assert(wlan_iap2_tunnel_prepare_send(&s, &out, now++) > 0);
        assert(s.scheduler.pending == IAP2_SCHEDULE_SUBSCRIBE && !s.scheduler.subscriptions);
        /* Finish during a fragmented Start: its eventual Stop must include it. */
        wlan_iap2_tunnel_finish(&s);
        assert(!s.scheduler.stop_done);
        for (;;) {
            unsigned sequence = s.core.tx_sequence;
            unsigned final = s.tx_final;
            wlan_iap2_tunnel_complete_send(&s, 1, now++);
            assert(!wlan_iap2_tunnel_error_code(&s));
            if (acknowledgments) {
                assert(!s.scheduler.subscriptions && !s.scheduler.stop_done);
                assert(!wlan_iap2_tunnel_prepare_send(&s, &out, now++));
                /* Stale ACK cannot retire the subscription. */
                assert(wlan_iap2_tunnel_feed(
                    &s, wire, frame(wire, 0x40, 0, (sequence - 1) & 255, 0, NULL, 0), now++));
                assert(wlan_iap2_tunnel_tick(&s, now++) && !s.scheduler.subscriptions);
                assert(wlan_iap2_tunnel_feed(&s, wire, frame(wire, 0x40, 0, sequence, 0, NULL, 0),
                                             now++));
                assert(wlan_iap2_tunnel_tick(&s, now++));
            }
            if (final) {
                break;
            }
            assert(!s.scheduler.subscriptions);
            assert(wlan_iap2_tunnel_prepare_send(&s, &out, now++) > 0);
        }
        assert(s.scheduler.subscriptions == 1 && !s.scheduler.stop_done);
        assert(wlan_iap2_tunnel_prepare_send(&s, &out, now++) == 16);
        static const unsigned char stop[] = {0x40, 0x40, 0, 6, 0x50, 2};
        assert(!memcmp(out + 9, stop, sizeof(stop)));
        unsigned sequence = s.core.tx_sequence;
        wlan_iap2_tunnel_complete_send(&s, 1, now++);
        if (acknowledgments) {
            assert(!s.scheduler.stop_done);
            assert(
                wlan_iap2_tunnel_feed(&s, wire, frame(wire, 0x40, 0, sequence, 0, NULL, 0), now++));
            assert(wlan_iap2_tunnel_tick(&s, now++));
        }
        assert(s.scheduler.stop_done && s.scheduler.subscriptions == 1 && !s.ready);
        wlan_iap2_tunnel_clear(&s);
    }
}
struct phone_capture {
    unsigned count;
    struct iap2_phone_state states[2];
};
static int phone_callback(void *context, uint64_t epoch, const struct iap2_phone_state *state,
                          enum iap2_phone_family family) {
    struct phone_capture *capture = context;
    assert(epoch == 123 && family == IAP2_PHONE_CALLS && capture->count < 2);
    capture->states[capture->count++] = *state;
    return 1;
}
static void common_application_placeholders(void) {
    struct wlan_iap2_tunnel_session s;
    /* Independent literal stock receive IDs; no production registry oracle. */
    const unsigned ids[] = {0x4e09, 0x4e0a, 0x4e0c, 0xfffa, 0xfffc, 0x4c01,
                            0x4c04, 0x5201, 0x5202, 0x5204, 0xea00, 0xea01};
    start(&s, 2);
    s.core.identify_accepted = s.core.auth_success = 1;
    for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        assert(message(&s, i, ids[i]));
    }
    /* Route guidance (registry indexes 11-13) has a consumer, not a stub. */
    assert(s.app.stub_seen == 0x18607u && !s.error && !s.phone_rejected);
    assert(!s.app.phone.calls.valid && !s.app.now_playing.revisions[IAP2_NP_TRACK]);
    wlan_iap2_tunnel_clear(&s);
    assert(!s.app.stub_seen);
}
static void phone_messages_and_stops(void) {
    struct wlan_iap2_tunnel_session session;
    struct phone_capture capture = {0};
    unsigned char wire[128];
    /* Two complete CSMs in one transport feed: both reach the consumer. */
    const unsigned char bodies[] = {0x40, 0x40, 0, 17,  0x41, 0x55, 0,    5, 0,   2,    2,    0,
                                    6,    0,    4, 'a', 0,    0x40, 0x40, 0, 17,  0x41, 0x55, 0,
                                    5,    0,    2, 4,   0,    6,    0,    4, 'a', 0};
    /* Subscription order; StopRouteGuidanceUpdates names component 0x0010. */
    const unsigned char stops[] = {0x40, 0x40, 0,    6,    0x50, 2,    0x40, 0x40, 0,    6, 0xae,
                                   2,    0x40, 0x40, 0,    6,    0x41, 0x59, 0x40, 0x40, 0, 6,
                                   0x41, 0x56, 0x40, 0x40, 0,    12,   0x52, 3,    0,    6, 0,
                                   0,    0,    0x10, 0x40, 0x40, 0,    6,    0x41, 0x72};
    const unsigned char *out;
    start(&session, 2);
    session.core.identify_accepted = session.core.auth_success = 1;
    session.scheduler.subscriptions = IAP2_CARPLAY_SUBSCRIPTION_COUNT;
    session.phone_epoch = 123;
    session.phone_context = &capture;
    session.phone_update = phone_callback;
    size_t n = frame(wire, 0x40, 0, 99, 10, bodies, sizeof(bodies));
    assert(wlan_iap2_tunnel_feed(&session, wire, n, 10) && capture.count == 2);
    assert(capture.states[0].calls.count == 1 && capture.states[0].calls.items[0].status == 2);
    assert(capture.states[1].calls.items[0].status == 4);
    assert(capture.states[1].revisions[IAP2_PHONE_CALLS] == 2);
    memset(wire, 0, sizeof(wire));
    assert(!strcmp(capture.states[0].calls.items[0].uuid, "a"));
    assert(wlan_iap2_tunnel_prepare_send(&session, &out, 11) == 9);
    wlan_iap2_tunnel_complete_send(&session, 1, 12);
    wlan_iap2_tunnel_finish(&session);
    assert(!session.app.phone.calls.valid && !session.phone_update && !session.scheduler.stop_done);
    assert(wlan_iap2_tunnel_prepare_send(&session, &out, 13) == sizeof(stops) + 10);
    assert(!memcmp(out + 9, stops, sizeof(stops)) && !session.scheduler.stop_done);
    wlan_iap2_tunnel_complete_send(&session, 1, 14);
    assert(session.scheduler.stop_done && !session.ready &&
           session.scheduler.subscriptions == IAP2_CARPLAY_SUBSCRIPTION_COUNT);
    assert(!wlan_iap2_tunnel_prepare_send(&session, &out, 15));
    wlan_iap2_tunnel_clear(&session);
    assert(!session.phone_epoch && !session.phone_context && !session.app.phone.calls.valid);
    /* Starts not yet written must not acquire a matching Stop. */
    for (unsigned subscriptions = 1; subscriptions <= IAP2_CARPLAY_SUBSCRIPTION_COUNT;
         ++subscriptions) {
        start(&session, 2);
        session.core.identify_accepted = session.core.auth_success = 1;
        session.scheduler.subscriptions = subscriptions;
        session.bootstrap_complete = 1;
        wlan_iap2_tunnel_finish(&session);
        n = wlan_iap2_tunnel_prepare_send(&session, &out, 10);
        size_t stop_bytes = subscriptions > IAP2_CARPLAY_SUBSCRIPTION_ROUTE_GUIDANCE
                                ? sizeof(stops) - (subscriptions == IAP2_CARPLAY_SUBSCRIPTION_LISTS
                                                       ? IAP2_CONTROL_CSM_HEADER_BYTES
                                                       : 0)
                                : subscriptions * IAP2_CONTROL_CSM_HEADER_BYTES;
        assert(n == 10 + stop_bytes && !memcmp(out + 9, stops, n - 10));
        wlan_iap2_tunnel_complete_send(&session, 1, 11);
        assert(session.scheduler.stop_done);
    }
    start(&session, 2);
    wlan_iap2_tunnel_finish(&session);
    assert(session.scheduler.stop_done);
}
struct music_capture {
    unsigned count;
    struct iap2_now_playing_state states[2];
};
static int music_callback(void *context, uint64_t epoch,
                          const struct iap2_now_playing_state *state) {
    struct music_capture *capture = context;
    assert(epoch == 123 && capture->count < 2);
    capture->states[capture->count++] = *state;
    return 1;
}
static void music_messages(void) {
    struct wlan_iap2_tunnel_session s;
    struct music_capture capture = {0};
    unsigned char wire[128];
    const unsigned char payload[] = {0x40, 0x40, 0, 15, 0x50, 1, 0, 9, 0, 1, 0, 5, 0, 0, 1,
                                     0x40, 0x40, 0, 15, 0x50, 1, 0, 9, 0, 1, 0, 5, 0, 0, 2};
    start(&s, 2);
    s.core.identify_accepted = s.core.auth_success = 1;
    s.scheduler.subscriptions = IAP2_CARPLAY_SUBSCRIPTION_COUNT;
    s.bootstrap_complete = 1;
    s.phone_epoch = 123;
    s.now_playing_update = music_callback;
    s.now_playing_context = &capture;
    assert(wlan_iap2_tunnel_feed(&s, wire, frame(wire, 0x40, 0, 99, 10, payload, sizeof(payload)),
                                 10));
    assert(capture.count == 2 && capture.states[0].playback.status == 1 &&
           capture.states[1].playback.status == 2);
    assert(capture.states[1].revisions[1] == 2);
    wlan_iap2_tunnel_finish(&s);
    assert(!s.now_playing_update && !s.app.now_playing.playback.present);
    assert(wlan_iap2_tunnel_feed(
        &s, wire, frame(wire, 0x40, s.core.rx_sequence + 1, 99, 10, payload, sizeof(payload)), 11));
    assert(capture.count == 2);
    wlan_iap2_tunnel_clear(&s);
}
static void ignored_subscription_updates(void) {
    struct iap2_core core, before;
    const unsigned char updates[][6] = {
        {0x40, 0x40, 0, 6, 0x50, 1},    {0x40, 0x40, 0, 6, 0x52, 1},
        {0x40, 0x40, 0, 6, 0x52, 2},    {0x40, 0x40, 0, 6, 0xae, 1},
        {0x40, 0x40, 0, 6, 0x41, 0x58}, {0x40, 0x40, 0, 6, 0x41, 0x55}};
    unsigned i;
    iap2_core_init(&core, IAP2_CORE_CONTROL | IAP2_CORE_AUTH | IAP2_CORE_NETWORK);
    /* An unrelated update must not alter an in-flight authentication request. */
    core.backend_request = 1;
    before = core;
    for (i = 0; i < sizeof(updates) / sizeof(updates[0]); ++i) {
        assert(iap2_core_handle_control_message(&core, updates[i], sizeof(updates[i])));
        assert(!memcmp(&core, &before, sizeof(core)));
    }
}
static void long_application_session(unsigned version) {
    enum { APPLICATION_UPDATE_TEST_COUNT = 2048 };
    struct wlan_iap2_tunnel_session s;
    const unsigned char *out;
    unsigned char wire[32];
    /* Independent literal CSM: NowPlayingUpdate, playback group, elapsed time.
     * The second vector is a well-framed unsupported application message. */
    const unsigned char now_playing[] = {0x40, 0x40, 0, 18, 0x50, 1, 0, 12, 0,
                                         1,    0,    8, 0,  1,    0, 0, 0,  0};
    const unsigned char unsupported[] = {0x40, 0x40, 0, 6, 0x7f, 0xfe};
    const unsigned char forged_success[] = {0x40, 0x40, 0, 6, 0xaa, 5};
    uint64_t now = 10;
    unsigned i;
    size_t n;
    start(&s, version);
    /* Isolate ongoing transport behavior with an already authorized session.
     * Existing tests separately exercise authentication and subscriptions. */
    s.core.identify_sent = s.core.identify_accepted = 1;
    s.core.signature_sent = s.core.auth_success = 1;
    s.scheduler.subscriptions = IAP2_CARPLAY_SUBSCRIPTION_COUNT;
    assert(wlan_iap2_tunnel_tick(&s, now) && s.ready);
    for (i = 0; i < APPLICATION_UPDATE_TEST_COUNT; ++i) {
        const unsigned char *body = i % 2 ? unsupported : now_playing;
        size_t bytes = i % 2 ? sizeof(unsupported) : sizeof(now_playing);
        n = frame(wire, 0x40, (s.core.rx_sequence + 1) & 255, 99, 10, body, bytes);
        assert(wlan_iap2_tunnel_feed(&s, wire, n, now));
        assert(wlan_iap2_tunnel_prepare_send(&s, &out, now) == 9);
        assert(out[6] == s.core.rx_sequence);
        wlan_iap2_tunnel_complete_send(&s, 1, now + 1);
        assert(s.ready && !wlan_iap2_tunnel_error_code(&s) && !s.core.csm_used);
        now += 2;
    }
    assert(s.messages == APPLICATION_UPDATE_TEST_COUNT);
    assert(s.core.control_packets == APPLICATION_UPDATE_TEST_COUNT);
    assert(s.last_message == 0x7ffe);
    /* Removing the quota must not accept repeated authentication success. */
    n = frame(wire, 0x40, (s.core.rx_sequence + 1) & 255, 99, 10, forged_success,
              sizeof(forged_success));
    assert(!wlan_iap2_tunnel_feed(&s, wire, n, now));
    assert(s.core.error == IAP2_CORE_ERROR_INVALID_AUTHENTICATION_SUCCESS && !s.ready);
    wlan_iap2_tunnel_clear(&s);
}
/* Authorize locally: these tests exercise adapter deadlines, not MFi. */
static void authorize(struct wlan_iap2_tunnel_session *s) {
    s->core.identify_sent = s->core.identify_accepted = 1;
    s->core.signature_sent = s->core.auth_success = 1;
    s->scheduler.subscriptions = IAP2_CARPLAY_SUBSCRIPTION_COUNT;
}
static const unsigned char wifi_request[] = {0x40, 0x40, 0, 6, 0x57, 2};
static const unsigned char availability[] = {0x40, 0x40, 0, 15, 0x43, 0, 0, 9, 0, 1, 0, 5, 0, 0, 1};
static const unsigned char wifi_response[] = {
    0x40, 0x40, 0,   41,  0x57, 3,   0,   8,   0,   1, 'A', 'P', '1', 0, 0, 17, 0, 2, 't', 'e', 's',
    't',  'p',  'a', 's', 's',  'w', 'o', 'r', 'd', 0, 0,   5,   0,   3, 2, 0,  5, 0, 4,   36};
static void control_feed(struct wlan_iap2_tunnel_session *s, const unsigned char *body, size_t n) {
    unsigned char wire[1024];
    size_t bytes =
        frame(wire, 0x40, (s->core.rx_sequence + 1) & 255, s->core.tx_sequence, 10, body, n);
    assert(wlan_iap2_tunnel_feed(s, wire, bytes, 10));
}
static void control_ack(struct wlan_iap2_tunnel_session *s) {
    const unsigned char *out;
    assert(wlan_iap2_tunnel_prepare_send(s, &out, 10) == 9);
    wlan_iap2_tunnel_complete_send(s, 1, 10);
}
static size_t control_reply(struct wlan_iap2_tunnel_session *s, unsigned char *body) {
    const unsigned char *out;
    unsigned char ack[32];
    size_t bytes = 0, n;
    do {
        n = wlan_iap2_tunnel_prepare_send(s, &out, 10);
        assert(n > 10);
        memcpy(body + bytes, out + 9, n - 10);
        bytes += n - 10;
        wlan_iap2_tunnel_complete_send(s, 1, 10);
        if (s->core.waiting) {
            assert(!s->ready);
            assert(!wlan_iap2_tunnel_prepare_send(s, &out, 10));
            n = frame(ack, 0x40, s->core.rx_sequence, s->core.tx_sequence, 0, NULL, 0);
            assert(wlan_iap2_tunnel_feed(s, ack, n, 10));
        }
    } while (s->core.reply_size);
    return bytes;
}
static void wireless_control(unsigned version) {
    struct wlan_iap2_tunnel_session s;
    struct iap2_control_endpoint ep = {0}, unchanged;
    unsigned char body[1024], invalid[sizeof(wifi_response)], no[sizeof(availability)];
    const unsigned char *out;
    size_t n;
    assert(iap2_control_decode_wifi(wifi_response, sizeof(wifi_response), &ep));
    unchanged = ep;
    memcpy(invalid, wifi_response, sizeof(invalid));
    invalid[sizeof(invalid) - 1] = 0;
    assert(!iap2_control_decode_wifi(invalid, sizeof(invalid), &ep));
    assert(!memcmp(&ep, &unchanged, sizeof(ep)));
    ep.device_id = (struct iap2_control_text){(const unsigned char *)"receiver", 8};
    ep.public_key = (struct iap2_control_text){(const unsigned char *)"public", 6};
    ep.source_version = (struct iap2_control_text){(const unsigned char *)"210.81", 6};
    ep.addresses[0] = (struct iap2_control_text){(const unsigned char *)"192.168.1.1", 11};
    ep.address_count = 1;
    ep.port = 42100;
    start_with_retransmissions(&s, version, 1);
    assert(wlan_iap2_tunnel_set_endpoint(&s, &ep));
    control_feed(&s, wifi_request, sizeof(wifi_request));
    control_ack(&s);
    assert(s.wireless.pending_wifi == 1);
    /* Application replies require Identify/MFi and completed subscriptions. */
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 10));
    control_feed(&s, availability, sizeof(availability));
    control_ack(&s);
    control_feed(&s, wifi_request, sizeof(wifi_request));
    control_ack(&s);
    assert(s.wireless.pending_start && !s.ready);
    authorize(&s);
    s.scheduler.subscriptions = 0;
    assert(wlan_iap2_tunnel_tick(&s, 10) && !s.ready);
    s.core.peer_length = 64; /* Force multi-frame 0x4301, with ACK per fragment. */
    const unsigned bootstrap_ids[] = {0x5000, 0xae00, 0x4157, 0x4154, 0x5200, 0x4170};
    for (unsigned i = 0; i < sizeof(bootstrap_ids) / sizeof(bootstrap_ids[0]); ++i) {
        n = control_reply(&s, body);
        assert(n >= 6 && ((unsigned)body[4] << 8 | body[5]) == bootstrap_ids[i]);
        assert(!s.ready && !s.bootstrap_complete);
    }
    /* Both pending Wi-Fi replies must precede Start, including link ACKs. */
    for (unsigned i = 0; i < 2; ++i) {
        n = control_reply(&s, body);
        assert(n == sizeof(wifi_response) && !memcmp(body, wifi_response, n));
        assert(!s.ready && !s.wireless.starts);
    }
    n = control_reply(&s, body);
    const unsigned char expected_start[] = {
        0x40, 0x40, 0,   104, 0x43, 1,   0,   55,   0,    1,   0,   8,   0,   0,   'A',
        'P',  '1',  0,   0,   17,   0,   1,   't',  'e',  's', 't', 'p', 'a', 's', 's',
        'w',  'o',  'r', 'd', 0,    0,   5,   0,    2,    36,  0,   16,  0,   3,   '1',
        '9',  '2',  '.', '1', '6',  '8', '.', '1',  '.',  '1', 0,   0,   5,   0,   4,
        2,    0,    8,   0,   2,    0,   0,   0xa4, 0x74, 0,   13,  0,   3,   'r', 'e',
        'c',  'e',  'i', 'v', 'e',  'r', 0,   0,    11,   0,   4,   'p', 'u', 'b', 'l',
        'i',  'c',  0,   0,   11,   0,   5,   '2',  '1',  '0', '.', '8', '1', 0};
    assert(n == sizeof(expected_start) && !memcmp(body, expected_start, n));
    assert(wlan_iap2_tunnel_tick(&s, 10) && s.ready);
    /* Repeated availability cannot generate another Start in this epoch. */
    control_feed(&s, availability, sizeof(availability));
    control_ack(&s);
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 10));
    for (unsigned i = 0; i < 8; ++i) {
        control_feed(&s, wifi_request, sizeof(wifi_request));
        control_ack(&s);
        if (i < 3) {
            n = control_reply(&s, body);
            assert(n == sizeof(wifi_response) && !memcmp(body, wifi_response, n));
        } else {
            assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 10));
        }
    }
    assert(s.wireless.pre_wifi == 5);
    const unsigned char transport[] = {0x40, 0x40, 0,   28,  0x4e, 0x0e, 0,   22,  0,   0,
                                       '0',  '2',  ':', '0', '0',  ':',  '0', '0', ':', '0',
                                       '0',  ':',  '0', '0', ':',  '0',  '1', 0};
    control_feed(&s, transport, sizeof(transport));
    control_ack(&s);
    assert(s.wireless.transport);
    n = control_reply(&s, body);
    assert(n == sizeof(wifi_response) && !memcmp(body, wifi_response, n));
    control_feed(&s, wifi_request, sizeof(wifi_request));
    control_ack(&s);
    n = control_reply(&s, body);
    assert(n == sizeof(wifi_response) && !memcmp(body, wifi_response, n));
    control_feed(&s, wifi_request, sizeof(wifi_request));
    control_ack(&s);
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 10) && s.wireless.post_wifi == 2);
    const unsigned char unavailable[] = {0x40, 0x40, 0, 11, 0x4e, 0x0d, 0, 5, 0, 0, 0};
    control_feed(&s, wifi_request, sizeof(wifi_request));
    control_ack(&s);
    control_feed(&s, unavailable, sizeof(unavailable));
    control_ack(&s);
    assert(s.wireless.unavailable && !s.wireless.pending_wifi);
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 10));
    wlan_iap2_tunnel_clear(&s);
    assert(!s.endpoint_set && !s.wireless.starts && !s.wireless.pending_wifi);
    start(&s, version);
    assert(wlan_iap2_tunnel_set_endpoint(&s, &ep));
    memcpy(no, availability, sizeof(no));
    no[sizeof(no) - 1] = 0;
    control_feed(&s, availability, sizeof(availability));
    control_ack(&s);
    control_feed(&s, no, sizeof(no));
    control_ack(&s);
    authorize(&s);
    assert(!s.wireless.pending_start && !wlan_iap2_tunnel_prepare_send(&s, &out, 10));
    no[sizeof(no) - 1] = 2;
    unsigned char wire[128];
    n = frame(wire, 0x40, (s.core.rx_sequence + 1) & 255, s.core.tx_sequence, 10, no, sizeof(no));
    assert(!wlan_iap2_tunnel_feed(&s, wire, n, 10));
    assert(s.error == IAP2_NETWORK_ERROR_WIRELESS_CONTROL);
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 10));
}
static void bootstrap_readiness_and_reset(void) {
    struct wlan_iap2_tunnel_session s;
    const unsigned char *out;
    start(&s, 2);
    assert(!s.bootstrap_complete);
    authorize(&s);
    assert(wlan_iap2_tunnel_tick(&s, 10) && s.ready && s.bootstrap_complete);
    wlan_iap2_tunnel_clear(&s);
    assert(!s.bootstrap_complete);
    assert(wlan_iap2_tunnel_init(&s, id, sizeof(id), 20));
    assert(!s.bootstrap_complete);

    /* Pending ACK keeps tick unready; complete_send first reaches readiness. */
    start(&s, 2);
    s.ack_due = 1;
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 10) == 9);
    authorize(&s);
    assert(wlan_iap2_tunnel_tick(&s, 11) && !s.ready && !s.bootstrap_complete);
    wlan_iap2_tunnel_complete_send(&s, 1, 12);
    assert(s.ready && s.bootstrap_complete && !wlan_iap2_tunnel_error_code(&s));
    /* Init must reset a latched flag even without a preceding clear. */
    assert(wlan_iap2_tunnel_init(&s, id, sizeof(id), 20));
    assert(!s.bootstrap_complete);
    assert(wlan_iap2_tunnel_tick(&s, s.start + 120000));
    assert(!wlan_iap2_tunnel_tick(&s, s.start + 120001));
    assert(s.error == IAP2_NETWORK_ERROR_SESSION_TIMEOUT);
    wlan_iap2_tunnel_clear(&s);
}
static void established_session_deadlines(unsigned version) {
    struct wlan_iap2_tunnel_session s;
    const unsigned char *out;
    unsigned char wire[32];
    const unsigned char update[] = {0x40, 0x40, 0, 6, 0x50, 1};
    uint64_t now;
    size_t n;
    start(&s, version);
    authorize(&s);
    assert(wlan_iap2_tunnel_tick(&s, 10) && s.ready && s.bootstrap_complete);
    now = s.start + 120001;
    /* An ordinary update needs an ACK after the bootstrap deadline. */
    n = frame(wire, 0x40, 0, 99, 10, update, sizeof(update));
    assert(wlan_iap2_tunnel_feed(&s, wire, n, now));
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, now) == 9);
    assert(out[6] == s.core.rx_sequence);
    assert(wlan_iap2_tunnel_tick(&s, now + 1) && !s.ready && s.bootstrap_complete);
    assert(wlan_iap2_tunnel_tick(&s, now + 2) && !s.ready && s.bootstrap_complete);
    wlan_iap2_tunnel_complete_send(&s, 1, now + 2);
    assert(!s.tx_n && s.ready && s.bootstrap_complete && !wlan_iap2_tunnel_error_code(&s));

    /* A data reply also survives a 2 ms wait for the peer's ACK. */
    now += 3;
    s.core.peer_retx = 1;
    s.core.reply_size = (unsigned)iap2_carplay_subscription(IAP2_CARPLAY_SUBSCRIPTION_POWER,
                                                            s.core.reply, sizeof(s.core.reply));
    assert(s.core.reply_size);
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, now));
    assert(s.core.waiting);
    wlan_iap2_tunnel_complete_send(&s, 1, now);
    assert(!s.ready && s.bootstrap_complete && !s.tx_n);
    assert(wlan_iap2_tunnel_tick(&s, now + 1));
    assert(wlan_iap2_tunnel_tick(&s, now + 2));
    n = frame(wire, 0x40, s.core.rx_sequence, s.core.waiting_sequence, 0, NULL, 0);
    assert(wlan_iap2_tunnel_feed(&s, wire, n, now + 2));
    assert(wlan_iap2_tunnel_tick(&s, now + 2) && s.ready && !s.core.waiting);

    /* A lost peer ACK still expires at the existing send/ACK deadline. */
    now += 3;
    s.core.reply_size = (unsigned)iap2_carplay_subscription(IAP2_CARPLAY_SUBSCRIPTION_POWER,
                                                            s.core.reply, sizeof(s.core.reply));
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, now));
    wlan_iap2_tunnel_complete_send(&s, 1, now);
    assert(s.core.waiting && !s.ready && s.bootstrap_complete && !s.tx_n);
    assert(wlan_iap2_tunnel_tick(&s, now + 5000));
    assert(!wlan_iap2_tunnel_tick(&s, now + 5001));
    assert(s.error == IAP2_NETWORK_ERROR_SEND_ACK_TIMEOUT && !s.core.error);
    assert(s.bootstrap_complete);
    wlan_iap2_tunnel_clear(&s);
}
static int vehicle_source(void *context, struct cm_vehicle_measurements *out) {
    *out = *(const struct cm_vehicle_measurements *)context;
    return 1;
}
static void vehicle_request(struct wlan_iap2_tunnel_session *s, const unsigned char *message,
                            size_t n, uint64_t now) {
    unsigned char wire[256];
    size_t bytes =
        frame(wire, 0x40, (s->core.rx_sequence + 1) & 255, s->core.tx_sequence, 10, message, n);
    assert(wlan_iap2_tunnel_feed(s, wire, bytes, now));
}
static size_t vehicle_reply(struct wlan_iap2_tunnel_session *s, unsigned char *body, uint64_t now) {
    size_t used = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned char *wire;
        size_t n = wlan_iap2_tunnel_prepare_send(s, &wire, now++);
        if (!n) {
            return used;
        }
        if (n > 10) {
            memcpy(body + used, wire + 9, n - 10);
            used += n - 10;
            assert(used < 1024);
        }
        wlan_iap2_tunnel_complete_send(s, 1, now++);
        if (used && !s->core.reply_size) {
            return used;
        }
    }
    assert(!"vehicle reply exceeded fragment budget");
    return 0;
}
static void vehicle_application(void) {
    struct wlan_iap2_tunnel_session s;
    struct cm_vehicle_measurements m;
    unsigned char base[1024] = {0x40, 0x40, 0, 0, 0x1d, 1, 0, 4, 0, 6, 0, 4, 0, 7};
    unsigned char identity[1024], reply[1024];
    size_t n = 14 + iap2_identity_application_components(base + 14, sizeof(base) - 14);
    base[2] = (unsigned char)(n >> 8);
    base[3] = (unsigned char)n;
    n = iap2_identity_add_vehicle(base, n, 1, 3, identity, sizeof(identity));
    assert(n);
    start_identity(&s, 2, 0, identity, n);
    memset(&m, 0, sizeof(m));
    m.generation = 1;
    m.status.valid = 3;
    m.status.range_km = 412;
    m.status.temperature_deci_c = -6;
    s.phone_epoch = 77;
    s.vehicle_read = vehicle_source;
    s.vehicle_context = &m;
    const unsigned char status_start[] = {0x40, 0x40, 0, 14, 0xa1, 0, 0, 4, 0, 3, 0, 4, 0, 4};
    const unsigned char status_stop[] = {0x40, 0x40, 0, 6, 0xa1, 2};
    const unsigned char gga_start[] = {0x40, 0x40, 0, 10, 0xff, 0xfa, 0, 4, 0, 1};
    const unsigned char speed_start[] = {0x40, 0x40, 0, 10, 0xff, 0xfa, 0, 4, 0, 4};
    const unsigned char location_stop[] = {0x40, 0x40, 0, 6, 0xff, 0xfc};
    /* An application Start before MFi/Identify acceptance cannot create state. */
    vehicle_request(&s, status_start, sizeof(status_start), 10);
    assert(!s.vehicle.epoch);
    assert(!vehicle_reply(&s, reply, 11));
    authorize(&s);
    vehicle_request(&s, status_start, sizeof(status_start), 20);
    n = vehicle_reply(&s, reply, 21);
    const unsigned char first[] = {0x40, 0x40, 0,    18, 0xa1, 1, 0, 6,    0,
                                   3,    1,    0x9c, 0,  6,    0, 4, 0xff, 0xff};
    assert(n == sizeof(first) && !memcmp(reply, first, n));
    m.status.range_km = 411;
    assert(!vehicle_reply(&s, reply, 200));
    m.status.range_km = 410;
    assert(vehicle_reply(&s, reply, 1023) == sizeof(first) && reply[11] == 0x9a);
    m.generation = 2;
    m.status.range_km = 409;
    assert(!vehicle_reply(&s, reply, 1200));
    assert(vehicle_reply(&s, reply, 2025) == sizeof(first) && reply[11] == 0x99);
    vehicle_request(&s, status_stop, sizeof(status_stop), 2100);
    assert(!vehicle_reply(&s, reply, 2101));
    const char gga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
    memcpy(m.gga.sentence, gga, sizeof(gga));
    m.gga.size = sizeof(gga) - 1;
    m.gga.revision = 1;
    m.gga.observed_ms = 2300;
    vehicle_request(&s, gga_start, sizeof(gga_start), 2300);
    n = vehicle_reply(&s, reply, 2301);
    assert(n == 10 + sizeof(gga) && reply[4] == 0xff && reply[5] == 0xfb);
    assert(!memcmp(reply + 6, "\0\106\0\0", 4) && !memcmp(reply + 10, gga, sizeof(gga)));
    vehicle_request(&s, location_stop, sizeof(location_stop), 2400);
    assert(!vehicle_reply(&s, reply, 2401));
    m.gga.revision = 2;
    m.gga.observed_ms = 2500;
    assert(!vehicle_reply(&s, reply, 2500));
    m.speed_valid = 1;
    m.speed_mm_s = 10000;
    m.speed_observed_ms = 2600;
    vehicle_request(&s, speed_start, sizeof(speed_start), 2600);
    assert(!vehicle_reply(&s, reply, 2601));
    for (unsigned now = 2800; now <= 3400; now += 200) {
        m.speed_observed_ms = now;
        assert(!vehicle_reply(&s, reply, now));
    }
    m.speed_observed_ms = 3600;
    n = vehicle_reply(&s, reply, 3601);
    assert(n > 10 && reply[4] == 0xff && reply[5] == 0xfb && !memcmp(reply + 10, "$PASCD,", 7));
    assert(strstr((char *)reply + 10, ",C,U,0,") && strstr((char *)reply + 10, ",10.000"));
    vehicle_request(&s, location_stop, sizeof(location_stop), 3700);
    assert(!vehicle_reply(&s, reply, 3701) && !vehicle_reply(&s, reply, 5000));
    wlan_iap2_tunnel_finish(&s);
    assert(!s.vehicle.epoch && !s.vehicle_read);
    wlan_iap2_tunnel_clear(&s);
}
int main(void) {
    application_ack_completion(1);
    application_ack_completion(2);
    vehicle_application();
    wireless_control(1);
    wireless_control(2);
    struct wlan_iap2_tunnel_session s;
    const unsigned char *out;
    unsigned char p[32], body[] = {64, 64, 0, 6, 29, 0};
    size_t n;
    bootstrap_readiness_and_reset();
    negotiated_ack_policy(1);
    negotiated_ack_policy(2);
    established_session_deadlines(1);
    established_session_deadlines(2);
    ignored_subscription_updates();
    phone_messages_and_stops();
    common_application_placeholders();
    music_messages();
    long_application_session(1);
    long_application_session(2);
    start(&s, 1);
    assert(message(&s, 0, 0x1d00));
    assert(s.core.identify_requested == 1);
    assert(message(&s, 0, 0x1d00));
    assert(s.core.duplicate_packets == 1 && s.core.identify_requested == 1);
    assert(!message(&s, 0, 0xaa00) && s.core.error == IAP2_CORE_ERROR_CHANGED_DUPLICATE);
    wlan_iap2_tunnel_clear(&s);
    start(&s, 2);
    assert(!message(&s, 1, 0x1d00) && s.core.error == IAP2_CORE_ERROR_SEQUENCE_GAP);
    start(&s, 2);
    assert(!message(&s, 0, 0xaa05) &&
           s.core.error == IAP2_CORE_ERROR_INVALID_AUTHENTICATION_SUCCESS);
    start(&s, 2);
    assert(!message(&s, 0, 0x1d02) &&
           s.core.error == IAP2_CORE_ERROR_INVALID_IDENTIFICATION_ACCEPTANCE);
    start(&s, 2);
    assert(!message(&s, 0, 0xaa02) && s.core.error == IAP2_CORE_ERROR_INVALID_CHALLENGE_REQUEST);
    start(&s, 2);
    assert(message(&s, 0, 0xaa00));
    assert(s.core.backend_request == 1);
    wlan_iap2_tunnel_complete_auth_backend(&s, 0, NULL, 0, 11);
    assert(s.core.error == IAP2_CORE_ERROR_AUTH_BACKEND);
    start(&s, 2);
    assert(message(&s, 0, 0x1d00));
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 11) == 9);
    wlan_iap2_tunnel_complete_send(&s, 1, 12);
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 13) == 16);
    assert(!wlan_iap2_tunnel_tick(&s, 5014) && s.error == IAP2_NETWORK_ERROR_SEND_ACK_TIMEOUT);
    start(&s, 2);
    n = frame(p, 0x40, 0, 99, 10, body, sizeof(body));
    p[8] ^= 1;
    assert(!wlan_iap2_tunnel_feed(&s, p, n, 10) &&
           s.core.error == IAP2_CORE_ERROR_INVALID_FRAME_HEADER);
    start(&s, 2);
    assert(wlan_iap2_tunnel_feed(&s, (const unsigned char *)"\xff", 1, 10));
    assert(!wlan_iap2_tunnel_tick(&s, 5011) && s.error == IAP2_NETWORK_ERROR_PARTIAL_FRAME_TIMEOUT);
    start(&s, 2);
    assert(!wlan_iap2_tunnel_tick(&s, 1) && s.error == IAP2_NETWORK_ERROR_CLOCK_ROLLBACK);
    start(&s, 2);
    assert(!wlan_iap2_tunnel_tick(&s, 120001) && s.error == IAP2_NETWORK_ERROR_SESSION_TIMEOUT);
    /* Adapter failures stay out of the core and survive late completions. */
    assert(!s.core.error && !s.core.auth_stop);
    assert(!strcmp(wlan_iap2_tunnel_failure_name(&s), "IC_ERROR_SESSION_TIMEOUT"));
    assert(!wlan_iap2_tunnel_feed(&s, NULL, 0, 120002));
    wlan_iap2_tunnel_complete_send(&s, 0, 120003);
    wlan_iap2_tunnel_complete_auth_backend(&s, 0, NULL, 0, 120004);
    assert(s.error == IAP2_NETWORK_ERROR_SESSION_TIMEOUT && !s.core.error && !s.ready);
    start(&s, 2);
    wlan_iap2_tunnel_complete_send(&s, 0, 10);
    assert(s.error == IAP2_NETWORK_ERROR_SEND_COMPLETION && !s.core.error);
    assert(!wlan_iap2_tunnel_prepare_send(&s, &out, 11) && !out);
    assert(!wlan_iap2_tunnel_init(&s, NULL, 0, 0));
    assert(s.error == IAP2_NETWORK_ERROR_INVALID_LOCAL_IDENTITY && !s.core.error);
    start(&s, 2);
    assert(!message(&s, 1, 0x1d00));
    wlan_iap2_tunnel_complete_send(&s, 0, 11);
    assert(s.core.error == IAP2_CORE_ERROR_SEQUENCE_GAP && !s.error);
    assert(!strcmp(wlan_iap2_tunnel_failure_name(&s), "IC_ERROR_SEQUENCE_GAP"));
    start(&s, 2);
    body[2] = 0;
    body[3] = 3;
    n = frame(p, 0x40, 0, 99, 10, body, sizeof(body));
    assert(!wlan_iap2_tunnel_feed(&s, p, n, 10));
    /* Coalesced request arriving while response awaits HTTP completion is queued. */
    start(&s, 2);
    assert(message(&s, 0, 0x1d00));
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 11) == 9);
    wlan_iap2_tunnel_complete_send(&s, 1, 12);
    assert(wlan_iap2_tunnel_prepare_send(&s, &out, 13) == 16);
    {
        unsigned char m[] = {64, 64, 0, 6, 29, 2};
        n = frame(p, 0x40, 1, 100, 10, m, sizeof(m));
        assert(wlan_iap2_tunnel_feed(&s, p, n, 14));
        assert(!s.core.identify_accepted);
    }
    wlan_iap2_tunnel_complete_send(&s, 1, 15);
    assert(wlan_iap2_tunnel_tick(&s, 16) && s.core.identify_accepted);
    wlan_iap2_tunnel_clear(&s);
    for (n = 0; n < sizeof(s); n++) {
        assert(((unsigned char *)&s)[n] == 0);
    }
    puts("Network iAP2: v1/v2 peer descriptors, wrap/duplicates, malformed/gap/forged success, "
         "bootstrap/send/ACK deadlines, early reply and erasure passed");
    return 0;
}
