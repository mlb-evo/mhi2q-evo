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
    for (unsigned i = 0; (r->core.setup.active || r->buffered.pending) && i < 1000; ++i) {
        struct dsicarplay_provider *d = receiver_fixture_dsi(r);
        struct wd_audio_transaction *roles[] = {&d->media, &d->alert, &d->telephony,
                                                &d->microphone};
        for (unsigned j = 0; j < sizeof(roles) / sizeof(roles[0]); ++j) {
            if (roles[j]->pending && roles[j]->prepared) {
                roles[j]->published = 1;
                assert(dsicarplay_audio_ack(d, 17, roles[j]->audio_type));
            }
        }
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
static void concurrent_opus(struct receiver *r) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(fd >= 0);
    for (unsigned sequence = 0; sequence < 15; ++sequence) {
        for (unsigned i = 0; i < RX_AUDIO_COUNT; ++i) {
            const struct cp_audio_lane *a = &r->audio[i];
            if (!a->state.active || a->type != RX_STREAM_MAIN_AUDIO) {
                continue;
            }
            struct wac_stream codec;
            assert(wac_init(&codec, r->verify.shared, a->id, a->format));
            /* Independent literal RTP header and valid 20-ms Opus silence. */
            unsigned char wire[39] = {0x80, 0x64};
            const unsigned char opus[] = {0xf8, 0xff, 0xfe};
            wire[3] = (unsigned char)sequence;
            uint32_t timestamp = sequence * 320u;
            for (unsigned j = 0; j < 4; ++j) {
                wire[4 + j] = (unsigned char)(timestamp >> (24u - j * 8u));
            }
            unsigned char nonce[12] = {0};
            nonce[4] = wire[31] = (unsigned char)sequence;
            assert(crypto_chacha20poly1305_seal(codec.key, nonce, wire + 4, 8, opus, sizeof(opus),
                                                wire + 12));
            struct sockaddr_in peer = {0};
            peer.sin_family = AF_INET;
            peer.sin_addr = r->peer_address;
            peer.sin_port = htons((uint16_t)a->data_port);
            assert(sendto(fd, wire, sizeof(wire), 0, (struct sockaddr *)&peer, sizeof(peer)) ==
                   sizeof(wire));
            wac_clear(&codec);
        }
        for (unsigned j = 0; j < 4; ++j) {
            tick(r);
        }
    }
    for (unsigned j = 0; j < 60; ++j) {
        tick(r);
    }
    for (unsigned i = 0; i < RX_AUDIO_COUNT; ++i) {
        const struct cp_audio_lane *a = &r->audio[i];
        if (a->type != RX_STREAM_MAIN_AUDIO) {
            continue;
        }
        assert(cp_audio_lane_ready(a) && a->state.stats.decoded_samples &&
               a->state.stats.driver_bytes);
    }
    close(fd);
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
    r->settings_listener = r->settings_fd = -1;
    r->control.fd = r->event.fd = r->audio_service.fd = -1;
    r->core.screen[0].owner = r->core.screen[1].owner = -1;
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->bind_address.s_addr = r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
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
    const unsigned expected[] = {200, 200, 200, 400, 400, 200, 400, 200, 200};
    const unsigned counts[] = {1, 2, 3, 3, 3, 3, 3, 1, 0};
    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        unsigned char length[2];
        assert(fread(length, 1, 2, f) == 2);
        size_t n = (size_t)bap_be(length, 2), out_size;
        assert(n <= sizeof(body) && fread(body, 1, n, f) == n);
        request(r, body, n, i < 3 || i == 5 ? "SETUP" : "TEARDOWN", expected[i], out, &out_size);
        unsigned active = 0;
        for (unsigned j = 0; j < RX_AUDIO_COUNT; ++j) {
            if (r->audio[j].state.active) {
                assert(cp_audio_lane_ready(&r->audio[j]));
                ++active;
            }
        }
        assert(active == counts[i]);
        if (i == 2) {
            concurrent_opus(r);
        }
        if (i == 5) {
            const struct cp_audio_engine engine = wireless_audio_engine(r);
            int alert = cp_audio_select(&engine, 100, 1, 84, 0, AP_SETUP_ROLE_ABSENT);
            assert(alert >= 0 && r->audio[alert].state.retiring_generation == 0);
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
    cp_log_puts("WLAN role streams: concurrent same-type roles, atomic selectors, case-normalized "
                "replacement and stale IDs PASS");
    cp_log_stop();
    return 0;
}
