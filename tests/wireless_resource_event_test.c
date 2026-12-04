/* Real receiver framing and encrypted records; no phone or HU connection. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
static const char *expected_ui_url;
static void decode(struct receiver *r, struct ap_record_cipher *peer, int siri_action) {
    unsigned char plain[8192];
    size_t at = 0, total = 0, consumed, n;
    struct ap_http_request http;
    struct bp_view view;
    unsigned obj;
    const unsigned char *type;
    while (at < r->event.tx_n) {
        assert(ap_record_open(peer, r->event.tx + at, r->event.tx_n - at, plain + total,
                              sizeof(plain) - total, &consumed, &n) == 1);
        at += consumed;
        total += n;
    }
    assert(ap_http_parse(plain, total, &http) == 1 && http.total == total);
    assert(!strcmp(http.method, "POST") && !strcmp(http.path, "/command"));
    assert(bp_open(&view, plain + http.head, http.body));
    assert(bp_dict(&view, view.root, "type", &obj));
    assert(bp_bytes(&view, obj, BP_ASCII_STRING, &type, &n));
    if (expected_ui_url) {
        assert(n == 9 && !memcmp(type, "requestUI", n));
        assert(bp_dict(&view, view.root, "params", &obj));
        assert(bp_dict(&view, obj, "url", &obj));
        assert(bp_bytes(&view, obj, BP_ASCII_STRING, &type, &n));
        assert(n == strlen(expected_ui_url) && !memcmp(type, expected_ui_url, n));
    } else if (siri_action <= -2) {
        uint64_t value;
        unsigned kind;
        size_t size;
        assert(n == 12 && !memcmp(type, "setNightMode", n));
        assert(bp_dict(&view, view.root, "params", &obj));
        assert(bp_dict(&view, obj, "nightMode", &obj));
        assert(bp_object_info(&view, obj, &kind, &size) && kind == BP_SIMPLE);
        assert(bp_uint(&view, obj, &value) && value == (unsigned)(-siri_action - 2));
    } else if (siri_action < 0) {
        assert(n == 11 && !memcmp(type, "changeModes", n));
    } else {
        /* Independent literal wire expectations, separate from encoder enums. */
        uint64_t value;
        assert(n == 11 && !memcmp(type, "requestSiri", n));
        assert(bp_dict(&view, view.root, "params", &obj));
        assert(bp_dict(&view, obj, "siriAction", &obj));
        assert(bp_uint(&view, obj, &value) && value == (unsigned)siri_action);
    }
    r->event.tx_n = r->event.tx_at = 0;
}
static void input_command(struct receiver *r, struct cp_channel *c, int value, int malformed,
                          unsigned expected_status) {
    struct bp_writer *w = &r->writer;
    unsigned keys[2], values[2], key, mode;
    size_t n;
    bp_init(w);
    key = (unsigned)bp_text(w, "hidInputMode");
    mode = (unsigned)(malformed ? bp_bool(w, 1) : bp_signed_int(w, value));
    int params = bp_object(w, &key, &mode, 1);
    keys[0] = (unsigned)bp_text(w, "type");
    values[0] = (unsigned)bp_text(w, "hidSetInputMode");
    keys[1] = (unsigned)bp_text(w, "params");
    values[1] = (unsigned)params;
    int root = bp_object(w, keys, values, 2);
    assert(root >= 0 && bp_finish(w, (unsigned)root, &n));
    struct ap_http_request q = {0}, response;
    strcpy(q.method, "POST");
    strcpy(q.path, "/command");
    strcpy(q.cseq, "1");
    q.body = n;
    c->encrypted = 0;
    c->tx_n = c->tx_at = 0;
    assert(handle_session(r, c, &q, w->bytes));
    assert(ap_http_parse(c->tx, c->tx_n, &response) == 1);
    assert((unsigned)atoi(response.path) == expected_status);
    c->tx_n = c->tx_at = 0;
}
int main(void) {
    const unsigned char key[32] = {0};
    struct ap_record_cipher peer;
    struct receiver *r = calloc(1, sizeof(*r));
    struct dm_request request = {0};
    struct ap_http_request reply = {0};
    assert(r && !cp_log_start(STDOUT_FILENO, "TEST"));
    int tcp = socket(AF_INET, SOCK_STREAM, 0), enabled = 0;
    socklen_t option_size = sizeof(enabled);
    assert(tcp >= 0 && event_socket_setup(tcp));
    assert(!getsockopt(tcp, IPPROTO_TCP, TCP_NODELAY, &enabled, &option_size) && enabled);
    close(tcp);
    assert(!event_socket_setup(-1));
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r));
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    r->core.record.accepted = r->event.encrypted = 1;
    r->event.fd = 1;
    ap_record_init(&r->event.cipher, key, key);
    ap_record_init(&peer, key, key);
    assert(wlan_hmi_tick(r, 1));
    request.resources = 1;
    request.resource[0] = (struct dm_resource_request){DM_SCREEN, DM_TAKE, 0, 0, 0, 0};
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    r->core.events.transaction[CP_EVENT_TUNNEL].pending = 8;
    assert(wlan_hmi_tick(r, 10) && !r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           !r->event.tx_n);
    r->core.events.transaction[CP_EVENT_TUNNEL].pending = 0;
    assert(wlan_hmi_tick(r, 20) && r->core.events.transaction[CP_EVENT_COMMAND].pending == 1);
    assert(!receiver_event_next_cseq(r));
    decode(r, &peer, -1);
    strcpy(reply.method, "RTSP/1.0");
    reply.response = 1;
    strcpy(reply.path, "200");
    /* No profile waits for a reply: matching or unknown CSeq owns nothing. */
    strcpy(reply.cseq, "999");
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 1);
    strcpy(reply.cseq, "1");
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 1);
    wlan_hmi_written(r);
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
    r->event.tx_n = r->event.tx_at = 0;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(wlan_hmi_tick(r, 30) && r->core.events.transaction[CP_EVENT_COMMAND].pending == 2);
    decode(r, &peer, -1);
    reply.cseq[0] = 0;
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 2);
    strcpy(reply.cseq, "1");
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 2);
    strcpy(reply.cseq, "2");
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 2);
    assert(!wlan_hmi_tick(r, 30 + DM_EVENT_WRITE_TIMEOUT_MS) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 2 &&
           !r->core.events.transaction[CP_EVENT_COMMAND].deadline);
    assert(!receiver_event_next_cseq(r));
    strcpy(reply.cseq, "2");
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 2);
    wlan_hmi_close(r);
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
    cm_native_session_publish(&r->native, 1);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(wlan_hmi_tick(r, 4000) && r->core.events.transaction[CP_EVENT_COMMAND].pending == 3);
    wlan_hmi_close(r);
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           !r->core.events.transaction[CP_EVENT_COMMAND].deadline);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) != WD_OK);
    /* Input remains correlated across event-owner stalls and peer replies.
     * Only the complete socket write ends its latency measurement. */
    int sockets[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    r->event.fd = sockets[0];
    r->event.tx_n = r->event.tx_at = 0;
    ap_record_init(&r->event.cipher, key, key);
    ap_record_init(&peer, key, key);
    cm_native_session_publish(&r->native, 1);
    struct dm_state state = {0};
    state.screen = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    memset(&request, 0, sizeof(request));
    request.kind = DM_COMMAND_ROTARY;
    request.argument = 1;
    request.input_received_ns = UINT64_MAX; /* Callers cannot supply the clock. */
    request.input_wake_ns = UINT64_MAX;
    request.input_wait_reasons = request.input_wait_samples = ~0u;
    request.input_wait_mode_cseq = request.input_wait_iap_cseq = request.input_wait_video_cseq =
        ~0u;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    dsicarplay_note_input_wait(receiver_fixture_dsi(r), WD_INPUT_WAIT_MODE | WD_INPUT_WAIT_VIDEO,
                               11, 0, 12);
    dsicarplay_note_input_wait(receiver_fixture_dsi(r), WD_INPUT_WAIT_IAP | WD_INPUT_WAIT_SPACE, 0,
                               13, 0);
    dsicarplay_drain(receiver_fixture_dsi(r));
    struct dm_request observed;
    assert(dsicarplay_take(receiver_fixture_dsi(r), &observed));
    assert(observed.input_wait_samples == 2);
    assert(observed.input_wait_reasons ==
           (WD_INPUT_WAIT_MODE | WD_INPUT_WAIT_VIDEO | WD_INPUT_WAIT_IAP | WD_INPUT_WAIT_SPACE));
    assert(observed.input_wait_mode_cseq == 11 && observed.input_wait_video_cseq == 12 &&
           observed.input_wait_iap_cseq == 13);
    assert(observed.input_wake_ns >= observed.input_received_ns &&
           observed.input_wake_ns != UINT64_MAX);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &observed) == WD_OK);
    assert(dsicarplay_take(receiver_fixture_dsi(r), &observed));
    assert(!observed.input_wait_samples && !observed.input_wait_reasons && !observed.input_wake_ns);
    assert(!observed.input_wait_mode_cseq && !observed.input_wait_iap_cseq &&
           !observed.input_wait_video_cseq);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    r->core.events.transaction[CP_EVENT_TUNNEL].pending = 8;
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) &&
           !r->core.events.transaction[CP_EVENT_COMMAND].pending);
    r->core.events.transaction[CP_EVENT_TUNNEL].pending = 0;
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending);
    assert(r->core.hmi.events == 3 && !receiver_fixture_dsi(r)->count);
    unsigned char pending_wire[2048], plain[2048];
    size_t pending_size = r->event.tx_n, used = 0, total = 0, consumed, opened;
    assert(pending_size <= sizeof(pending_wire));
    memcpy(pending_wire, r->event.tx, pending_size);
    struct ap_record_cipher reader = peer;
    while (used < pending_size) {
        assert(ap_record_open(&reader, pending_wire + used, pending_size - used, plain + total,
                              sizeof(plain) - total, &consumed, &opened) == 1);
        used += consumed;
        total += opened;
    }
    struct ap_http_request rotary_http;
    struct bp_view rotary_view;
    unsigned rotary_object;
    const unsigned char *rotary_report;
    size_t rotary_size;
    assert(ap_http_parse(plain, total, &rotary_http) == 1);
    assert(bp_open(&rotary_view, plain + rotary_http.head, rotary_http.body));
    assert(bp_dict(&rotary_view, rotary_view.root, "hidReport", &rotary_object));
    assert(bp_bytes(&rotary_view, rotary_object, BP_DATA, &rotary_report, &rotary_size));
    assert(rotary_size == 4 && !memcmp(rotary_report, "\0\0\0\3", 4));
    assert(r->input_received_ns && r->input_received_ns != UINT64_MAX &&
           r->input_queued_ns >= r->input_received_ns);
    uint64_t received_ns = r->input_received_ns, queued_ns = r->input_queued_ns;
    reply.cseq[0] = 0;
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           r->input_received_ns == received_ns && r->input_queued_ns == queued_ns);
    /* A full socket must not turn send(EAGAIN) into a completed measurement. */
    assert(nonblock(sockets[0]) && nonblock(sockets[1]));
    unsigned char padding[4096] = {0};
    ssize_t count;
    while ((count = send(sockets[0], padding, sizeof(padding), 0)) > 0) {
    }
    assert(count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    assert(flush_channel(r, &r->event) && r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           r->input_received_ns == received_ns && r->input_queued_ns == queued_ns);
    assert(r->input_send_calls == 1 && r->input_send_eagain == 1);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(receiver_fixture_dsi(r)->count == 1 && r->core.hmi.events == 3);
    assert(r->event.tx_n == pending_size && !memcmp(r->event.tx, pending_wire, pending_size));
    while ((count = recv(sockets[1], padding, sizeof(padding), 0)) > 0) {
    }
    assert(count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    assert(flush_channel(r, &r->event) && !r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           !r->input_received_ns && !r->input_queued_ns);
    assert(r->input_send_calls == 2 && r->input_send_eagain == 1);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && r->input_received_ns);
    assert(!r->input_send_calls && !r->input_send_eagain && !r->input_send_ns);
    wlan_hmi_close(r);
    assert(!r->input_received_ns && !r->input_queued_ns);
    /* Siri is allowed while the stock MMI owns screen/audio. All three
     * actions traverse the actual encrypted /command channel in order. */
    ap_record_init(&r->event.cipher, key, key);
    ap_record_init(&peer, key, key);
    r->event.tx_n = r->event.tx_at = 0;
    cm_native_session_publish(&r->native, 1);
    memset(&state, 0, sizeof(state));
    state.screen = state.audio = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    memset(&request, 0, sizeof(request));
    request.kind = DM_COMMAND_SIRI;
    request.argument = -1;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) != WD_OK);
    request.argument = 3;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) != WD_OK);
    assert(dm_request_type(request.kind) == 1012);
    for (int action = 0; action < 3; ++action) {
        request.argument = action;
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    }
    for (int action = 0; action < 3; ++action) {
        assert(wlan_hmi_tick(r, airplay_clock_now_ms()) &&
               r->core.events.transaction[CP_EVENT_COMMAND].pending);
        assert(r->core.hmi.kind == DM_COMMAND_SIRI);
        decode(r, &peer, action + 1);
        wlan_hmi_written(r);
        assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
        r->event.tx_n = r->event.tx_at = 0;
    }
    request.kind = DM_COMMAND_NIGHT;
    for (int night = 0; night <= 1; ++night) {
        request.argument = night;
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
        assert(wlan_hmi_tick(r, airplay_clock_now_ms()) &&
               r->core.events.transaction[CP_EVENT_COMMAND].pending);
        assert(r->core.hmi.kind == DM_COMMAND_NIGHT);
        decode(r, &peer, -night - 2);
        wlan_hmi_written(r);
        assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
        r->event.tx_n = r->event.tx_at = 0;
    }
    request.kind = DM_COMMAND_UI_URL;
    request.url_present = 1;
    strcpy(request.url, "tel:+37112345678");
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending);
    assert(r->core.hmi.kind == DM_COMMAND_UI_URL);
    expected_ui_url = "tel:+37112345678";
    decode(r, &peer, 0);
    expected_ui_url = NULL;
    wlan_hmi_written(r);
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
    wlan_hmi_close(r);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) != WD_OK);
    /* Reserve STOP against knob/UI traffic, including after START is dequeued. */
    cm_native_session_publish(&r->native, 1);
    memset(&request, 0, sizeof(request));
    request.kind = DM_COMMAND_UI;
    for (unsigned i = 0; i < 7; ++i) {
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    }
    request.kind = DM_COMMAND_SIRI;
    request.argument = DM_SIRI_START;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_ERR_QUEUE_FULL);
    assert(
        !receiver_fixture_dsi(r)->host_siri_release); // rejected START cannot reserve/hold anything
    assert(dsicarplay_take(receiver_fixture_dsi(r), &observed));
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    assert(receiver_fixture_dsi(r)->count == 7 && receiver_fixture_dsi(r)->host_siri_release);
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK) &&
           receiver_fixture_dsi(r)->count == 7); // duplicate START
    request.kind = DM_COMMAND_UI;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) != WD_OK);
    request.kind = DM_COMMAND_SIRI;
    request.argument = DM_SIRI_STOP;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK) &&
           receiver_fixture_dsi(r)->count == 8);
    assert(!receiver_fixture_dsi(r)->host_siri_release && !receiver_fixture_dsi(r)->input_failed);
    for (unsigned i = 0; i < 6; ++i) {
        assert(dsicarplay_take(receiver_fixture_dsi(r), &observed));
    }
    assert(dsicarplay_take(receiver_fixture_dsi(r), &observed) &&
           observed.argument == DM_SIRI_START);
    assert(dsicarplay_take(receiver_fixture_dsi(r), &observed) &&
           observed.argument == DM_SIRI_STOP);
    request.argument = DM_SIRI_START;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK) &&
           dsicarplay_take(receiver_fixture_dsi(r), &observed));
    assert(receiver_fixture_dsi(r)->host_siri_release); // reserve survives transmission of START
    request.kind = DM_COMMAND_UI;
    for (unsigned i = 0; i < 7; ++i) {
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    }
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) != WD_OK);
    request.kind = DM_COMMAND_SIRI;
    request.argument = DM_SIRI_STOP;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK) &&
           !receiver_fixture_dsi(r)->input_failed);
    cm_native_session_publish(&r->native, 0);
    cm_native_session_publish(&r->native, 1);
    assert(!receiver_fixture_dsi(r)->host_siri_release && !receiver_fixture_dsi(r)->count);
    request.kind = DM_COMMAND_UI;
    for (unsigned i = 0; i < 8; ++i) {
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
    }
    request.kind = DM_COMMAND_SIRI;
    request.argument = DM_SIRI_STOP; // cancel Siri invoked on the phone: no local START
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_ERR_QUEUE_FULL &&
           receiver_fixture_dsi(r)->input_failed);
    cm_native_session_publish(&r->native, 0);
    cm_native_session_publish(&r->native, 1);
    receiver_fixture_dsi(r)->clients[0].id = request.client = 17;
    request.argument = DM_SIRI_START;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK) &&
           dsicarplay_take(receiver_fixture_dsi(r), &observed));
    assert(receiver_fixture_dsi(r)->clients[0].siri_release);
    request.argument = DM_SIRI_STOP;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK) &&
           !receiver_fixture_dsi(r)->clients[0].siri_release);
    memset(&receiver_fixture_dsi(r)->clients[0], 0, sizeof(receiver_fixture_dsi(r)->clients[0]));
    assert(!dsicarplay_take(receiver_fixture_dsi(r), &observed) &&
           receiver_fixture_dsi(r)->input_failed);
    /* Exercise both authenticated phone command channels; malformed input must
     * neither change state nor fabricate a valid inactive update. */
    char gate[] = "/tmp/night-text-gate.XXXXXX";
    int gate_fd = mkstemp(gate);
    assert(gate_fd >= 0);
    const char token[] = "0123456789abcdef0123456789abcdef\n";
    assert(write(gate_fd, token, sizeof(token) - 1) == sizeof(token) - 1);
    close(gate_fd);
    r->gate = gate;
    r->token = "0123456789abcdef0123456789abcdef";
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    cm_native_session_publish(&r->native, 0);
    cm_native_session_publish(&r->native, 1);
    for (unsigned i = 0; i < 2; ++i) {
        struct cp_channel *c = i ? &r->event : &r->control;
        input_command(r, c, 1, 0, 200);
        assert(receiver_fixture_dsi(r)->text_input.valid &&
               receiver_fixture_dsi(r)->text_input.state == 1);
        input_command(r, c, 0, 1, 400);
        assert(receiver_fixture_dsi(r)->text_input.state == 1);
        input_command(r, c, 0, 0, 200);
        assert(receiver_fixture_dsi(r)->text_input.state == 0);
        r->core.lifetime.phase = CP_PHASE_CONNECTED;
        input_command(r, c, 1, 0, 403);
        assert(receiver_fixture_dsi(r)->text_input.state == 0);
        r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    }
    /* Shared native session: text input before readiness is kept, not sent,
     * and replayed when the session becomes ready. */
    cm_native_session_publish(&r->native, 0);
    input_command(r, &r->control, 1, 0, 200);
    assert(!receiver_fixture_dsi(r)->text_input.valid);
    cm_native_session_publish(&r->native, 1);
    assert(receiver_fixture_dsi(r)->text_input.valid &&
           receiver_fixture_dsi(r)->text_input.state == 1);
    unlink(gate);
    close(sockets[0]);
    close(sockets[1]);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_stop();
    return 0;
}
