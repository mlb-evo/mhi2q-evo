#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "wireless_receiver_fixture.h"
#include <sys/wait.h>
static void tick(struct receiver *r, unsigned milliseconds) {
    uint64_t until = airplay_clock_now_ms() + milliseconds;
    do {
        struct timespec wait = {0, 5000000};
        wireless_audio_tick(r);
        assert(audio_setup_complete(r));
        nanosleep(&wait, NULL);
    } while (airplay_clock_now_ms() < until);
}
static void media_feedback_profile(void) {
    struct receiver *r = calloc(1, sizeof(*r));
    assert(r);
    struct cp_audio_lane *a = &r->audio[RX_AUDIO_MEDIA];
    a->state.active = a->state.started = 1;
    a->type = RX_STREAM_MAIN_HIGH_AUDIO;
    a->state.stats.sample_rate = 48000;
    a->state.stats.anchored = 1;
    unsigned streams, entry, field;
    uint64_t value;
    struct ap_http_request request = {0}, response;
    strcpy(request.method, "POST");
    strcpy(request.path, "/feedback");
    r->core.lifetime.phase = CP_PHASE_SESSION;
    assert(handle_session(r, &r->control, &request, NULL));
    assert(ap_http_parse(r->control.tx, r->control.tx_n, &response) == 1);
    assert(response.response && !strcmp(response.path, "200") && response.body);
    struct bp_view v;
    assert(bp_open(&v, r->control.tx + response.head, response.body));
    assert(bp_dict(&v, v.root, "streams", &streams) && bp_array_at(&v, streams, 0, &entry));
    assert(bp_dict(&v, entry, "type", &field) && bp_uint(&v, field, &value) && value == 102);
    assert(bp_dict(&v, entry, "sampleRate", &field) && bp_uint(&v, field, &value) &&
           value == 48000);
    assert(!bp_dict(&v, entry, "sampleTime", &field));
    assert(!bp_dict(&v, entry, "timestamp", &field));
    a->state.started = 0;
    r->control.tx_n = r->control.tx_at = 0;
    assert(handle_session(r, &r->control, &request, NULL));
    assert(ap_http_parse(r->control.tx, r->control.tx_n, &response) == 1);
    assert(response.response && !strcmp(response.path, "200") && !response.body);
    free(r);
}
int main(int argc, char **argv) {
    struct receiver *r = calloc(1, sizeof(*r));
    struct ap_http_request q = {0};
    unsigned char setup[BP_MAX_BYTES], packets[13][WAC_MAX_DATAGRAM], bad[WAC_MAX_DATAGRAM];
    unsigned sizes[13], order[] = {1, 0, 3, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    struct sockaddr_in address = {0};
    int control[2], udp = -1;
    unsigned expected_replays = 1;
    FILE *input;
    size_t n;
    assert(argc == 5 && r);
    assert(!cp_log_start(STDERR_FILENO, "MEDIA_TEST"));
    media_feedback_profile();
    input = fopen(argv[1], "rb");
    assert(input);
    n = fread(setup, 1, sizeof(setup), input);
    fclose(input);
    input = fopen(argv[2], "rb");
    assert(input);
    for (unsigned i = 0; i < 13; ++i) {
        unsigned char length[2];
        assert(fread(length, 1, 2, input) == 2);
        sizes[i] = ((unsigned)length[0] << 8) | length[1];
        assert(sizes[i] <= sizeof(packets[i]) && fread(packets[i], 1, sizes[i], input) == sizes[i]);
    }
    fclose(input);
    r->control.fd = r->event.fd = r->listener = r->data_fd = r->data_listener = r->timing_fd =
        r->event_listener = -1;
    r->settings_listener = r->settings_fd = -1;
    r->audio_service.fd = -1;
    for (unsigned i = 0; i < RX_SCREEN_COUNT; ++i)
        r->core.screen[i].owner = -1;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    r->control.fd = control[0];
    r->bind_address.s_addr = r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
    r->core.lifetime.phase = CP_PHASE_SESSION;
    for (unsigned i = 0; i < 32; ++i)
        r->verify.shared[i] = (unsigned char)i;
    receiver_fixture_profile(r);
    receiver_fixture_dsi(r)->clients[0].id = 17;
    receiver_fixture_dsi(r)->clients[0].notifications = 1u << 12;
    receiver_fixture_dsi(r)->configuration_client = 17;
    cm_native_session_publish(&r->native, 1);
    struct dm_state state = {0};
    int waiting_owner = getenv("WAI_TEST_OWNER_WAIT") || getenv("WAI_TEST_OWNER_TIMEOUT") ||
                        getenv("WAI_TEST_OWNER_SESSION_END");
    state.audio = waiting_owner ? AM_ACCESSORY : AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    r->audio_helper = argv[3];
    if (getenv("WAI_TEST_SPAWN_FAIL"))
        r->audio_helper = "/nonexistent/wireless-media-test-helper";
    strcpy(q.method, "SETUP");
    strcpy(q.path, "/stream");
    strcpy(q.cseq, "19");
    q.body = n;
    assert(handle_session(r, &r->control, &q, setup));
    assert(r->core.setup.active && !r->control.tx_n);
    struct cp_audio_lane *a = &r->audio[RX_AUDIO_MEDIA];
    assert(a->state.active && a->id == UINT64_MAX && a->peer_control_port == 53132);
    assert(a->data_port && a->control_port && a->data_port != a->control_port);
    uint64_t prepare_deadline = a->state.deadline;
    assert(receiver_fixture_dsi(r)->media.deadline == prepare_deadline);
    assert(!a->state.configured && !receiver_fixture_dsi(r)->media.prepared);
    assert(!receiver_fixture_dsi(r)->clients[0].audio_changed);
    assert(
        dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, DM_AUDIO_MEDIA)); /* before preparation */
    assert(!receiver_fixture_dsi(r)->media.acknowledged);
    if (getenv("WAI_TEST_BAD_CONFIG"))
        a->format = WAC_FORMAT_PCM_S16_48000_STEREO;
    wireless_audio_tick(r); /* CONFIGURE precedes publication and HMI ACK */
    assert(audio_setup_complete(r));
    if (getenv("WAI_TEST_PREPARE_TIMEOUT"))
        a->state.deadline = airplay_clock_now_ms();
    for (unsigned wait = 0; !a->state.ready && a->state.active && wait < 200; ++wait) {
        tick(r, 5);
    }
    if (getenv("WAI_TEST_SPAWN_FAIL") || getenv("WAI_TEST_BAD_CONFIG") ||
        getenv("WAI_TEST_PREPARE_TIMEOUT")) {
        assert(!a->state.active && !r->core.setup.active);
        assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
        assert(!receiver_fixture_dsi(r)->media.prepared &&
               !receiver_fixture_dsi(r)->media.published);
        goto cleanup;
    }
    assert(a->state.ready && a->state.configured && !a->state.started && !a->state.start_sent);
    assert(r->audio_service.pid > 0 && receiver_fixture_dsi(r)->media.prepared);
    assert(!r->control.tx_n);
    assert(
        dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, DM_AUDIO_MEDIA)); /* still unpublished */
    assert(!receiver_fixture_dsi(r)->media.acknowledged);
    if (waiting_owner) {
        assert(receiver_fixture_dsi(r)->clients[0].audio_changed);
        assert(dsicarplay_media_publication_ready(
            receiver_fixture_dsi(r), &receiver_fixture_dsi(r)->clients[0], airplay_clock_now_ms()));
        receiver_fixture_dsi(r)->media.published = 1; /* mock successful early AO dispatch */
        receiver_fixture_dsi(r)->clients[0].audio_changed = 0;
        if (getenv("WAI_TEST_OWNER_TIMEOUT") || getenv("WAI_TEST_OWNER_SESSION_END")) {
            if (getenv("WAI_TEST_OWNER_TIMEOUT")) {
                receiver_fixture_dsi(r)->media.deadline = a->state.deadline =
                    airplay_clock_now_ms();
            } else {
                cm_native_session_publish(&r->native, 0);
                cm_native_session_publish(&r->native, 1);
            }
            tick(r, 20);
            assert(!a->state.active && !r->core.setup.active);
            assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
            state.audio = AM_CONTROLLER;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
            assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, DM_AUDIO_MEDIA));
            tick(r, 10);
            assert(!a->state.started && !receiver_fixture_dsi(r)->media.granted);
            goto cleanup;
        }
        if (getenv("WAI_TEST_OWNER_BEFORE_ACK")) {
            state.audio = AM_CONTROLLER;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
        }
        /* OWNER_WAIT intentionally never sends phone ownership: ACK alone
         * must authorize driver preparation and successful SETUP. */
        assert(a->state.deadline == prepare_deadline);
    }
    assert(dsicarplay_media_dispatch_begin(
        receiver_fixture_dsi(r), &receiver_fixture_dsi(r)->clients[0], airplay_clock_now_ms()));
    receiver_fixture_dsi(r)->media.dispatching = 0; /* mock successful AO dispatch */
    /* Elapsed service budget must not expire an in-flight HMI wait. */
    a->state.deadline = airplay_clock_now_ms();
    tick(r, 10);
    assert(a->state.active && !a->state.start_sent && r->core.setup.active);
    if (getenv("WAI_TEST_CANCEL") || getenv("WAI_TEST_ACK_TIMEOUT")) {
        if (getenv("WAI_TEST_CANCEL")) {
            state.audio = AM_CONTROLLER;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
            state.audio = AM_ACCESSORY;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
        } else
            receiver_fixture_dsi(r)->media.deadline = airplay_clock_now_ms();
        tick(r, 20);
        assert(!a->state.active && !r->core.setup.active);
        assert(!a->state.started && a->state.generation > 0);
        assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 2));
        tick(r, 10);
        assert(!a->state.started && a->state.generation > 0);
        goto cleanup;
    }
    assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 3));
    assert(!dsicarplay_audio_ack(receiver_fixture_dsi(r), 99, 2));
    if (!receiver_fixture_dsi(r)->media.acknowledged) {
        tick(r, 10);
        assert(!a->state.started && r->core.setup.active);
    }
    if (getenv("WAI_TEST_START_GATE")) {
        struct wai_message message;
        /* Withhold HMI ACK and START while data is queued. */
        for (unsigned attempt = 0; !a->state.ready && attempt < 200; ++attempt) {
            struct timespec pause = {0, 5000000};
            int rc = wai_receive(r->audio_service.fd, &message, r->audio_service.generation);
            assert(rc >= 0);
            if (rc == 1) {
                assert(message.op == WAI_READY || message.op == WAI_STATUS);
                if (message.op == WAI_READY)
                    a->state.ready = 1;
            }
            nanosleep(&pause, NULL);
        }
        assert(a->state.ready && !a->state.started && !r->control.tx_n);
        udp = socket(AF_INET, SOCK_DGRAM, 0);
        assert(udp >= 0);
        address.sin_family = AF_INET;
        address.sin_addr = r->bind_address;
        address.sin_port = htons((uint16_t)a->data_port);
        assert(sendto(udp, packets[0], sizes[0], 0, (struct sockaddr *)&address, sizeof(address)) ==
               (ssize_t)sizes[0]);
        struct timespec pause = {0, 300000000};
        nanosleep(&pause, NULL);
        unsigned reports = 0;
        while (wai_receive(r->audio_service.fd, &message, r->audio_service.generation) == 1) {
            assert(message.op == WAI_STATUS && !message.stats.authenticated &&
                   !message.stats.decoded_samples && !message.stats.driver_bytes);
            ++reports;
        }
        assert(reports);
        expected_replays = 2; /* queued packet plus normal duplicate below */
    }
    assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 2));
    wireless_audio_tick(r);
    assert(audio_setup_complete(r));
    assert(a->state.driver_preparing && a->state.deadline >= prepare_deadline);
    if (getenv("WAI_TEST_DRIVER_PREPARE_TIMEOUT")) {
        a->state.deadline = airplay_clock_now_ms();
        tick(r, 20);
        assert(!a->state.active && !r->core.setup.active);
        assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
        goto cleanup;
    }
    if (getenv("WAI_TEST_STALE_CONTROL")) {
        struct wai_message message;
        wai_init(&message, WAI_START, r->audio_service.generation + 1u);
        message.lane = WAI_MEDIA;
        message.stream_generation = a->state.generation;
        assert(wai_send(r->audio_service.fd, &message) == 1);
        tick(r, 100);
        assert(!a->state.active && !a->state.stats.driver_bytes && !r->core.setup.active);
        assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
        goto cleanup;
    }
    for (unsigned wait = 0; !a->state.started && a->state.active && wait < 200; ++wait) {
        tick(r, 5);
    }
    if (getenv("WAI_TEST_OPEN_FAIL") || getenv("WAI_TEST_SPAWN_FAIL") ||
        getenv("WAI_TEST_PARAMS_FAIL") || getenv("WAI_TEST_BAD_CONFIG")) {
        assert(!a->state.active && !r->core.setup.active);
        assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
        goto cleanup;
    }
    assert(a->state.ready && a->state.started);
    assert(r->audio_service.pid > 0 && a->state.configured);
    if (getenv("WAI_TEST_KILL")) {
        kill(r->audio_service.pid, SIGKILL);
        tick(r, 100);
        assert(!a->state.active);
        goto cleanup;
    }
    assert(a->state.started && !r->core.setup.active);
    assert(strstr((char *)r->control.tx, "RTSP/1.0 200"));
    const unsigned char *body =
        (const unsigned char *)strstr((char *)r->control.tx, "\r\n\r\n") + 4;
    struct bp_view view;
    unsigned list, item, object;
    uint64_t id;
    assert(bp_open(&view, body, r->control.tx_n - (size_t)(body - r->control.tx)));
    assert(bp_dict(&view, view.root, "streams", &list) && bp_array_at(&view, list, 0, &item));
    assert(bp_dict(&view, item, "streamConnectionID", &object) && bp_uint(&view, object, &id) &&
           id == UINT64_MAX);
    if (udp < 0)
        udp = socket(AF_INET, SOCK_DGRAM, 0);
    assert(udp >= 0);
    address.sin_family = AF_INET;
    address.sin_addr = r->bind_address;
    address.sin_port = htons((uint16_t)a->data_port);
    for (unsigned i = 0; i < 13; ++i)
        assert(sendto(udp, packets[order[i]], sizes[order[i]], 0, (struct sockaddr *)&address,
                      sizeof(address)) == (ssize_t)sizes[order[i]]);
    assert(sendto(udp, packets[0], sizes[0], 0, (struct sockaddr *)&address, sizeof(address)) ==
           (ssize_t)sizes[0]);
    memcpy(bad, packets[0], sizes[0]);
    bad[16] ^= 1;
    assert(sendto(udp, bad, sizes[0], 0, (struct sockaddr *)&address, sizeof(address)) ==
           (ssize_t)sizes[0]);
    if (getenv("WAI_TEST_PARENT_TIMEOUT")) {
        struct timespec pause = {3, 300000000};
        int child_status;
        pid_t child = r->audio_service.pid;
        nanosleep(&pause, NULL);
        assert(waitpid(child, &child_status, WNOHANG) == child);
        assert(WIFEXITED(child_status) && WEXITSTATUS(child_status) != 0);
        tick(r, 20);
        assert(!a->state.active && !r->audio_service.pid && r->audio_service.fd == -1);
        close(udp);
        goto cleanup;
    }
    if (!getenv("WAI_TEST_DRIVER_FAIL") && !getenv("WAI_TEST_DRIVER_BLOCK") &&
        !getenv("WAI_TEST_UNDERRUN_LOOP") && !getenv("WAI_TEST_REPREPARE_FAIL")) {
        /* Freeze the parent loop entirely: UDP, authentication, AAC and driver
         * writes must complete in the child without another receiver tick. */
        struct timespec pause = {1, 800000000};
        struct wai_message report;
        unsigned completed = 0;
        uint64_t observed_bytes = a->state.stats.driver_bytes;
        uint64_t observed_authenticated = a->state.stats.authenticated;
        nanosleep(&pause, NULL);
        /* Drain old status snapshots before waiting for the fresh one; the
         * bounded IPC queue may have filled during negotiated buffering. */
        for (unsigned attempt = 0; attempt < 200 && !completed; ++attempt) {
            int received = wai_receive(r->audio_service.fd, &report, r->audio_service.generation);
            assert(received >= 0);
            if (!received) {
                struct timespec wait = {0, 5000000};
                nanosleep(&wait, NULL);
                continue;
            }
            assert(report.op == WAI_STATUS && !report.size);
            if (report.stats.driver_bytes == 13u * 4096u) {
                assert(report.stats.authenticated == 13 &&
                       report.stats.replays == expected_replays && report.stats.auth_failures == 1);
                assert(report.stats.decoded_samples == 13u * 1024u);
                completed = 1;
            }
        }
        assert(completed && a->state.stats.driver_bytes == observed_bytes &&
               a->state.stats.authenticated == observed_authenticated);
    }
    for (unsigned wait = 0;
         a->state.active && a->state.stats.driver_bytes < 13u * 4096u && wait < 800; ++wait) {
        tick(r, 5);
    }
    if (getenv("WAI_TEST_DRIVER_FAIL") || getenv("WAI_TEST_DRIVER_BLOCK") ||
        getenv("WAI_TEST_UNDERRUN_LOOP") || getenv("WAI_TEST_REPREPARE_FAIL")) {
        assert(!a->state.active);
        if (!getenv("WAI_TEST_REPREPARE_FAIL"))
            assert(a->state.stats.driver_bytes == 0);
        close(udp);
        goto cleanup;
    }
    assert(a->state.active && a->state.stats.authenticated == 13 &&
           a->state.stats.replays == expected_replays && a->state.stats.auth_failures == 1);
    assert(a->state.stats.decoded_samples == 13u * 1024u &&
           a->state.stats.driver_bytes == 13u * 4096u);
    /* Replay the saved pause sequence: controller -> accessory, stream
     * TEARDOWN, controller -> controller, fresh SETUP on the same client. */
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    state.audio = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    tick(r, 100);
    assert(!a->state.active && !a->state.started);
    assert(receiver_fixture_dsi(r)->media.granted &&
           !receiver_fixture_dsi(r)->clients[0].media_retired);
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
    tick(r, 100);
    assert(!a->state.active && !a->state.closing && r->audio_service.pid > 0);
    assert(!a->state.stats.queued && r->audio_service.fd >= 0);
    close(udp);
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    /* Fresh stream/key/helper epoch must re-establish the HMI media route. */
    uint64_t previous_generation = a->state.generation;
    input = fopen(argv[4], "rb");
    assert(input);
    n = fread(setup, 1, sizeof(setup), input);
    fclose(input);
    r->control.tx_at = r->control.tx_n = 0;
    q.body = n;
    assert(handle_session(r, &r->control, &q, setup) && r->core.setup.active);
    assert(a->id == UINT64_MAX - 1u && r->audio_service.pid > 0 &&
           a->state.generation > previous_generation);
    assert(receiver_fixture_dsi(r)->media.pending && !receiver_fixture_dsi(r)->media.granted);
    for (unsigned wait = 0;
         a->state.active && !receiver_fixture_dsi(r)->media.prepared && wait < 200; ++wait) {
        tick(r, 5);
    }
    assert(a->state.active && a->state.ready && receiver_fixture_dsi(r)->clients[0].audio_changed);
    tick(r, 20);
    assert(!a->state.start_sent && !a->state.started && !a->state.stats.driver_bytes);
    assert(!r->control.tx_n && r->core.setup.active);
    assert(
        dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, DM_AUDIO_MEDIA)); /* before publication */
    assert(!receiver_fixture_dsi(r)->media.acknowledged);
    assert(dsicarplay_audio_publication_validity(&receiver_fixture_dsi(r)->clients[0], 1) ==
           DM_VALID);
    assert(dsicarplay_media_dispatch_begin(
        receiver_fixture_dsi(r), &receiver_fixture_dsi(r)->clients[0], airplay_clock_now_ms()));
    receiver_fixture_dsi(r)->media.dispatching = 0;
    tick(r, 20);
    assert(!a->state.start_sent && !r->control.tx_n); /* publication alone cannot start PCM */
    if (getenv("WAI_TEST_RESUME_ACK_TIMEOUT")) {
        receiver_fixture_dsi(r)->media.deadline = airplay_clock_now_ms();
        tick(r, 20);
        assert(!a->state.active && !a->state.start_sent && !a->state.stats.driver_bytes);
        assert(strstr((char *)r->control.tx, "RTSP/1.0 503"));
        assert(receiver_fixture_dsi(r)->clients[0].media_retired);
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, DM_AUDIO_MEDIA));
        assert(!receiver_fixture_dsi(r)->media.granted);
        goto cleanup;
    }
    assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, DM_AUDIO_MEDIA));
    for (unsigned wait = 0; a->state.active && !a->state.started && wait < 200; ++wait) {
        tick(r, 5);
    }
    assert(a->state.active && a->state.started && !r->core.setup.active);
    assert(a->state.generation > previous_generation);
    assert(!a->state.stats.decoded_samples && !a->state.stats.driver_bytes);
    assert(strstr((char *)r->control.tx, "RTSP/1.0 200"));
    assert(receiver_fixture_dsi(r)->media.granted && !receiver_fixture_dsi(r)->media.pending &&
           !receiver_fixture_dsi(r)->clients[0].media_retired);
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
cleanup:
    wireless_audio_service_stop(r);
    tick(r, 100);
    assert(!a->state.active && !r->audio_service.pid && r->audio_service.fd == -1 &&
           !a->state.stats.queued);
    close(control[0]);
    close(control[1]);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_puts("Media integration: literal SETUP/UDP, pending ACK, reorder/wrap/replay, raw AAC, "
                "host MOCK partial writes and reap PASS");
    cp_log_stop();
    return 0;
}
