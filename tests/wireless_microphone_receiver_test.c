/* Receiver + real audio helper, synthetic capture; no HU connection. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#include "wireless_receiver_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/common/wireless_audio/microphone_protocol.h"
static const uint64_t opus_formats[] = {0x10000000, 0x20000000, 0x40000000};
static const unsigned opus_steps[] = {320, 480, 960};
static int input_setup(struct receiver *r, uint64_t id, unsigned port, uint64_t format,
                       const char *role) {
    struct bp_writer w;
    struct bp_view v;
    unsigned keys[6], values[6];
    size_t n;
    struct setup_stream stream = {0};
    bp_init(&w);
    keys[0] = bp_text(&w, "type");
    values[0] = bp_int(&w, 100);
    keys[1] = bp_text(&w, "audioFormat");
    values[1] = bp_int(&w, format);
    keys[2] = bp_text(&w, "audioType");
    values[2] = bp_text(&w, role);
    keys[3] = bp_text(&w, "dataPort");
    values[3] = bp_int(&w, port);
    keys[4] = bp_text(&w, "streamConnectionID");
    values[4] = bp_int(&w, id);
    keys[5] = bp_text(&w, "sampleRate");
    values[5] = bp_int(&w, format == UINT64_C(0x10000000)   ? 16000
                           : format == UINT64_C(0x20000000) ? 24000
                                                            : 48000);
    int root = bp_object(&w, keys, values, 6);
    assert(bp_finish(&w, root, &n) && bp_open(&v, w.bytes, n));
    stream.type = 100;
    struct ap_setup_descriptor descriptor;
    ap_setup_describe(&v, v.root, wlan_setup_policy(), &descriptor);
    return wireless_audio_setup(r, &descriptor, &stream);
}
static void tick(struct receiver *r) {
    struct timespec wait = {0, 5000000};
    wireless_audio_tick(r);
    nanosleep(&wait, NULL);
}
static void reply_packet_at(int phone, unsigned port, const unsigned char key[32], unsigned index,
                            unsigned timestamp) {
    /* Literal independent Opus 20-ms silence packet; real decoder consumes it. */
    const unsigned char opus[] = {0xf8, 0xff, 0xfe};
    unsigned char wire[39] = {0x80, 0x64}, nonce[12] = {0};
    wire[3] = (unsigned char)index;
    wire[4] = (unsigned char)(timestamp >> 24);
    wire[5] = (unsigned char)(timestamp >> 16);
    wire[6] = (unsigned char)(timestamp >> 8);
    wire[7] = (unsigned char)timestamp;
    nonce[4] = (unsigned char)index;
    memcpy(wire + 31, nonce + 4, 8);
    assert(crypto_chacha20poly1305_seal(key, nonce, wire + 4, 8, opus, sizeof(opus), wire + 12));
    struct sockaddr_in dest = {0};
    dest.sin_family = AF_INET;
    dest.sin_addr.s_addr = inet_addr("127.0.0.1");
    dest.sin_port = htons((uint16_t)port);
    assert(sendto(phone, wire, sizeof(wire), 0, (struct sockaddr *)&dest, sizeof(dest)) ==
           sizeof(wire));
}
static void reply_packet(int phone, unsigned port, const unsigned char key[32], unsigned index) {
    reply_packet_at(phone, port, key, index, index * 480);
}
int main(int argc, char **argv) {
    assert(argc == 2 && !cp_log_start(STDERR_FILENO, "MIC_RX"));
    struct receiver *r = calloc(1, sizeof(*r));
    assert(r);
    r->control.fd = r->event.fd = r->audio_service.fd = -1;
    r->audio_helper = argv[1];
    r->bind_address.s_addr = r->peer_address.s_addr = inet_addr("127.0.0.1");
    for (unsigned i = 0; i < 32; ++i) {
        r->verify.shared[i] = (unsigned char)i;
    }
    receiver_fixture_profile(r);
    receiver_fixture_dsi(r)->clients[0].id = receiver_fixture_dsi(r)->configuration_client = 17;
    receiver_fixture_dsi(r)->clients[0].notifications = 1u << 12;
    cm_native_session_publish(&r->native, 1);
    struct dm_state state = {0};
    state.speech = AM_CONTROLLER;
    state.speech_mode = AM_SPEECH_RECOGNIZING;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    unsigned port;
    int phone = receiver_listen_on(r, &port, 1, 0);
    assert(phone >= 0);
    assert(input_setup(r, 40, port, 16, "speechRecognition") == 461);
    assert(input_setup(r, 40, port, UINT64_C(0x80000000), "speechRecognition") == 461);
    assert(input_setup(r, 40, port, UINT64_C(0x60000000), "speechRecognition") == 461);
    assert(input_setup(r, 40, port, UINT64_C(0x40000000), "default") == 461);
    assert(input_setup(r, 41, port, UINT64_C(0x20000000), "speechRecognition") ==
           RX_AUDIO_SETUP_PENDING);
    struct cp_audio_lane *a = &r->audio[RX_AUDIO_MAIN];
    assert(a->input && a->peer_data_port == port && !a->state.started);
    for (unsigned i = 0; !a->state.ready && i < 200; ++i) {
        tick(r);
    }
    assert(a->state.ready && !a->state.start_sent);
    unsigned char wire[1400];
    assert(recv(phone, wire, sizeof(wire), 0) < 0 && errno == EAGAIN);
    receiver_fixture_dsi(r)->microphone.published = 1;
    assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 2));
    for (unsigned i = 0; i < 4; ++i) {
        tick(r);
    }
    assert(!a->state.start_sent && !a->state.started);
    assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 4));
    for (unsigned i = 0; !a->state.started && i < 200; ++i) {
        tick(r);
    }
    assert(a->state.ready && a->state.started && a->state.active);
    int n = -1;
    for (unsigned i = 0; n < 0 && i < 100; ++i) {
        tick(r);
        n = (int)recv(phone, wire, sizeof(wire), 0);
    }
    assert(n > 36 && wire[0] == 0x80 && wire[1] == 100);
    for (unsigned i = 0; !a->state.stats.sent_packets && i < 100; ++i) {
        tick(r);
    }
    assert(a->state.stats.captured_samples && a->state.stats.sent_packets &&
           a->state.stats.sent_bytes);
    unsigned char read_key[32], write_key[32];
    assert(iap2_tunnel_derive_read_key(r->verify.shared, 41, crypto_hmac_sha512, NULL, read_key));
    assert(iap2_tunnel_derive_write_key(r->verify.shared, 41, crypto_hmac_sha512, NULL, write_key));
    reply_packet(phone, a->data_port, write_key, 0);
    reply_packet(phone, a->data_port, read_key, 0);
    reply_packet(phone, a->data_port, read_key, 0); /* authenticated replay */
    for (unsigned i = 0; a->state.stats.driver_bytes < 640 && i < 200; ++i) {
        tick(r);
    }
    assert(a->state.active && a->state.stats.driver_bytes == 640 &&
           a->state.stats.decoded_samples == 320);
    assert(a->state.stats.authenticated == 1 && a->state.stats.auth_failures == 1 &&
           a->state.stats.replays == 1);
    state.speech_mode = AM_SPEECH_SPEAKING;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    for (unsigned i = 0; i < 70; ++i) {
        tick(r);
    }
    assert(a->state.active && a->state.capture_paused);
    uint64_t packets = a->state.stats.sent_packets;
    reply_packet(phone, a->data_port, read_key, 1);
    for (unsigned i = 0; i < 70; ++i) {
        tick(r);
    }
    assert(a->state.stats.sent_packets == packets && a->state.stats.driver_bytes == 1280);
    assert(a->state.stats.decoded_samples == 640);
    state.speech_mode = AM_SPEECH_RECOGNIZING;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    for (unsigned i = 0; a->state.stats.sent_packets <= packets && i < 100; ++i) {
        tick(r);
    }
    assert(a->state.active && !a->state.capture_paused && a->state.stats.sent_packets > packets);
    wireless_audio_close(r, RX_AUDIO_MAIN, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
    for (unsigned i = 0; a->state.closing && i < 100; ++i) {
        tick(r);
    }
    assert(!a->state.active && !a->state.closing && !receiver_fixture_dsi(r)->microphone.granted);
    assert(input_setup(r, 41, port, UINT64_C(0x40000000), "speechRecognition") !=
           RX_AUDIO_SETUP_PENDING);
    for (unsigned siri_profile = 0; siri_profile < 2; ++siri_profile) {
        assert(input_setup(r, 42 + siri_profile, port,
                           (siri_profile ? UINT64_C(0x40000000) : UINT64_C(0x10000000)),
                           "speechRecognition") == RX_AUDIO_SETUP_PENDING);
        for (unsigned i = 0; !a->state.ready && i < 200; ++i) {
            tick(r);
        }
        receiver_fixture_dsi(r)->microphone.published = 1;
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 4));
        for (unsigned i = 0; !a->state.started && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.started);
        assert(iap2_tunnel_derive_read_key(r->verify.shared, 42 + siri_profile, crypto_hmac_sha512,
                                           NULL, read_key));
        reply_packet(phone, a->data_port, read_key, 0);
        for (unsigned i = 0; a->state.stats.driver_bytes < 640 && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.stats.driver_bytes == 640 && a->state.stats.decoded_samples == 320);
        wireless_audio_close(r, RX_AUDIO_MAIN, CP_AUDIO_CLOSE_OTHER, "session_cleanup");
        for (unsigned i = 0; a->state.closing && i < 100; ++i) {
            tick(r);
        }
    }
    /* Output-only calls/ringing: literal Opus16/24/48 identifiers, matched HMI
     * ACK, real decode, wrong-key/replay rejection and lane reuse. */
    state.audio = AM_CONTROLLER;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    for (unsigned profile = 0; profile < 6; ++profile) {
        const char *role = profile < 3 ? "alert" : "telephony";
        unsigned ack = profile < 3 ? 1 : 3;
        uint64_t format = opus_formats[profile % 3];
        uint64_t id = 50 + profile;
        assert(input_setup(r, id, 0, format, role) == RX_AUDIO_SETUP_PENDING);
        assert(!a->input && a->output_role && !a->state.started);
        for (unsigned i = 0; !a->state.ready && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.ready && !a->state.start_sent);
        struct dsicarplay_provider *dsi = receiver_fixture_dsi(r);
        if (profile < 3) {
            dsi->alert.published = 1;
        } else {
            dsi->telephony.published = 1;
        }
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 4));
        for (unsigned i = 0; i < 4; ++i) {
            tick(r);
        }
        assert(!a->state.start_sent);
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, ack));
        for (unsigned i = 0; !a->state.started && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.active && a->state.started);
        assert(
            iap2_tunnel_derive_read_key(r->verify.shared, id, crypto_hmac_sha512, NULL, read_key));
        assert(iap2_tunnel_derive_write_key(r->verify.shared, id, crypto_hmac_sha512, NULL,
                                            write_key));
        reply_packet_at(phone, a->data_port, write_key, 0, 0);
        reply_packet_at(phone, a->data_port, read_key, 0, 0);
        reply_packet_at(phone, a->data_port, read_key, 0, 0);
        reply_packet_at(phone, a->data_port, read_key, 1, opus_steps[profile % 3]);
        for (unsigned i = 0; a->state.stats.driver_bytes < 1280 && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.active && a->state.stats.driver_bytes == 1280 &&
               a->state.stats.decoded_samples == 640);
        assert(a->state.stats.authenticated == 2 && a->state.stats.auth_failures == 1 &&
               a->state.stats.replays == 1);
        assert(!a->state.stats.captured_samples && !a->state.stats.sent_packets);
        if (profile == 3) {
            /* Siri ownership changes must not cancel telephone output. */
            state.speech = AM_ACCESSORY;
            state.speech_mode = AM_SPEECH_NONE;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
            tick(r);
            assert(a->state.active);
        }
        if (profile == 5) {
            state.audio = AM_ACCESSORY;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
            tick(r);
            assert(!a->state.active);
        } else {
            wireless_audio_close(r, RX_AUDIO_MAIN, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
        }
        for (unsigned i = 0; a->state.closing && i < 100; ++i) {
            tick(r);
        }
        assert(!a->state.active && !a->state.closing &&
               !receiver_fixture_dsi(r)->microphone.granted);
    }
    assert(input_setup(r, 60, 0, UINT64_C(0x40000000), "default") == 461);
    assert(input_setup(r, 61, 0, UINT64_C(0x60000000), "alert") == 461);
    /* Bidirectional telephony uses its own typed grant, encrypted uplink and
     * phone output. Siri speaking/recognizing must never pause call capture. */
    state.audio = state.phone = AM_CONTROLLER;
    state.speech = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &state);
    assert(input_setup(r, 69, port, 16, "telephony") == 461);
    assert(input_setup(r, 69, port, UINT64_C(0x80000000), "telephony") == 461);
    for (unsigned profile = 0; profile < 3; ++profile) {
        state.phone = AM_CONTROLLER;
        dsicarplay_state(receiver_fixture_dsi(r), &state);
        uint64_t id = 70 + profile;
        uint64_t format = opus_formats[profile];
        unsigned char compressed[WAM_OPUS_MAX_BYTES];
        struct wac_stream uplink;
        struct wac_packet packet;
        while (recv(phone, wire, sizeof(wire), 0) >= 0) {
        }
        assert(errno == EAGAIN);
        assert(input_setup(r, id, port, format, "telephony") == RX_AUDIO_SETUP_PENDING);
        assert(a->input && a->output_role == WAI_OUTPUT_TELEPHONY);
        for (unsigned i = 0; !a->state.ready && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.ready && !a->state.start_sent);
        assert(recv(phone, wire, sizeof(wire), 0) < 0 && errno == EAGAIN);
        receiver_fixture_dsi(r)->telephony.published = 1;
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 4));
        for (unsigned i = 0; i < 4; ++i) {
            tick(r);
        }
        assert(!a->state.start_sent);
        assert(dsicarplay_audio_ack(receiver_fixture_dsi(r), 17, 3));
        for (unsigned i = 0; !a->state.started && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.active && a->state.started && !a->state.capture_paused);
        assert(iap2_tunnel_derive_write_key(r->verify.shared, id, crypto_hmac_sha512, NULL,
                                            write_key));
        assert(
            iap2_tunnel_derive_read_key(r->verify.shared, id, crypto_hmac_sha512, NULL, read_key));
        assert(wac_init_key(&uplink, write_key, format));
        uint32_t first_timestamp = 0;
        uint64_t first_nonce = 0;
        for (unsigned j = 0; j < 2; ++j) {
            n = -1;
            for (unsigned i = 0; n < 0 && i < 100; ++i) {
                tick(r);
                n = (int)recv(phone, wire, sizeof(wire), 0);
            }
            assert(n > 36);
            assert(wac_open(&uplink, wire, (size_t)n, compressed, sizeof(compressed), &packet) ==
                   WAC_OK);
            assert(packet.bytes && packet.payload_type == 100);
            if (!j) {
                first_timestamp = packet.timestamp;
                first_nonce = packet.nonce;
            } else {
                assert(packet.timestamp - first_timestamp == opus_steps[profile]);
                assert(packet.nonce == first_nonce + 1);
            }
        }
        wac_clear(&uplink);
        reply_packet_at(phone, a->data_port, write_key, 0, 0);
        reply_packet_at(phone, a->data_port, read_key, 0, 0);
        reply_packet_at(phone, a->data_port, read_key, 0, 0);
        for (unsigned i = 0; a->state.stats.driver_bytes < 640 && i < 200; ++i) {
            tick(r);
        }
        assert(a->state.active && a->state.stats.driver_bytes == 640 &&
               a->state.stats.decoded_samples == 320);
        assert(a->state.stats.authenticated == 1 && a->state.stats.auth_failures == 1 &&
               a->state.stats.replays == 1);
        assert(a->state.stats.captured_samples && a->state.stats.sent_packets &&
               a->state.stats.sent_bytes);
        uint64_t sent = a->state.stats.sent_packets;
        state.speech = AM_CONTROLLER;
        state.speech_mode = AM_SPEECH_RECOGNIZING;
        dsicarplay_state(receiver_fixture_dsi(r), &state);
        state.speech_mode = AM_SPEECH_SPEAKING;
        dsicarplay_state(receiver_fixture_dsi(r), &state);
        for (unsigned i = 0; a->state.stats.sent_packets <= sent && i < 150; ++i) {
            tick(r);
        }
        assert(a->state.active && !a->state.capture_paused && a->state.stats.sent_packets > sent);
        if (profile) {
            state.phone = AM_ACCESSORY;
            dsicarplay_state(receiver_fixture_dsi(r), &state);
            tick(r);
            assert(!a->state.active);
        } else {
            wireless_audio_close(r, RX_AUDIO_MAIN, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
        }
        for (unsigned i = 0; a->state.closing && i < 100; ++i) {
            tick(r);
        }
        assert(!a->state.active && !a->state.closing &&
               !receiver_fixture_dsi(r)->microphone.granted);
    }
    wireless_audio_service_stop(r);
    for (unsigned i = 0; r->audio_service.pid && i < 300; ++i) {
        tick(r);
    }
    assert(!r->audio_service.pid);
    receiver_fixture_platform_stop(r);
    close(phone);
    free(r);
    cp_log_stop();
    return 0;
}
