/* Real Opus and production queues, virtual time, no private audio/HU access. */
#define PCM_MODEL_TEST
#define PCM_MODEL_PHONE
#include "wireless_audio_clocked_driver.c"
#include "../src/carplay_audio_service/speech_playout.h"
#include "../src/carplay_audio_service/microphone.h"
#include "../src/carplay_audio_service/audio_session.h"
#include <arpa/inet.h>
#include "../third_party/monocypher/monocypher.h"
#include "../src/common/crypto/crypto_primitives.h"
#define TEST_FRAME_SAMPLES 320u
#define TEST_RTP_SAMPLES 960u
#define TEST_MS_NS UINT64_C(1000000)
#define TEST_FRAME_NS (20u * TEST_MS_NS)
static unsigned char encoded[WAC_OPUS_MAX_UNIT_BYTES];
static unsigned encoded_size;
static void call(unsigned scenario) {
    struct speech_state *s = calloc(1, sizeof(*s));
    struct was_session *session = calloc(1, sizeof(*session));
    struct sockaddr_in local = {0};
    socklen_t addr_bytes = sizeof(local);
    int receiver = socket(AF_INET, SOCK_DGRAM, 0), sender = socket(AF_INET, SOCK_DGRAM, 0), error;
    const unsigned char key[32] = {0};
    struct wac_packet packet = {0};
    assert(s && session && receiver >= 0 && sender >= 0);
    s->clock_rate = 48000;
    s->playout.rate = WAC_VOICE_RATE;
    s->decoder = opus_decoder_create(WAC_VOICE_RATE, WAC_VOICE_CHANNELS, &error);
    assert(s->decoder);
    assert(pcm_output_open(&s->playout.output, PCM_OUTPUT_PHONE, 0x10, 0));
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct sockaddr_in outgoing = local;
    assert(!bind(sender, (struct sockaddr *)&outgoing, addr_bytes));
    assert(!getsockname(sender, (struct sockaddr *)&outgoing, &addr_bytes));
    assert(fcntl(sender, F_SETFL, O_NONBLOCK) >= 0);
    struct microphone mic;
    struct wai_configuration config = {0};
    config.format = WAC_FORMAT_OPUS_48000_MONO;
    config.input = 1;
    config.output_role = WAI_OUTPUT_TELEPHONY;
    config.bind_address = config.peer_address = local.sin_addr.s_addr;
    config.peer_data_port = ntohs(outgoing.sin_port);
    assert(microphone_open(&mic, &config));
    assert(microphone_start(&mic, test_now / TEST_MS_NS));
    struct wac_stream capture_codec;
    assert(wac_init_key(&capture_codec, key, config.format));
    uint64_t capture_packets = 0;
    assert(!bind(receiver, (struct sockaddr *)&local, addr_bytes));
    assert(!getsockname(receiver, (struct sockaddr *)&local, &addr_bytes));
    assert(was_init_key(session, receiver, local.sin_addr, key, WAC_FORMAT_OPUS_48000_MONO,
                        speech_sink, s, test_now / TEST_MS_NS));
    session->packet_samples = speech_packet_samples;
    session->reset_sink = speech_reset;
    uint64_t next = test_now, nonce = 0;
    /* Exercise encrypted UDP, RTP wrap and real Opus in both directions. */
    packet.timestamp = UINT32_MAX - 10u * TEST_RTP_SAMPLES;
    unsigned char held[WAC_MAX_DATAGRAM];
    size_t held_size = 0;
    unsigned char burst[4][WAC_MAX_DATAGRAM];
    size_t burst_size[4];
    for (unsigned ms = 0; ms < 660000; ++ms) {
        s->playout.now = test_now / TEST_MS_NS;
        if (test_now >= next) {
            unsigned char wire[WAC_MAX_DATAGRAM];
            /* Literal RTP + AEAD contract, independent of production encoder. */
            wire[0] = 0x80;
            wire[1] = 0x64;
            wire[2] = (unsigned char)(nonce >> 8);
            wire[3] = (unsigned char)nonce;
            for (unsigned j = 0; j < 4; ++j) {
                wire[4 + j] = (unsigned char)(packet.timestamp >> (24u - j * 8u));
            }
            memset(wire + 8, 0, 4);
            wire[11] = 7;
            unsigned char iv[12] = {0};
            for (unsigned j = 0; j < 8; ++j) {
                iv[4 + j] = (unsigned char)(nonce >> (8u * j));
            }
            crypto_aead_ctx aead;
            crypto_aead_init_ietf(&aead, key, iv);
            crypto_aead_write(&aead, wire + WAC_RTP_HEADER_BYTES,
                              wire + WAC_RTP_HEADER_BYTES + encoded_size, wire + 4, 8, encoded,
                              encoded_size);
            size_t n = WAC_RTP_HEADER_BYTES + encoded_size + CRYPTO_CHACHA20POLY1305_TAG_BYTES;
            memcpy(wire + n, iv + 4, WAC_WIRE_NONCE_BYTES);
            n += WAC_WIRE_NONCE_BYTES;
            if (scenario == 0) {
                unsigned index = (unsigned)(nonce % 4u);
                memcpy(burst[index], wire, n);
                burst_size[index] = n;
                if (index == 3u) {
                    for (unsigned j = 0; j < 4u; ++j) {
                        assert(sendto(sender, burst[j], burst_size[j], 0, (struct sockaddr *)&local,
                                      addr_bytes) == (ssize_t)burst_size[j]);
                    }
                }
            } else if (scenario == 2 && nonce == 1000) {
                memcpy(held, wire, n);
                held_size = n;
            } else if (!(scenario == 2 && nonce >= 1500 && nonce < 1502) &&
                       !(scenario == 4 && nonce >= 1500 && nonce < 1525)) {
                assert(sendto(sender, wire, n, 0, (struct sockaddr *)&local, addr_bytes) ==
                       (ssize_t)n);
                if (held_size) {
                    assert(sendto(sender, held, held_size, 0, (struct sockaddr *)&local,
                                  addr_bytes) == (ssize_t)held_size);
                    held_size = 0;
                }
            }
            ++nonce;
            packet.timestamp += TEST_RTP_SAMPLES;
            /* Both clock drift signs, 100 ppm. */
            next +=
                scenario == 3 ? TEST_FRAME_NS - 2000u : TEST_FRAME_NS + (scenario == 0 ? 0 : 2000u);
        }
        /* A short stall and one long enough to fill the compressed queue. */
        unsigned resume_ms = scenario == 1 ? 60240 : 60500;
        if ((scenario != 1 && scenario != 5) || ms < 60000 || ms >= resume_ms) {
            assert(was_tick(session, s->playout.now));
            if (scenario == 5 && ms == resume_ms) {
                assert(session->rebuffers == 1 && session->full_drops);
                assert(session->delivered && !session->queued);
                assert(session->expected == packet.timestamp);
                assert(s->playout.count >= 6);
            }
            assert(pcm_playout_tick(&s->playout, s->playout.now, scenario + 1u));
        }
        assert(microphone_tick(&mic, s->playout.now));
        for (;;) {
            unsigned char wire[WAC_MAX_DATAGRAM], plain[WAC_MAX_DATAGRAM];
            ssize_t n = recv(sender, wire, sizeof(wire), 0);
            if (n < 0) {
                assert(errno == EAGAIN || errno == EWOULDBLOCK);
                break;
            }
            struct wac_packet captured;
            assert(wac_open(&capture_codec, wire, (size_t)n, plain, sizeof(plain), &captured) ==
                   WAC_OK);
            assert(opus_packet_get_nb_samples(plain, captured.bytes, 48000) == TEST_RTP_SAMPLES);
            ++capture_packets;
        }
        assert(s->playout.count <= WAI_PCM_SLOTS && session->queued <= session->capacity);
        test_now += TEST_MS_NS;
    }
    assert(capture_packets > 32000 && capture_packets == mic.packets && !mic.drops);
    microphone_close(&mic);
    wac_clear(&capture_codec);
    if (scenario == 0 || scenario == 3) {
        OpusDecoder *reference = opus_decoder_create(WAC_VOICE_RATE, WAC_VOICE_CHANNELS, &error);
        uint64_t hash = 0, remaining = s->playout.output.pcm->accepted;
        while (remaining) {
            opus_int16 pcm[TEST_FRAME_SAMPLES];
            assert(opus_decode(reference, encoded, encoded_size, pcm, TEST_FRAME_SAMPLES, 0) ==
                   TEST_FRAME_SAMPLES);
            for (unsigned i = 0; i < TEST_FRAME_SAMPLES && remaining; ++i) {
                hash = (hash * UINT64_C(16777619)) ^ (unsigned char)pcm[i];
                hash = (hash * UINT64_C(16777619)) ^ (unsigned char)((uint16_t)pcm[i] >> 8);
                remaining -= WAC_PCM_SAMPLE_BYTES;
            }
        }
        assert(hash == s->playout.output.pcm->accepted_hash);
        opus_decoder_destroy(reference);
    }
    assert(!session->auth_failures && !session->replays);
    assert((session->full_drops != 0) == (scenario == 5));
    assert(s->samples > (uint64_t)600 * WAC_VOICE_RATE);
    if (scenario == 3) {
        assert(s->playout.output.write_partial && s->playout.output.write_zero);
    }
    if (scenario == 1 || scenario == 5) {
        assert(session->rebuffers == 1 && session->rebuffer_drops);
        assert(s->playout.output.underrun_recoveries <= 1);
        assert(session->queued < 3 && s->playout.count < 10);
    } else if (scenario == 4) {
        assert(s->discontinuities == 1 && !session->queue_drops);
        assert(s->playout.output.underrun_recoveries <= 1 && s->playout.output.pcm->underruns <= 1);
    } else {
        assert(!session->rebuffers && !session->queue_drops);
        assert(!s->playout.output.underrun_recoveries && !s->playout.output.pcm->underruns);
    }
    if (scenario == 2) {
        assert(s->concealed_samples == TEST_FRAME_SAMPLES * 2u);
    } else {
        assert(!s->concealed_samples);
    }
    was_close(session);
    close(sender);
    pcm_output_close(&s->playout.output);
    opus_decoder_destroy(s->decoder);
    free(session);
    free(s);
}
static void ownership(void) {
    struct speech_state *s = calloc(1, sizeof(*s));
    struct wac_packet packet = {0};
    int error;
    assert(s);
    s->clock_rate = 48000;
    s->playout.rate = WAC_VOICE_RATE;
    s->decoder = opus_decoder_create(WAC_VOICE_RATE, WAC_VOICE_CHANNELS, &error);
    assert(s->decoder && pcm_output_open(&s->playout.output, PCM_OUTPUT_PHONE, 0x10, 0));
    packet.samples = TEST_RTP_SAMPLES;
    for (unsigned i = 0; i < WAI_PCM_SLOTS; ++i) {
        assert(speech_sink(s, encoded, encoded_size, &packet) == 1);
        packet.timestamp += TEST_RTP_SAMPLES;
        ++packet.nonce;
    }
    uint64_t decoded = s->samples;
    for (unsigned i = 0; i < 20; ++i) {
        assert(speech_sink(s, encoded, encoded_size, &packet) == 0);
        assert(s->samples == decoded);
    }
    for (unsigned ms = 0; s->playout.count == WAI_PCM_SLOTS && ms < 200; ++ms) {
        s->playout.now = test_now / TEST_MS_NS;
        assert(pcm_playout_tick(&s->playout, s->playout.now, 1));
        test_now += TEST_MS_NS;
    }
    assert(s->playout.count < WAI_PCM_SLOTS);
    assert(speech_sink(s, encoded, encoded_size, &packet) == 1);
    assert(s->samples == decoded + TEST_FRAME_SAMPLES);
    /* Reset also revokes the driver-owned suffix; a new owner starts clean. */
    assert(speech_reset(s));
    assert(!s->playout.count && !s->playout.output.pending && !s->anchored);
    pcm_output_close(&s->playout.output);
    opus_decoder_destroy(s->decoder);
    free(s);
}
int main(void) {
    int error;
    opus_int16 pcm[TEST_FRAME_SAMPLES];
    for (unsigned i = 0; i < TEST_FRAME_SAMPLES; ++i) {
        pcm[i] = (opus_int16)((int)(i % 40u) * 1000 - 20000);
    }
    OpusEncoder *encoder =
        opus_encoder_create(WAC_VOICE_RATE, WAC_VOICE_CHANNELS, OPUS_APPLICATION_VOIP, &error);
    assert(encoder && !cp_log_start(STDERR_FILENO, "SPEECH_TEST"));
    encoded_size =
        (unsigned)opus_encode(encoder, pcm, TEST_FRAME_SAMPLES, encoded, sizeof(encoded));
    assert(encoded_size && encoded_size <= sizeof(encoded));
    opus_encoder_destroy(encoder);
    ownership();
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        call(scenario);
    }
    cp_log_puts("Speech: 11-minute calls, RTP wrap, +/-100ppm, 240/500ms stalls, "
                "bursts/reorder/short+long loss PASS");
    cp_log_stop();
    return 0;
}
