/* Real encrypted event writes and DSI queue, without a phone or HU. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"

static struct dm_request button(int id, int state) {
    struct dm_request q = {0};
    q.kind = DM_COMMAND_BUTTON;
    q.argument = id;
    q.button_state = state;
    return q;
}
static int media_pending(const struct receiver *r) {
    return r->core.hmi.media && r->core.events.transaction[CP_EVENT_COMMAND].pending;
}
/* Independent literals: Eso_Playback UUID and array values next5/previous6/release0. */
static void deliver(struct receiver *r, int peer_fd, struct ap_record_cipher *peer,
                    unsigned char value) {
    static const char uuid[] = "80e52f90-d37d-4b89-b6ff-eaf963d83c88";
    unsigned char sealed[8192], plain[8192];
    size_t at = 0, total = 0, consumed, n;
    struct ap_http_request http;
    struct bp_view view;
    unsigned object;
    const unsigned char *bytes;
    assert(media_pending(r) && r->event.tx_n && !r->event.tx_at);
    size_t expected = r->event.tx_n;
    assert(expected < sizeof(sealed));
    /* Backpressure retains the pending report until its full write. */
    assert(nonblock(r->event.fd) && nonblock(peer_fd));
    unsigned char padding[4096] = {0};
    ssize_t count;
    while ((count = send(r->event.fd, padding, sizeof(padding), 0)) > 0) {
    }
    assert(count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    assert(flush_channel(r, &r->event) && media_pending(r));
    while ((count = recv(peer_fd, padding, sizeof(padding), 0)) > 0) {
    }
    assert(count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    assert(flush_channel(r, &r->event) && !media_pending(r));
    while (at < expected) {
        ssize_t got = read(peer_fd, sealed + at, expected - at);
        assert(got > 0);
        at += (size_t)got;
    }
    at = 0;
    while (at < expected) {
        assert(ap_record_open(peer, sealed + at, expected - at, plain + total,
                              sizeof(plain) - total, &consumed, &n) == 1);
        at += consumed;
        total += n;
    }
    assert(ap_http_parse(plain, total, &http) == 1 && http.total == total);
    assert(!strcmp(http.method, "POST") && !strcmp(http.path, "/command"));
    assert(bp_open(&view, plain + http.head, http.body));
    assert(bp_dict(&view, view.root, "type", &object));
    assert(bp_bytes(&view, object, BP_ASCII_STRING, &bytes, &n));
    assert(n == 13 && !memcmp(bytes, "hidSendReport", n));
    assert(bp_dict(&view, view.root, "uuid", &object));
    assert(bp_bytes(&view, object, BP_ASCII_STRING, &bytes, &n));
    assert(n == sizeof(uuid) - 1 && !memcmp(bytes, uuid, n));
    assert(bp_dict(&view, view.root, "hidReport", &object));
    assert(bp_bytes(&view, object, BP_DATA, &bytes, &n));
    assert(n == 1 && bytes[0] == value);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
}
int main(void) {
    struct receiver *r = calloc(1, sizeof(*r));
    struct ap_record_cipher peer;
    const unsigned char key[32] = {0};
    int sockets[2];
    struct dm_state state = {0};
    struct dm_request next = button(DM_BUTTON_SKIP_FORWARD, DM_BUTTON_PRESSED);
    struct dm_request release = button(DM_BUTTON_SKIP_FORWARD, DM_BUTTON_RELEASED);
    struct dm_request previous = button(DM_BUTTON_SKIP_BACKWARD, DM_BUTTON_PRESSED);
    struct dm_request taken;
    assert(r && !cp_log_start(STDOUT_FILENO, "TEST"));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    r->event.fd = sockets[0];
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    r->core.record.accepted = r->event.encrypted = 1;
    ap_record_init(&r->event.cipher, key, key);
    ap_record_init(&peer, key, key);
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r));
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    /* Screen ownership alone cannot authorize media; audio alone can. */
    state.screen = AM_CONTROLLER;
    state.audio = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_ERR_INPUT_FOCUS);
    state.screen = AM_ACCESSORY;
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
    /* Media needs no iAP2 tunnel: it is an AirPlay event-channel command. */
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &release) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && media_pending(r) && !r->core.hmi.buttons);
    deliver(r, sockets[1], &peer, 5);
    assert(r->core.hmi.media_release_at > airplay_clock_now_ms());
    assert(wlan_hmi_tick(r, r->core.hmi.media_release_at - 1) && !media_pending(r));
    r->core.hmi.media_release_at = 0; /* Expire the local hold policy without sleeping. */
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && media_pending(r));
    deliver(r, sockets[1], &peer, 0);
    /* Repeat presses create no second edge. */
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &previous) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    deliver(r, sockets[1], &peer, 6);
    r->core.hmi.media_release_at = 0;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &previous) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && !media_pending(r));
    /* Loss of audio focus synthesizes neutral, including during the hold. */
    r->core.hmi.media_release_at = airplay_clock_now_ms() + 1000;
    state.audio = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && media_pending(r));
    deliver(r, sockets[1], &peer, 0);
    previous.button_state = DM_BUTTON_RELEASED;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &previous) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && !media_pending(r));
    previous.button_state = DM_BUTTON_PRESSED;
    /* A press accepted just before focus loss is rejected again at dequeue. */
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
    state.audio = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(!dsicarplay_take(receiver_fixture_dsi(r), &taken));
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    /* Adjacent stock skip pairs must retain a neutral edge between tracks. */
    for (unsigned i = 0; i < 2; ++i) {
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &release) == WD_OK);
    }
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    for (unsigned i = 0; i < 2; ++i) {
        deliver(r, sockets[1], &peer, 5);
        assert(!media_pending(r) && r->core.hmi.media_release_at);
        r->core.hmi.media_release_at = 0;
        assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && media_pending(r));
        deliver(r, sockets[1], &peer, 0);
    }
    /* Unpaired release is a no-op. Long-press seek is outside this descriptor. */
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &release) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && !media_pending(r));
    struct dm_request unknown = button(DM_BUTTON_SEEK_FORWARD, DM_BUTTON_PRESSED);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &unknown) == WD_ERR_INVALID_ARGUMENTS);
    /* A vanished native client releases its held report. */
    receiver_fixture_dsi(r)->clients[0].id = 17;
    next.client = 17;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    deliver(r, sockets[1], &peer, 5);
    receiver_fixture_dsi(r)->clients[0].id = 0;
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && media_pending(r));
    deliver(r, sockets[1], &peer, 0);
    next.client = 0;
    /* Saved burst: four accepted pairs fill the eight-entry queue. Additional
     * complete pairs must be rejected without losing any admitted release. */
    previous.button_state = DM_BUTTON_RELEASED;
    for (unsigned i = 0; i < 24; ++i) {
        struct dm_request press = button(DM_BUTTON_SKIP_BACKWARD, DM_BUTTON_PRESSED);
        enum wd_error expected = i < 4 ? WD_OK : WD_ERR_QUEUE_FULL;
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &press) == expected);
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &previous) == WD_OK);
        assert(!dsicarplay_input_failed(receiver_fixture_dsi(r)));
    }
    assert(receiver_fixture_dsi(r)->count == DM_QUEUE_CAPACITY);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    for (unsigned i = 0; i < 4; ++i) {
        deliver(r, sockets[1], &peer, 6);
        r->core.hmi.media_release_at = 0;
        assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
        deliver(r, sockets[1], &peer, 0);
        assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    }
    assert(!media_pending(r) && !r->core.hmi.media_value && !receiver_fixture_dsi(r)->count);
    /* Other commands cannot take a slot reserved for an outstanding release. */
    state.screen = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
    struct dm_request ui = {0};
    ui.kind = DM_COMMAND_UI;
    ui.argument = DM_UI_HOME;
    ui.client = next.client;
    for (unsigned i = 0; i < 6; ++i)
        assert(dsicarplay_admit(receiver_fixture_dsi(r), &ui) == WD_OK);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &ui) == WD_ERR_QUEUE_FULL);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &release) == WD_OK);
    assert(!dsicarplay_input_failed(receiver_fixture_dsi(r)));
    wlan_hmi_close(r);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(!dsicarplay_take(receiver_fixture_dsi(r), &taken) && !r->core.hmi.media_value);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()) && media_pending(r));
    /* Close before delivery clears all pending/held state; reconnect starts neutral. */
    wlan_hmi_close(r);
    /* Session close discards the sealed channel; reconnect rekeys both ends. */
    r->event.tx_n = r->event.tx_at = 0;
    ap_record_init(&r->event.cipher, key, key);
    ap_record_init(&peer, key, key);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(!media_pending(r) && !r->core.hmi.media_value);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &next) == WD_OK);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    deliver(r, sockets[1], &peer, 5);
    wlan_hmi_close(r);
    receiver_fixture_platform_stop(r);
    close(sockets[0]);
    close(sockets[1]);
    free(r);
    cp_log_stop();
    puts("Media buttons: literal encrypted Eso_Playback vectors, background audio focus, hold, duplicate, "
         "client/focus loss, burst pair reservations and reconnect passed");
    return 0;
}
