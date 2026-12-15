/* Real receiver parser/dispatch/cleanup with controlled time and local sockets. */
#define airplay_clock_now_ms receiver_test_now_ms
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#undef airplay_clock_now_ms
#include "wireless_receiver_fixture.h"

static uint64_t now_ms;
uint64_t receiver_test_now_ms(void) {
    return now_ms;
}

static int peer_fd = -1;
static void connect_control(struct receiver *r) {
    int pair[2];
    if (peer_fd >= 0)
        close(peer_fd);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(nonblock(pair[0]));
    peer_fd = pair[1];
    control_connected(r, pair[0]);
    assert(!cp_phase_in_session(r->core.lifetime.phase) &&
           !cp_phase_authenticated(r->core.lifetime.phase) && r->control_progress_ms == now_ms);
}
static void poll_control(struct receiver *r, int readable) {
    fd_set rd;
    FD_ZERO(&rd);
    if (readable && r->control.fd >= 0)
        FD_SET(r->control.fd, &rd);
    control_read_and_expire(r, &rd);
}
static void send_bytes(const void *bytes, size_t n) {
    assert(send(peer_fd, bytes, n, 0) == (ssize_t)n);
}
static void request(struct receiver *r, const char *method, const unsigned char *body, size_t n) {
    char head[256];
    int count = snprintf(head, sizeof(head),
                         "%s rtsp://receiver RTSP/1.0\r\nCSeq: 1\r\nContent-Length: %lu\r\n\r\n",
                         method, (unsigned long)n);
    assert(count > 0 && (size_t)count < sizeof(head));
    send_bytes(head, (size_t)count);
    if (n)
        send_bytes(body, n);
    poll_control(r, 1);
}
int main(void) {
    struct receiver *r = calloc(1, sizeof(*r));
    assert(r);
    receiver_fixture_host(r, 1);
    struct bp_writer writer;
    unsigned char plist[256];
    size_t n;
    char gate[] = "/tmp/wr-control-idle.XXXXXX";
    char log_path[] = "/tmp/wr-control-idle-log.XXXXXX";
    const char token[] = "0123456789abcdef0123456789abcdef";
    const char options[] = "OPTIONS * RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 0\r\n\r\n";
    const char fragment[] = "OPTIONS * RTSP/1.0\r\nCSeq: 1\r\n";
    const char malformed[] = "OPTIONS * RTSP/1.0\r\nContent-Length: invalid\r\n\r\n";
    int gate_fd = mkstemp(gate), sink = mkstemp(log_path);
    assert(r && gate_fd >= 0 && sink >= 0 && !cp_log_start(sink, "WR"));
    assert(write(gate_fd, token, sizeof(token) - 1) == (ssize_t)sizeof(token) - 1);
    assert(write(gate_fd, "\n", 1) == 1);
    close(gate_fd);
    r->gate = gate;
    r->token = token;
    r->control.fd = r->event.fd = r->listener = -1;
    r->event_listener = r->data_listener = r->data_fd = r->timing_fd = -1;
    r->settings_listener = r->settings_fd = -1;
    r->core.screen[0].owner = r->core.screen[1].owner = -1;
    r->audio_service.fd = -1;
    bt_handoff_child_init(&r->handoff_child);
    r->bind_address.s_addr = htonl(INADDR_LOOPBACK);
    r->peer_address = r->bind_address;
    bp_init(&writer);
    assert(bp_finish(&writer, (unsigned)bp_object(&writer, NULL, NULL, 0), &n));
    assert(n <= sizeof(plist));
    memcpy(plist, writer.bytes, n);

    /* Successful session SETUP, including a ready request beyond the old limit.
     * Pair verification itself is covered by the independent crypto integration. */
    now_ms = 1000;
    connect_control(r);
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    request(r, "SETUP", plist, n);
    assert(!cp_phase_in_session(r->core.lifetime.phase) &&
           r->control.fd >= 0); /* Missing HMI configuration. */
    receiver_fixture_profile(r);
    now_ms += CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS + 1;
    request(r, "SETUP", plist, n);
    assert(cp_phase_in_session(r->core.lifetime.phase) && r->control.fd >= 0 &&
           r->control_progress_ms == now_ms);
    now_ms += 2 * CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS;
    poll_control(r, 0);
    assert(cp_phase_in_session(r->core.lifetime.phase) && r->control.fd >= 0);
    const unsigned char key[32] = {0};
    /* Active audio/video lane state cannot re-enable the control idle policy. */
    /* Control/video policy consumes a service-owned lane snapshot only. */
    r->audio[RX_AUDIO_MAIN].type = RX_STREAM_MAIN_AUDIO;
    r->audio[RX_AUDIO_MAIN].state.configured = 1;
    r->audio[RX_AUDIO_MAIN].state.ready = 1;
    r->audio[RX_AUDIO_MAIN].state.started = 1;
    r->audio[RX_AUDIO_MAIN].state.stats.sample_rate = WAC_VOICE_RATE;
    r->audio[RX_AUDIO_MAIN].state.active = 1;
    r->screens[RX_SCREEN_MAIN].video_enabled = 1;
    r->core.screen[RX_SCREEN_MAIN].opened = 1;
    int video_pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, video_pair) == 0);
    int video_owner = video_pair[0];
    r->core.screen[RX_SCREEN_MAIN].owner = video_owner;
    now_ms += 2 * CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS;
    poll_control(r, 0);
    assert(r->control.fd >= 0 && r->audio[RX_AUDIO_MAIN].state.active);
    assert(r->audio[RX_AUDIO_MAIN].state.started);
    assert(r->core.screen[RX_SCREEN_MAIN].owner == video_owner &&
           r->core.screen[RX_SCREEN_MAIN].opened);
    /* Established silence reports actual socket progress without releasing
     * audio/video ownership. Repeated observations are bounded; a readable
     * partial request resumes transport even before dispatch can complete. */
    int event_pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, event_pair) == 0);
    r->event.fd = event_pair[0];
    r->core.record.accepted = 1;
    r->core.record.queued_at = now_ms;
    r->control.diagnostic.last_rx_ms = now_ms;
    r->event.diagnostic.last_rx_ms = now_ms;
    now_ms += RX_TRANSPORT_IDLE_LOG_MS - 1;
    transport_idle_diagnostic(r);
    assert(!r->transport_idle_report_ms);
    now_ms++;
    transport_idle_diagnostic(r);
    assert(r->transport_idle_report_ms == now_ms);
    uint64_t reported = now_ms;
    now_ms++;
    transport_idle_diagnostic(r);
    assert(r->transport_idle_report_ms == reported);
    now_ms += RX_TRANSPORT_IDLE_LOG_MS;
    transport_idle_diagnostic(r);
    assert(r->transport_idle_report_ms == now_ms);
    assert(r->control.fd >= 0 && r->audio[RX_AUDIO_MAIN].state.active &&
           r->core.screen[RX_SCREEN_MAIN].owner == video_owner);
    uint64_t progress_before_fragment = r->control_progress_ms;
    send_bytes(fragment, sizeof(fragment) - 1);
    poll_control(r, 1);
    transport_idle_diagnostic(r);
    assert(!r->transport_idle_report_ms && r->control.input_n);
    assert(r->control_progress_ms == progress_before_fragment);
    send_bytes("Content-Length: 0\r\n\r\n", sizeof("Content-Length: 0\r\n\r\n") - 1);
    poll_control(r, 1);
    assert(!r->control.input_n);
    now_ms += RX_TRANSPORT_IDLE_LOG_MS;
    transport_idle_diagnostic(r);
    assert(r->transport_idle_report_ms);
    request(r, "TEARDOWN", NULL, 0);
    assert(cp_session_closing(&r->core.lifetime) && !r->terminate && r->control.fd >= 0);
    close(video_pair[1]);
    now_ms = r->core.lifetime.deadline - 1;
    teardown_finish_if_drained(r);
    assert(cp_session_closing(&r->core.lifetime) && r->control.fd >= 0);
    now_ms++;
    teardown_finish_if_drained(r);
    /* A managed session ends its receiver process after TEARDOWN. */
    assert(!cp_session_closing(&r->core.lifetime) && r->control.fd < 0 && r->terminate);
    assert(!cp_phase_in_session(r->core.lifetime.phase) &&
           !cp_phase_authenticated(r->core.lifetime.phase) && !r->control_progress_ms);
    assert(!r->transport_idle_report_ms);
    close(event_pair[1]);
    r->terminate = 0;

    /* Idle before and after pair-verify is still bounded. */
    for (unsigned verified = 0; verified <= 1; verified++) {
        now_ms += 1000;
        connect_control(r);
        r->core.lifetime.phase = verified ? CP_PHASE_AUTHENTICATED : CP_PHASE_CONNECTED;
        now_ms += CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS;
        poll_control(r, 0);
        assert(r->control.fd >= 0);
        now_ms++;
        poll_control(r, 0);
        assert(r->control.fd < 0 && !cp_phase_authenticated(r->core.lifetime.phase) &&
               !r->control_progress_ms);
    }
    /* Full readable request must advance progress before the expiry decision. */
    connect_control(r);
    now_ms += CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS + 1;
    send_bytes(options, sizeof(options) - 1);
    poll_control(r, 1);
    assert(r->control.fd >= 0 && r->control_progress_ms == now_ms);
    uint64_t progress = now_ms;
    /* A complete event request is not control-establishment progress. */
    memcpy(r->event.input, options, sizeof(options) - 1);
    r->event.input_n = sizeof(options) - 1;
    now_ms++;
    assert(process_input(r, &r->event));
    assert(r->control_progress_ms == progress);
    struct ap_http_request event_reply;
    memset(&event_reply, 0, sizeof(event_reply));
    strcpy(event_reply.path, AP_HTTP_STATUS_OK);
    strcpy(event_reply.cseq, "1");
    event_reply.response = 1;
    r->core.events.transaction[CP_EVENT_TUNNEL].pending = 1;
    assert(handle_peer_response(r, &r->event, &event_reply));
    assert(r->control_progress_ms == progress);
    /* Multiple partial arrivals cannot keep an unfinished connection alive. */
    send_bytes(fragment, sizeof(fragment) - 1);
    poll_control(r, 1);
    assert(r->control_progress_ms == progress && r->control.input_n);
    now_ms = progress + CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS + 1;
    send_bytes("Content-", 8);
    poll_control(r, 1);
    assert(r->control.fd < 0 && !r->control.input_n);
    connect_control(r);
    send_bytes(malformed, sizeof(malformed) - 1);
    poll_control(r, 1);
    assert(r->control.fd < 0 && !r->control_progress_ms);
    /* Authenticated record arrivals still need a complete HTTP/RTSP request. */
    struct ap_record_cipher sender;
    unsigned char sealed[512];
    size_t sealed_n;
    connect_control(r);
    r->control.encrypted = 1;
    ap_record_init(&r->control.cipher, key, key);
    ap_record_init(&sender, key, key);
    progress = now_ms;
    now_ms += CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS;
    assert(ap_record_seal(&sender, (const unsigned char *)fragment, sizeof(fragment) - 1, sealed,
                          sizeof(sealed), &sealed_n));
    send_bytes(sealed, sealed_n - 1);
    poll_control(r, 1);
    assert(r->control.fd >= 0 && r->control_progress_ms == progress);
    send_bytes(sealed + sealed_n - 1, 1);
    poll_control(r, 1);
    assert(r->control.input_n && r->control_progress_ms == progress);
    now_ms++;
    poll_control(r, 0);
    assert(r->control.fd < 0);
    /* Complete encrypted ready request refreshes progress; tampering closes even
     * an established session and never counts as progress. */
    connect_control(r);
    r->control.encrypted = 1;
    ap_record_init(&r->control.cipher, key, key);
    ap_record_init(&sender, key, key);
    now_ms += CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS + 1;
    assert(ap_record_seal(&sender, (const unsigned char *)options, sizeof(options) - 1, sealed,
                          sizeof(sealed), &sealed_n));
    send_bytes(sealed, sealed_n);
    poll_control(r, 1);
    assert(r->control.fd >= 0 && r->control_progress_ms == now_ms);
    r->core.lifetime.phase = CP_PHASE_SESSION;
    assert(ap_record_seal(&sender, (const unsigned char *)options, sizeof(options) - 1, sealed,
                          sizeof(sealed), &sealed_n));
    sealed[sealed_n - 1] ^= 1;
    send_bytes(sealed, sealed_n);
    poll_control(r, 1);
    assert(r->control.fd < 0 && !cp_phase_in_session(r->core.lifetime.phase) &&
           !r->control_progress_ms);
    /* Established sessions still close on EOF and irrecoverable socket errors. */
    connect_control(r);
    r->core.lifetime.phase = CP_PHASE_SESSION;
    close(peer_fd);
    peer_fd = -1;
    poll_control(r, 1);
    assert(r->control.fd < 0 && !cp_phase_in_session(r->core.lifetime.phase));
    connect_control(r);
    close(r->control.fd);
    poll_control(r, 1);
    assert(r->control.fd < 0);
    /* Explicit probe lifetime is independent even with accepted SETUP. */
    connect_control(r);
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->deadline = wr_lifetime_deadline(now_ms, WR_MIN_PROBE_SECONDS);
    now_ms += WR_MIN_PROBE_SECONDS * 1000u;
    poll_control(r, 0);
    assert(r->control.fd >= 0 && wr_lifetime_expired(r->deadline, now_ms));
    session_close(r);
    close(peer_fd);
    unlink(gate);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_puts(
        "control establishment: SETUP silence, media state, pairing idle, ready request, "
        "fragments, malformed input, cleanup, EOF, socket errors, TEARDOWN and lifetime PASS");
    cp_log_stop();
    char logs[32768];
    assert(lseek(sink, 0, SEEK_SET) == 0);
    ssize_t log_n = read(sink, logs, sizeof(logs) - 1);
    assert(log_n > 0 && log_n < (ssize_t)sizeof(logs) - 1);
    logs[log_n] = 0;
    assert(
        strstr(logs, "control_establish_timeout stage=pairing reason=no_complete_control_request"));
    assert(strstr(logs, "control_establish_timeout stage=await_session_setup"));
    assert(strstr(logs, "transport_idle state=no_recent_read"));
    assert(strstr(logs, "transport_idle state=read_resumed"));
    assert(strstr(logs, "idle_ms=45001 limit_ms=45000"));
    close(sink);
    unlink(log_path);
    return 0;
}
