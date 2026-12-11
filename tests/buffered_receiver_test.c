#include "../src/carplay_manager/wlan/receiver.c"
#include "wireless_receiver_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include <assert.h>
static void tick(struct receiver *r) {
    struct timespec pause = {0, 5000000};
    wireless_audio_tick(r);
    assert(wireless_buffered_tick(r));
    assert(audio_setup_complete(r));
    nanosleep(&pause, NULL);
}
static void request(struct receiver *r, const unsigned char *body, size_t size, const char *method,
                    unsigned expected, unsigned char *out, size_t *out_size) {
    struct ap_http_request q = {0};
    struct ap_record_cipher peer;
    unsigned char key[32] = {0};
    size_t used;
    strcpy(q.method, method);
    strcpy(q.cseq, "1");
    q.body = size;
    r->control.tx_at = r->control.tx_n = 0;
    r->control.encrypted = 1;
    ap_record_init(&r->control.cipher, key, key);
    ap_record_init(&peer, key, key);
    assert(handle(r, &r->control, &q, body));
    if (r->core.setup.active && r->audio[RX_AUDIO_MEDIA].state.active) {
        receiver_fixture_dsi(r)->media.published = 1;
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 2));
    }
    for (unsigned i = 0; (r->core.setup.active || r->buffered.pending) && i < 1000; ++i) {
        tick(r);
    }
    assert(!r->core.setup.active && !r->buffered.pending);
    *out_size = 0;
    for (size_t at = 0; at < r->control.tx_n;) {
        size_t plain;
        assert(ap_record_open(&peer, r->control.tx + at, r->control.tx_n - at, out + *out_size,
                              AP_HTTP_MAX - *out_size, &used, &plain) == 1);
        at += used;
        *out_size += plain;
    }
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "RTSP/1.0 %u", expected);
    assert(!memcmp(out, prefix, strlen(prefix)));
}
/* Leaves a loopback TCP port in TIME_WAIT on the listening side, as a closed
 * type 103 data connection does on the HU, and returns that port. */
static unsigned time_wait_port(void) {
    struct sockaddr_in a = {0};
    socklen_t n = sizeof(a);
    struct timespec pause = {0, 50000000};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int listener = socket(AF_INET, SOCK_STREAM, 0), client = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0 && client >= 0);
    /* The earlier data listener came from receiver_listen_on, which sets
     * SO_REUSEADDR; Linux honours a rebind only when both sockets set it. */
    int reuse = 1;
    assert(!setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)));
    assert(!bind(listener, (struct sockaddr *)&a, sizeof(a)) && !listen(listener, 1));
    assert(!getsockname(listener, (struct sockaddr *)&a, &n));
    assert(!connect(client, (struct sockaddr *)&a, sizeof(a)));
    int accepted = accept(listener, NULL, NULL);
    assert(accepted >= 0);
    close(accepted);
    nanosleep(&pause, NULL);
    close(client);
    close(listener);
    nanosleep(&pause, NULL);
    int probe = socket(AF_INET, SOCK_STREAM, 0);
    assert(probe >= 0 && bind(probe, (struct sockaddr *)&a, sizeof(a)) && errno == EADDRINUSE);
    close(probe);
    return ntohs(a.sin_port);
}
int main(int argc, char **argv) {
    assert(argc == 4);
    assert(!cp_log_start(STDERR_FILENO, "BAP_TEST"));
    struct receiver *r = calloc(1, sizeof(*r));
    unsigned char body[AP_HTTP_MAX], out[AP_HTTP_MAX];
    assert(r);
    r->gate = argv[2];
    r->token = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    r->audio_helper = argv[3];
    r->listener = r->event_listener = r->data_listener = r->data_fd = r->timing_fd = -1;
    r->control.fd = r->event.fd = r->audio_service.fd = -1;
    r->core.screen[0].owner = r->core.screen[1].owner = -1;
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->bind_address.s_addr = r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
    /* Car log 2026-12-04: SETUP 103 after a 102 stream got 503 because the
     * fixed data port was still in TIME_WAIT from the earlier 103 stream. */
    unsigned waiting = time_wait_port(), rebound = 0;
    int fd = receiver_listen_on(r, &rebound, 0, waiting);
    assert(fd >= 0 && rebound == waiting);
    close(fd);
    receiver_fixture_profile(r);
    receiver_fixture_dsi(r)->clients[0].id = 17;
    receiver_fixture_dsi(r)->clients[0].notifications = 1u << DM_ATTRIBUTE_AUDIO;
    receiver_fixture_dsi(r)->configuration_client = 17;
    cm_native_session_publish(&r->native, 1);
    struct dm_state state = {0};
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(airplay_clock_init(&r->feedback_clock));
    /* A negotiated key is session metadata, not a changed HMI capability. */
    assert(wireless_buffered_info(r));
    struct bp_view view;
    unsigned obj;
    assert(bp_open(&view, r->info, r->info_n));
    assert(!bp_dict(&view, view.root, WI_FIELD_MAIN_BUFFERED_INFO, &obj));
    r->main_buffered = 1;
    assert(wireless_buffered_info(r) && bp_open(&view, r->info, r->info_n));
    assert(bp_dict(&view, view.root, WI_FIELD_MAIN_BUFFERED_INFO, &obj));
    FILE *f = fopen(argv[1], "rb");
    assert(f);
    const char *methods[] = {
        "SETUP",         "SETUP",   "SETMAGICCOOKIE", "SETRATE",  "GETANCHOR", "SETRATEANCHORTIME",
        "FLUSHBUFFERED", "SETRATE", "TEARDOWN",       "TEARDOWN", "SETUP",     "TEARDOWN",
        "SETUP",         "SETUP",   "TEARDOWN",       "SETUP",    "TEARDOWN",  "TEARDOWN"};
    const unsigned expected[] = {461, 200, 200, 200, 200, 200, 200, 400, 200,
                                 200, 200, 200, 200, 200, 200, 200, 200, 200};
    uint64_t started_generation = 0;
    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        unsigned char length[2];
        assert(fread(length, 1, sizeof(length), f) == sizeof(length));
        size_t n = (size_t)bap_be(length, sizeof(length)), out_size;
        assert(n <= sizeof(body) && fread(body, 1, n, f) == n);
        request(r, body, n, methods[i], expected[i], out, &out_size);
        if (i == 1) {
            assert(cp_audio_lane_ready(&r->audio[RX_AUDIO_MEDIA]));
            started_generation = r->audio[RX_AUDIO_MEDIA].state.generation;
            struct ap_http_request response;
            assert(ap_http_parse(out, out_size, &response) == 1);
            assert(bp_open(&view, out + response.head, response.body));
            unsigned array, item;
            uint64_t buffer;
            assert(bp_dict(&view, view.root, "streams", &array) &&
                   bp_array_at(&view, array, 0, &item));
            assert(bp_dict(&view, item, "audioBufferSize", &obj) && bp_uint(&view, obj, &buffer));
            assert(buffer == 5000000);
            assert(!bp_dict(&view, item, "controlPort", &obj));
        }
        if (i == 7) {
            assert(r->audio[RX_AUDIO_MEDIA].state.generation == started_generation);
        }
        if (i == 4) {
            /* Round-trip the receiver's NTP anchor through the real parser.
             * Literal field names independently check the flattened wire form. */
            struct ap_http_request response;
            assert(ap_http_parse(out, out_size, &response) == 1);
            assert(bp_open(&view, out + response.head, response.body));
            const char *fields[] = {"mediaTimeValue",  "mediaTimeScale",        "networkTimeSecs",
                                    "networkTimeFrac", "networkTimeTimelineID", "networkTimeFlags"};
            int64_t numbers[6];
            uint64_t fraction;
            for (unsigned j = 0; j < 6; ++j) {
                assert(
                    bp_dict(&view, view.root, fields[j], &obj) &&
                    (j == 3 ? bp_uint(&view, obj, &fraction) : bp_sint(&view, obj, &numbers[j])));
            }
            /* AirTunesTime: 1970-epoch seconds and a 64-bit fraction whose
             * low 32 bits are below NTP64 resolution. */
            assert(numbers[2] > 0 && numbers[2] < INT64_C(0x100000000) - INT64_C(2208988800));
            assert(!(fraction & UINT64_C(0xffffffff)));
            for (unsigned invalid = 0; invalid < 2; ++invalid) {
                unsigned keys[9], values[9];
                bp_init(&r->writer);
                for (unsigned j = 0; j < 6; ++j) {
                    keys[j] = (unsigned)bp_text(&r->writer, fields[j]);
                    values[j] =
                        j == 3 ? (unsigned)bp_int(&r->writer, fraction)
                               : (unsigned)bp_signed_int(&r->writer, j == 4 ? invalid : numbers[j]);
                }
                keys[6] = (unsigned)bp_text(&r->writer, "rate");
                values[6] = (unsigned)bp_int(&r->writer, 1);
                keys[7] = (unsigned)bp_text(&r->writer, "firstAudibleMediaTimeValue");
                values[7] = (unsigned)bp_signed_int(&r->writer, numbers[0] + 17);
                keys[8] = (unsigned)bp_text(&r->writer, "firstAudibleMediaTimeScale");
                values[8] = (unsigned)bp_int(&r->writer, 48000);
                int root = bp_object(&r->writer, keys, values, 9);
                size_t encoded;
                assert(root >= 0 && bp_finish(&r->writer, (unsigned)root, &encoded));
                memcpy(body, r->writer.bytes, encoded);
                request(r, body, encoded, "SETRATEANCHORTIME", invalid ? 400 : 200, out, &out_size);
                assert(r->buffered.anchor.first_sample == numbers[0] + 17);
            }
        }
        if (i == 8) {
            assert(cp_audio_lane_ready(&r->audio[RX_AUDIO_MEDIA]));
            assert(r->audio[RX_AUDIO_MEDIA].state.generation == started_generation);
        }
        if (i == 10) {
            assert(cp_audio_lane_ready(&r->audio[RX_AUDIO_MEDIA]));
            assert(r->audio[RX_AUDIO_MEDIA].state.generation > started_generation);
        }
        /* Media handover both ways on the shared lane; each replaced stream's
         * late TEARDOWN, with its own ID, leaves the new stream playing. */
        const struct cp_audio_lane *media = &r->audio[RX_AUDIO_MEDIA];
        if (i == 13 || i == 14) {
            assert(cp_audio_lane_ready(media) && media->type == RX_STREAM_MAIN_HIGH_AUDIO);
            assert(media->id == 1021 && media->retired_type == RX_STREAM_MAIN_BUFFERED_AUDIO);
            assert(media->retired_id == 1031 && media->retired_id_present);
            assert(media->data_port != media->retired_data_port);
        }
        if (i == 15 || i == 16) {
            assert(cp_audio_lane_ready(media) && media->type == RX_STREAM_MAIN_BUFFERED_AUDIO);
            assert(media->id == 1032 && media->retired_type == RX_STREAM_MAIN_HIGH_AUDIO);
            assert(media->retired_id == 1021);
        }
        if (i == 17) {
            assert(!media->state.active);
        }
    }
    fclose(f);
    session_close(r);
    for (unsigned i = 0; r->audio_service.pid && i < 1000; ++i) {
        tick(r);
    }
    assert(!r->audio_service.pid);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_puts("Type103 receiver: negotiated info, SETUP/READY/START, cookie/rate ACK, flush and "
                "selective teardown PASS");
    cp_log_stop();
    return 0;
}
