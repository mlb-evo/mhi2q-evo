/* Receiver SETUP/UDP/sink boundary, independent binary plist/AEAD fixtures. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#include "wireless_receiver_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"

static size_t fixture(FILE *f, unsigned char *out) {
    unsigned char size[2];
    size_t n;
    assert(fread(size, 1, 2, f) == 2);
    n = ((size_t)size[0] << 8) | size[1];
    assert(n <= AP_HTTP_MAX && fread(out, 1, n, f) == n);
    return n;
}
static void tick(struct receiver *r, unsigned ms) {
    uint64_t until = airplay_clock_now_ms() + ms;
    do {
        struct timespec pause = {0, 5000000};
        wireless_audio_tick(r);
        assert(audio_setup_complete(r));
        nanosleep(&pause, NULL);
    } while (airplay_clock_now_ms() < until);
}
static void request(struct receiver *r, const unsigned char *plist, size_t n, int status,
                    const char *method) {
    struct ap_http_request q;
    char expected[64];
    unsigned char key[32] = {0}, plain[AP_HTTP_MAX];
    struct ap_record_cipher peer;
    size_t used, plain_n;
    int collision = -1;
    memset(&q, 0, sizeof(q));
    strcpy(q.method, method);
    strcpy(q.cseq, "1");
    q.body = n;
    r->control.tx_at = r->control.tx_n = 0;
    r->control.encrypted = 1;
    ap_record_init(&r->control.cipher, key, key);
    ap_record_init(&peer, key, key);
    assert(handle(r, &r->control, &q, plist));
    if (r->core.setup.active && r->audio[RX_AUDIO_MEDIA].state.active) {
        if (getenv("WAI_TEST_BIND_RACE")) {
            unsigned port;
            collision = receiver_listen_on(r, &port, 1, r->audio[RX_AUDIO_MEDIA].data_port);
            assert(collision >= 0 && port == r->audio[RX_AUDIO_MEDIA].data_port);
        }
        receiver_fixture_dsi(r)->media.published = 1;
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 2));
    }
    for (unsigned attempt = 0; r->core.setup.active && attempt < 400; ++attempt) {
        tick(r, 5);
    }
    assert(!r->core.setup.active);
    if (collision >= 0) {
        close(collision);
    }
    assert(ap_record_open(&peer, r->control.tx, r->control.tx_n, plain, sizeof(plain), &used,
                          &plain_n) == 1);
    snprintf(expected, sizeof(expected), "RTSP/1.0 %d", status);
    assert(plain_n >= strlen(expected) && !memcmp(plain, expected, strlen(expected)));
}
static void feedback_clock_test(void) {
    struct airplay_clock clock;
    /* Literal NTP exchange: t1=100, t2=t3=102.125, t4=100.25.
     * Expected round trip=.25s, offset=+2s. */
    unsigned char reply[32] = {0x80, 0xd3, 0, 7,   0,    0, 0, 0, 0, 0, 0, 100, 0,    0, 0, 0,
                               0,    0,    0, 102, 0x20, 0, 0, 0, 0, 0, 0, 102, 0x20, 0, 0, 0};
    unsigned i;
    assert(airplay_clock_init(&clock));
    clock.mono_ns = 1000000000;
    clock.ntp = UINT64_C(100) << 32;
    clock.pending = clock.ntp;
    clock.pending_valid = 1;
    reply[11] = 99; /* wrong originate cannot consume the pending request */
    airplay_clock_adjust(&clock, reply, 1250000000);
    assert(clock.pending_valid && clock.picks == 2 && !clock.synced);
    reply[11] = 100;
    for (i = 0; i < 2; i++) {
        clock.pending_valid = 1;
        airplay_clock_adjust(&clock, reply, 1250000000);
    }
    assert(clock.synced && clock.ntp == (UINT64_C(102) << 32));
    assert(airplay_clock_ntp(&clock, 1500000000) == ((UINT64_C(102) << 32) | 0x80000000));
    assert(airplay_clock_difference(0x20000000, UINT64_C(0xffffffffe0000000)) == 0.25);
    assert(airplay_clock_difference(UINT64_C(0xffffffffe0000000), 0x20000000) == -0.25);
    /* Negative RTT must not contribute a filter sample. */
    clock.pending = UINT64_C(100) << 32;
    clock.pending_valid = 1;
    reply[27] = 110;
    airplay_clock_adjust(&clock, reply, 1250000000);
    assert(!clock.pending_valid && clock.picks == 2 && clock.ntp == (UINT64_C(102) << 32));
    {
        struct bp_writer w;
        size_t n;
        int obj;
        bp_init(&w);
        obj = bp_int(&w, UINT64_MAX);
        assert(obj >= 0 && bp_finish(&w, (unsigned)obj, &n));
        /* 128-bit positive integer marker, zero high word, all-one low word. */
        assert(w.bytes[8] == 0x14);
        for (i = 9; i < 17; i++) {
            assert(w.bytes[i] == 0);
        }
        for (i = 17; i < 25; i++) {
            assert(w.bytes[i] == 0xff);
        }
    }
}
static void readable(int fd) {
    fd_set ready;
    struct timeval wait = {1, 0};
    FD_ZERO(&ready);
    FD_SET(fd, &ready);
    assert(select(fd + 1, &ready, NULL, NULL, &wait) == 1);
}
static void feedback_timing_test(struct receiver *r) {
    unsigned port, other_port;
    int sender = receiver_listen_on(r, &port, 1, 0);
    int other = receiver_listen_on(r, &other_port, 1, 0);
    unsigned char packet[32], response_packet[32];
    struct sockaddr_in target;
    assert(sender >= 0 && other >= 0);
    r->timing_request_at = UINT64_MAX;
    r->timing_peer_port = 1;
    assert(wlan_timing_init(r));
    assert(!r->timing_request_at && !r->timing_peer_port);
    r->timing_peer_port = port;
    r->timing_fd = receiver_listen_on(r, &r->timing_port, 1, 0);
    assert(r->timing_fd >= 0);
    wlan_timing_request(r);
    assert(r->feedback_clock.pending_valid);
    readable(sender);
    assert(recv(sender, packet, sizeof(packet), 0) == 32);
    assert(!memcmp(packet, "\x80\xd2\x00\x07", 4));
    assert(airplay_clock_read_stamp(packet + 24) == r->feedback_clock.pending);
    memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_addr = r->peer_address;
    target.sin_port = htons((uint16_t)r->timing_port);
    /* Literal request with transmit timestamp 0x0102030405060708. */
    memset(packet, 0, sizeof(packet));
    memcpy(packet, "\x80\xd2\x00\x07", 4);
    memcpy(packet + 24, "\x01\x02\x03\x04\x05\x06\x07\x08", 8);
    assert(sendto(other, packet, 32, 0, (struct sockaddr *)&target, sizeof(target)) == 32);
    readable(r->timing_fd);
    wlan_timing_receive(r);
    assert(recv(other, response_packet, sizeof(response_packet), 0) == -1);
    assert(errno == EAGAIN || errno == EWOULDBLOCK);
    assert(sendto(sender, packet, 32, 0, (struct sockaddr *)&target, sizeof(target)) == 32);
    readable(r->timing_fd);
    wlan_timing_receive(r);
    readable(sender);
    assert(recv(sender, response_packet, sizeof(response_packet), 0) == 32);
    assert(!memcmp(response_packet, "\x80\xd3\x00\x07", 4));
    assert(!memcmp(response_packet + 8, packet + 24, 8));
    assert(airplay_clock_read_stamp(response_packet + 16) <=
           airplay_clock_read_stamp(response_packet + 24));
    /* Responses use the same clock domain as feedback, not raw uptime. */
    assert(airplay_clock_read_stamp(response_packet + 24) > (UINT64_C(1) << 63));
    close(sender);
    close(other);
    close_fd(&r->timing_fd);
    memset(&r->feedback_clock, 0, sizeof(r->feedback_clock));
    r->timing_request_at = r->timing_peer_port = 0;
}
static void retiring_port_claims(struct receiver *r) {
    unsigned claimed = 0, selected = 0;
    int fd = receiver_listen_on(r, &claimed, 1, 0);
    assert(fd >= 0 && claimed);
    close(fd);
    struct cp_audio_lane *lane = &r->audio[RX_AUDIO_MAIN];
    lane->data_port = claimed;
    for (unsigned state = 0; state < 3; ++state) {
        lane->state.active = state == 0;
        lane->state.closing = state == 1;
        lane->state.retiring_generation = state == 2;
        /* No kernel listener owns this port: this is a logical lane claim. */
        fd = receiver_listen_on(r, &selected, 1, claimed);
        assert(fd >= 0 && selected == claimed);
        close(fd);
        assert(wireless_audio_bind_port(r, &selected, claimed) < 0 && errno == EADDRINUSE);
        fd = wireless_audio_bind_port(r, &selected, 0);
        assert(fd >= 0 && selected != claimed);
        close(fd);
    }
    memset(lane, 0, sizeof(*lane));
    fd = wireless_audio_bind_port(r, &selected, claimed);
    assert(fd >= 0 && selected == claimed);
    close(fd);
}
int main(int argc, char **argv) {
    struct receiver *r = calloc(1, sizeof(*r));
    unsigned char dual[AP_HTTP_MAX], teardown[AP_HTTP_MAX], packets[2][AP_HTTP_MAX],
        media[AP_HTTP_MAX], restart[AP_HTTP_MAX];
    size_t dual_n, teardown_n, sizes[2], media_n, restart_n;
    unsigned port;
    int occupied, sender;
    FILE *f;
    struct sockaddr_in target = {0};
    assert(argc == 4 && r && !cp_log_start(STDOUT_FILENO, "TEST"));
    feedback_clock_test();
    r->gate = argv[2];
    r->token = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    r->audio_helper = argv[3];
    f = fopen(argv[1], "rb");
    assert(f);
    r->listener = r->event_listener = r->data_listener = r->data_fd = r->timing_fd = -1;
    r->settings_listener = r->settings_fd = -1;
    r->control.fd = r->event.fd = r->audio_service.fd = -1;
    r->core.screen[0].owner = r->core.screen[1].owner = -1;
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->bind_address.s_addr = r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
    feedback_timing_test(r);
    retiring_port_claims(r);
    for (unsigned i = 0; i < sizeof(r->verify.shared); i++) {
        r->verify.shared[i] = (unsigned char)i;
    }
    dual_n = fixture(f, dual);
    teardown_n = fixture(f, teardown);
    sizes[0] = fixture(f, packets[0]);
    sizes[1] = fixture(f, packets[1]);
    media_n = fixture(f, media);
    restart_n = fixture(f, restart);
    fclose(f);
    request(r, dual, dual_n, AP_HTTP_RESPONSE_UNAVAILABLE, "SETUP");
    assert(!r->audio[RX_AUDIO_MAIN].state.active && !r->audio[RX_AUDIO_ALT].state.active);
    receiver_fixture_profile(r);
    occupied = receiver_listen_on(r, &port, 1, WCP_AUDIO101_CONTROL_PORT);
    assert(occupied >= 0);
    request(r, dual, dual_n, 200, "SETUP");
    assert(r->audio[0].state.active && !r->audio[1].state.active && r->core.ids.count == 2);
    assert(r->audio[0].state.started && r->audio_service.pid > 0);
    close(occupied);
    request(r, dual, dual_n, 400, "SETUP");
    session_close(r);
    tick(r, 100);
    assert(!r->audio_service.pid);
    for (unsigned i = 0; i < sizeof(r->verify.shared); i++) {
        r->verify.shared[i] = (unsigned char)i;
    }
    r->peer_address = r->bind_address;
    r->core.lifetime.phase = CP_PHASE_SESSION;
    request(r, dual, dual_n, 200, "SETUP");
    assert(r->core.ids.count == 2 && r->audio[0].state.active && r->audio[1].state.active);
    pid_t service_pid = r->audio_service.pid;
    request(r, dual, dual_n, 400, "SETUP"); /* Epoch IDs cannot be reused. */
    sender = socket(AF_INET, SOCK_DGRAM, 0);
    assert(sender >= 0);
    target.sin_family = AF_INET;
    target.sin_addr = r->peer_address;
    for (unsigned i = 0; i < 2; i++) {
        target.sin_port = htons((uint16_t)r->audio[i].data_port);
        assert(sendto(sender, packets[i], sizes[i], 0, (struct sockaddr *)&target,
                      sizeof(target)) == (ssize_t)sizes[i]);
    }
    /* Both legacy lanes authenticate and discard without a parent loop tick. */
    struct timespec pause = {0, 600000000};
    struct wai_message report;
    unsigned completed = 0;
    nanosleep(&pause, NULL);
    while (wai_receive(r->audio_service.fd, &report, r->audio_service.generation) == 1) {
        assert(report.op == WAI_STATUS);
        if (report.lane < WAI_MEDIA && report.stats.delivered == 1) {
            assert(report.stats.authenticated == 1 &&
                   report.stats.discarded_bytes == (report.lane == WAI_MAIN ? 320u : 1920u));
            assert(!report.stats.driver_bytes && !report.stats.decoded_samples);
            completed |= 1u << report.lane;
        }
    }
    assert(completed == 3 && !r->audio[0].state.stats.authenticated &&
           !r->audio[1].state.stats.authenticated);
    /* Status is round-robin every 250 ms; two lanes need up to 500 ms
     * after the preceding snapshots were deliberately drained above. */
    uint64_t deadline = airplay_clock_now_ms() + 1000;
    while ((r->audio[0].state.stats.discarded_bytes != 320 ||
            r->audio[1].state.stats.discarded_bytes != 1920) &&
           airplay_clock_now_ms() < deadline) {
        tick(r, 5);
    }
    assert(r->audio[0].state.stats.discarded_bytes == 320 &&
           r->audio[1].state.stats.discarded_bytes == 1920);
    /* Add MEDIA to the same process, then close it without touching legacy. */
    receiver_fixture_dsi(r)->clients[0].id = 17;
    receiver_fixture_dsi(r)->clients[0].notifications = 1u << 12;
    receiver_fixture_dsi(r)->configuration_client = 17;
    cm_native_session_publish(&r->native, 1);
    struct dm_state state = {0};
    state.audio = 1;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    unsigned media_failure = getenv("WAI_TEST_PARAMS_FAIL") || getenv("WAI_TEST_OPEN_FAIL") ||
                             getenv("WAI_TEST_BIND_RACE");
    request(r, media, media_n, media_failure ? 503 : 200, "SETUP");
    assert(r->audio[RX_AUDIO_MEDIA].state.started == !media_failure &&
           r->audio_service.pid == service_pid);
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
    tick(r, 100);
    assert(!r->audio[RX_AUDIO_MEDIA].state.closing && r->audio_service.pid == service_pid);
    assert(r->audio[0].state.active && r->audio[1].state.active);
    for (unsigned i = 0; i < 2; ++i) {
        target.sin_port = htons((uint16_t)r->audio[i].data_port);
        assert(sendto(sender, packets[i], sizes[i], 0, (struct sockaddr *)&target,
                      sizeof(target)) == (ssize_t)sizes[i]);
    }
    deadline = airplay_clock_now_ms() + 1000;
    while ((!r->audio[0].state.stats.replays || !r->audio[1].state.stats.replays) &&
           airplay_clock_now_ms() < deadline) {
        tick(r, 5);
    }
    assert(r->audio[0].state.stats.replays == 1 && r->audio[1].state.stats.replays == 1);
    uint64_t retired_main = r->audio[0].state.generation;
    request(r, teardown, teardown_n, 200, "TEARDOWN");
    /* A fresh SETUP immediately after TEARDOWN waits for the old CLOSE ACK. */
    request(r, restart, restart_n, 200, "SETUP");
    assert(r->audio[0].state.active && r->audio[0].state.generation > retired_main &&
           r->audio_service.pid == service_pid);
    wai_init(&report, WAI_CLOSE, r->audio_service.generation);
    report.lane = WAI_MAIN;
    report.stream_generation = retired_main;
    assert(wai_send(r->audio_service.fd, &report) == 1);
    tick(r, 100);
    assert(r->audio[0].state.active && r->audio[1].state.active);
    request(r, teardown, teardown_n, 200, "TEARDOWN");
    tick(r, 100);
    assert(!r->audio[0].state.active && !r->audio[0].state.closing && r->audio[1].state.active &&
           cp_phase_authenticated(r->core.lifetime.phase));
    assert(r->audio_service.pid == service_pid);
    /* Stale stream CLOSE cannot close the still-live ALT lane. */
    wai_init(&report, WAI_CLOSE, r->audio_service.generation);
    report.lane = WAI_ALT;
    report.stream_generation = r->audio[1].state.generation - 1u;
    assert(wai_send(r->audio_service.fd, &report) == 1);
    tick(r, 100);
    assert(r->audio[1].state.active && r->audio_service.pid == service_pid);
    session_close(r);
    tick(r, 100);
    assert(!r->audio_service.pid && !r->audio[1].state.active && !r->core.ids.count &&
           !r->verify.shared[1]);
    for (unsigned i = 0; i < 32; i++) {
        r->verify.shared[i] = (unsigned char)i;
    }
    r->peer_address = r->bind_address;
    r->core.lifetime.phase = CP_PHASE_SESSION;
    request(r, dual, dual_n, 200, "SETUP");
    assert(r->audio[0].state.active && r->audio[1].state.active &&
           !r->audio[0].state.stats.authenticated);
    session_close(r);
    tick(r, 100);
    close(sender);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_puts("Receiver audio: service-owned dual legacy UDP/discard, parent-loop isolation, "
                "shared MEDIA lifecycle, stale CLOSE, per-stream teardown and reconnect PASS");
    cp_log_stop();
    return 0;
}
