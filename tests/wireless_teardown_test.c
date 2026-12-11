/* Actual receiver dispatch, media cleanup and reply drain on local sockets. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"

/* Test policy: teardown and session close must not block the event loop. */
#define NONBLOCKING_CLOSE_BUDGET_MS 250u
static struct receiver *r;
static int control_peer, video_peer[RX_SCREEN_COUNT];
static const unsigned types[] = {RX_STREAM_MAIN_AUDIO, RX_STREAM_ALT_AUDIO, RX_STREAM_SCREEN_MAIN,
                                 RX_STREAM_SCREEN_CLUSTER};
static void initialise(void) {
    int pair[2];
    memset(r, 0, sizeof(*r));
    receiver_fixture_host(r, 1);
    r->control.fd = r->event.fd = r->listener = -1;
    r->event_listener = r->data_listener = r->data_fd = r->timing_fd = -1;
    r->settings_listener = r->settings_fd = -1;
    r->audio_service.fd = -1;
    for (unsigned i = 0; i < RX_SCREEN_COUNT; i++) {
        r->core.screen[i].owner = -1;
        r->screens[i].video_enabled = 1;
    }
    bt_handoff_child_init(&r->handoff_child);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(nonblock(pair[0]));
    control_peer = pair[1];
    control_connected(r, pair[0]);
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->core.record.accepted = 1;
    r->verify.shared[0] = 0x42;
    r->data_key[0] = 0xa5;
    r->bind_address.s_addr = r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
    r->event.fd = dup(control_peer);
    r->timing_fd = dup(control_peer);
    r->data_fd = dup(control_peer);
    r->data_opened = 1;
}
static void lanes(void) {
    for (unsigned i = 0; i < RX_AUDIO_MEDIA; i++) {
        struct bp_writer w;
        struct bp_view v;
        struct setup_stream stream = {0};
        unsigned keys[2], values[2];
        size_t n;
        bp_init(&w);
        keys[0] = bp_text(&w, "audioFormat");
        values[0] = bp_int(&w, WAC_FORMAT_PCM_S16_16000_MONO);
        keys[1] = bp_text(&w, WFB_CONNECTION_ID);
        values[1] = bp_int(&w, i + 1);
        assert(bp_finish(&w, bp_object(&w, keys, values, 2), &n));
        assert(bp_open(&v, w.bytes, n));
        stream.type = types[i];
        struct ap_setup_descriptor descriptor;
        ap_setup_describe(&v, v.root, wlan_setup_policy(), &descriptor);
        assert(wireless_audio_setup(r, &descriptor, &stream) == RX_AUDIO_SETUP_PENDING);
    }
    for (unsigned i = 0; i < RX_SCREEN_COUNT; i++) {
        int pair[2];
        struct setup_stream stream = {0};
        stream.type = types[RX_AUDIO_MEDIA + i];
        stream.id = RX_AUDIO_MEDIA + i + 1;
        assert(receiver_reserve_setup_id(r, &stream) == AP_HTTP_RESPONSE_OK);
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        /* Silent peer stays open: cleanup must not wait for its EOF. */
        video_peer[i] = pair[1];
        r->core.screen[i].owner = pair[0];
        r->core.screen[i].opened = r->core.screen[i].identity_set = 1;
        r->core.screen[i].id = stream.id;
    }
}
static void selected(const unsigned *selectors, const uint64_t *ids, unsigned count,
                     unsigned status) {
    struct bp_writer w;
    struct ap_http_request q = {0}, reply;
    unsigned entries[RX_SETUP_STREAM_LIMIT], key, value;
    size_t n;
    bp_init(&w);
    for (unsigned i = 0; i < count; i++) {
        unsigned keys[2], values[2];
        keys[0] = bp_text(&w, "type");
        values[0] = bp_int(&w, selectors[i]);
        keys[1] = bp_text(&w, WFB_CONNECTION_ID);
        values[1] = bp_int(&w, ids ? ids[i] : 0);
        entries[i] = bp_object(&w, keys, values, ids ? 2 : 1);
    }
    key = bp_text(&w, "streams");
    value = bp_array(&w, entries, count);
    assert(bp_finish(&w, bp_object(&w, &key, &value, 1), &n));
    q.body = n;
    strcpy(q.cseq, "7");
    uint64_t began = airplay_clock_now_ms();
    strcpy(q.method, AP_HTTP_METHOD_TEARDOWN);
    assert(handle_session(r, &r->control, &q, w.bytes));
    assert(airplay_clock_now_ms() - began < NONBLOCKING_CLOSE_BUDGET_MS);
    unsigned char bytes[512];
    while (r->control.tx_n)
        assert(flush_channel(r, &r->control));
    ssize_t received = recv(control_peer, bytes, sizeof(bytes), 0);
    assert(received > 0 && ap_http_parse(bytes, (size_t)received, &reply) == 1);
    assert((unsigned)strtoul(reply.path, NULL, 10) == status);
    r->control.tx_n = r->control.tx_at = 0;
}
static void malformed_selectors(void) {
    /* Wrong root/array/entry, duplicate root key, missing/wrong type and ID.
     * Valid first selector must survive every bad second selector. */
    for (unsigned variant = 0; variant < 8; variant++) {
        struct bp_writer w;
        struct ap_http_request q = {0}, reply;
        unsigned keys[2], values[2], entries[2], root;
        size_t n;
        bp_init(&w);
        keys[0] = bp_text(&w, "type");
        values[0] = bp_int(&w, RX_STREAM_MAIN_AUDIO);
        entries[0] = bp_object(&w, keys, values, 1);
        values[0] = variant == 4 ? (unsigned)bp_text(&w, "audio")
                                 : (unsigned)bp_int(&w, RX_STREAM_ALT_AUDIO);
        keys[1] = bp_text(&w, WFB_CONNECTION_ID);
        values[1] = bp_text(&w, "invalid-id");
        entries[1] = bp_object(&w, keys, values, variant == 5 ? 2 : variant == 6 ? 0 : 1);
        if (variant == 7) {
            keys[1] = keys[0];
            entries[1] = bp_object(&w, keys, values, 2);
        }
        if (variant == 3)
            entries[1] = bp_int(&w, 0);
        keys[0] = keys[1] = bp_text(&w, "streams");
        values[0] = values[1] = variant == 1 ? (unsigned)bp_text(&w, "invalid-array")
                                             : (unsigned)bp_array(&w, entries, 2);
        root =
            variant == 0 ? values[0] : (unsigned)bp_object(&w, keys, values, variant == 2 ? 2 : 1);
        assert(bp_finish(&w, root, &n));
        q.body = n;
        strcpy(q.method, AP_HTTP_METHOD_TEARDOWN);
        assert(handle_session(r, &r->control, &q, w.bytes));
        assert(ap_http_parse(r->control.tx, r->control.tx_n, &reply) == 1);
        assert((unsigned)strtoul(reply.path, NULL, 10) == AP_HTTP_RESPONSE_BAD_REQUEST);
        r->control.tx_n = r->control.tx_at = 0;
        assert(r->audio[0].state.active && r->audio[1].state.active && r->core.screen[0].opened &&
               r->core.screen[1].opened);
        assert(!cp_session_closing(&r->core.lifetime));
    }
}
static void session_alive(void) {
    assert(cp_phase_authenticated(r->core.lifetime.phase) &&
           cp_phase_in_session(r->core.lifetime.phase) && r->core.record.accepted && !r->terminate);
    assert(r->control.fd >= 0 && r->event.fd >= 0 && r->timing_fd >= 0);
    assert(r->data_fd >= 0 && r->data_opened && r->core.ids.count == 4);
    assert(r->verify.shared[0] == 0x42 && r->data_key[0] == 0xa5);
}
static void cleanup(void) {
    uint64_t began = airplay_clock_now_ms();
    session_close(r);
    assert(airplay_clock_now_ms() - began < NONBLOCKING_CLOSE_BUDGET_MS);
    assert(!wireless_video_has_pending_close(r));
    receiver_fixture_platform_stop(r);
    close(control_peer);
    for (unsigned i = 0; i < RX_SCREEN_COUNT; i++)
        close(video_peer[i]);
}
int main(void) {
    char path[] = "/tmp/wr-teardown-log.XXXXXX";
    int log = mkstemp(path);
    r = calloc(1, sizeof(*r));
    assert(r && log >= 0 && !cp_log_start(log, "WR"));
    /* Each lane independently: all other owners and session resources survive. */
    for (unsigned lane = 0; lane < RX_AUDIO_MEDIA + RX_SCREEN_COUNT; lane++) {
        initialise();
        lanes();
        uint64_t id = lane + 1;
        if (lane == RX_AUDIO_MEDIA + RX_SCREEN_MAIN) {
            r->core.events.transaction[CP_EVENT_COMMAND].pending = r->core.events.sequence = 7;
            r->core.events.transaction[CP_EVENT_COMMAND].deadline = airplay_clock_now_ms() + 1000;
        }
        selected(&types[lane], &id, 1, AP_HTTP_RESPONSE_OK);
        selected(&types[lane], &id, 1, AP_HTTP_RESPONSE_OK);
        selected(&types[lane], NULL, 1, AP_HTTP_RESPONSE_OK);
        session_alive();
        if (lane == RX_AUDIO_MEDIA + RX_SCREEN_MAIN) {
            assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
            assert(r->core.events.transaction[CP_EVENT_COMMAND].pending == 7 &&
                   !r->core.events.transaction[CP_EVENT_TUNNEL].pending &&
                   !r->core.events.transaction[CP_EVENT_VIDEO].pending);
        }
        for (unsigned i = 0; i < RX_AUDIO_MEDIA; i++)
            assert(r->audio[i].state.active == (i != lane));
        for (unsigned i = 0; i < RX_SCREEN_COUNT; i++) {
            assert(r->core.screen[i].opened == (i + RX_AUDIO_MEDIA != lane));
            if (i + RX_AUDIO_MEDIA == lane) {
                char byte;
                assert(recv(video_peer[i], &byte, 1, 0) == 0);
            }
        }
        struct setup_stream stream = {0};
        stream.type = types[lane];
        stream.id = id;
        assert(receiver_reserve_setup_id(r, &stream) == AP_HTTP_RESPONSE_BAD_REQUEST);
        cleanup();
    }
    initialise();
    lanes();
    malformed_selectors();
    unsigned mixed[] = {RX_STREAM_MAIN_AUDIO, RX_STREAM_SCREEN_CLUSTER, RX_STREAM_MAIN_AUDIO};
    uint64_t ids[] = {1, 999, 1};
    selected(mixed, ids, 3, AP_HTTP_RESPONSE_BAD_REQUEST);
    unsigned unsupported[] = {RX_STREAM_MAIN_AUDIO, RX_STREAM_DATA};
    selected(unsupported, NULL, 2, AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT);
    selected(mixed, NULL, 0, AP_HTTP_RESPONSE_BAD_REQUEST);
    assert(r->audio[0].state.active && r->audio[1].state.active && r->core.screen[0].opened &&
           r->core.screen[1].opened);
    const unsigned char event_key[32] = {0};
    ap_record_init(&r->event.cipher, event_key, event_key);
    r->event.encrypted = 1;
    assert(cp_channel_queue(&r->event, (const unsigned char *)"pending-media", 13));
    r->core.events.transaction[CP_EVENT_VIDEO].write_end =
        r->core.events.written + r->event.tx_n - r->event.tx_at;
    r->core.events.transaction[CP_EVENT_VIDEO].pending = 8;
    r->core.video_screen = RX_SCREEN_CLUSTER;
    r->core.events.sequence = 8;
    r->core.events.transaction[CP_EVENT_VIDEO].deadline = airplay_clock_now_ms() + 1000;
    ids[1] = 4;
    selected(mixed, ids, 3, AP_HTTP_RESPONSE_OK);
    session_alive();
    assert(!r->audio[0].state.active && r->audio[1].state.active && r->core.screen[0].opened &&
           !r->core.screen[1].opened);
    assert(r->core.events.transaction[CP_EVENT_VIDEO].pending == 8 &&
           !r->core.events.transaction[CP_EVENT_VIDEO].deadline);
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r));
    r->event.encrypted = 1;
    cm_native_session_publish(&r->native, 1);
    struct dm_request ui = {0};
    r->iap_helper = "application-profile";
    ui.kind = DM_COMMAND_UI;
    ui.argument = DM_UI_HOME;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &ui) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           r->core.events.transaction[CP_EVENT_VIDEO].pending == 8);
    struct ap_http_request reply = {0};
    reply.response = 1;
    strcpy(reply.method, AP_HTTP_RTSP_VERSION);
    strcpy(reply.path, AP_HTTP_STATUS_OK);
    assert(handle_peer_response(r, &r->event, &reply));
    assert(r->core.events.transaction[CP_EVENT_VIDEO].pending == 8 &&
           !r->core.events.transaction[CP_EVENT_COMMAND].pending);
    assert(flush_channel(r, &r->event));
    assert(!r->core.events.transaction[CP_EVENT_VIDEO].pending &&
           !r->core.events.transaction[CP_EVENT_COMMAND].pending);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    assert(r->core.events.transaction[CP_EVENT_COMMAND].pending == 9 &&
           !r->core.events.transaction[CP_EVENT_VIDEO].pending);
    strcpy(reply.cseq, "8");
    assert(handle_peer_response(r, &r->event, &reply));
    assert(r->core.events.transaction[CP_EVENT_COMMAND].pending ==
           9); /* stale explicit reply cannot release new owner */
    strcpy(reply.cseq, "9");
    assert(handle_peer_response(r, &r->event, &reply));
    assert(r->core.events.transaction[CP_EVENT_COMMAND].pending ==
           9); /* even matching response cannot finish an incomplete write */
    assert(flush_channel(r, &r->event));
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
    /* Explicit old identity must never select a newer current lane. */
    r->core.screen[RX_SCREEN_CLUSTER].id = 55;
    selected(&types[3], &ids[1], 1, AP_HTTP_RESPONSE_BAD_REQUEST);
    cleanup();
    /* Full reply is observable before control EOF; cleanup leaves listener alive. */
    initialise();
    lanes();
    unsigned port;
    r->listener = receiver_listen_on(r, &port, 0, 0);
    int listener = r->listener;
    struct ap_http_request q = {0};
    strcpy(q.cseq, "9");
    strcpy(q.method, AP_HTTP_METHOD_TEARDOWN);
    assert(handle_session(r, &r->control, &q, NULL));
    assert(cp_session_closing(&r->core.lifetime) && !r->terminate && r->audio[1].state.active);
    teardown_finish_if_drained(r);
    assert(r->control.fd >= 0); /* queued reply still owns the connection */
    while (r->control.tx_n)
        assert(flush_channel(r, &r->control));
    teardown_finish_if_drained(r);
    unsigned char response_bytes[512];
    ssize_t received = recv(control_peer, response_bytes, sizeof(response_bytes), 0);
    assert(received > 0 && ap_http_parse(response_bytes, (size_t)received, &reply) == 1);
    assert(!strcmp(reply.path, AP_HTTP_STATUS_OK) && !strcmp(reply.cseq, "9"));
    assert(r->control.fd < 0 && r->event.fd < 0 && r->timing_fd < 0 && r->data_fd < 0);
    /* One managed session per process: the drained TEARDOWN ends the run. */
    assert(!cp_phase_authenticated(r->core.lifetime.phase) &&
           !cp_phase_in_session(r->core.lifetime.phase) && !r->core.ids.count &&
           !cp_session_closing(&r->core.lifetime) && r->terminate);
    for (unsigned i = 0; i < sizeof(r->verify.shared); i++)
        assert(!r->verify.shared[i] && !r->data_key[i]);
    assert(r->listener == listener && fcntl(listener, F_GETFD) >= 0);
    cleanup();
    close_fd(&r->listener);
    cp_log_stop();
    close(log);
    unlink(path);
    free(r);
    return 0;
}
