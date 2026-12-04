#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_audio_service/microphone.h"
#include "../src/common/crypto/crypto_primitives.h"
#include "../src/common/iap2/iap2_tunnel_key.h"
#include "../src/common/async_log.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <unistd.h>
struct snd_pcm {
    int fd;
    int channel;
    unsigned writes;
    snd_pcm_channel_params_t params;
};
static snd_pcm_channel_params_t requested;
static unsigned opens, reads, closes, read_size = 320;
static int params_failure, bad_setup, no_data, limited_reads;
static unsigned available_bytes, flushes, prepares, status_calls;
static int driver_state = SND_PCM_STATUS_RUNNING, read_failure, flush_failure, prepare_failure;
static unsigned zero_reads;
static int fragment_min = 6144, fragment_max = 6144, fragment_align = 1, buffer_max = 18432;
static int expected_fragment = 6144, expected_fragments = 3;
int snd_pcm_open_name(snd_pcm_t **out, char *name, int mode) {
    assert((!strcmp(name, "mic2_dio") && mode == (2 | 4096)) ||
           ((!strcmp(name, "ann4_dio_voice") || !strcmp(name, "ann3_dio_ann") ||
             !strcmp(name, "tel2_dio_phone")) &&
            mode == (1 | 4096)));
    ++opens;
    *out = calloc(1, sizeof(**out));
    assert(*out);
    (*out)->channel = mode == (2 | 4096) ? 1 : 0;
    (*out)->fd = open("/dev/null", O_RDONLY);
    return 0;
}
int snd_pcm_file_descriptor(snd_pcm_t *p, int channel) {
    assert(channel == p->channel);
    return p->fd;
}
int snd_pcm_nonblock_mode(snd_pcm_t *p, int mode) {
    (void)p;
    assert(mode == 1);
    return 0;
}
unsigned snd_pcm_plugin_set_disable(snd_pcm_t *p, unsigned mask) {
    (void)p;
    assert(mask == 2);
    return mask;
}
int snd_pcm_plugin_info(snd_pcm_t *p, snd_pcm_channel_info_t *info) {
    (void)p;
    assert(info->channel == p->channel);
    if (!p->channel) {
        info->min_fragment_size = 512;
        info->max_fragment_size = 2048;
        info->fragment_align = 2;
        info->max_buffer_size = 4096;
        return 0;
    }
    info->min_fragment_size = fragment_min;
    info->max_fragment_size = fragment_max;
    info->fragment_align = fragment_align;
    info->max_buffer_size = buffer_max;
    return 0;
}
int snd_pcm_plugin_params(snd_pcm_t *p, snd_pcm_channel_params_t *params) {
    p->params = *params;
    if (!p->channel) {
        assert(params->format.rate == 16000 && params->format.voices == 1);
        return 0;
    }
    assert(params->channel == 1 && params->format.rate == 48000 && params->format.voices == 1);
    assert(params->format.format == 4 && params->buf.block.frag_size == expected_fragment &&
           params->buf.block.frags_max == expected_fragments);
    requested = *params;
    return params_failure ? -ENOENT : 0;
}
int snd_pcm_plugin_setup(snd_pcm_t *p, snd_pcm_channel_setup_t *setup) {
    (void)p;
    assert(setup->channel == p->channel);
    if (!p->channel) {
        setup->mode = p->params.mode;
        setup->format = p->params.format;
        setup->buf.block.frag_size = p->params.buf.block.frag_size;
        setup->buf.block.frags = p->params.buf.block.frags_max;
        return 0;
    }
    setup->mode = requested.mode;
    setup->format = requested.format;
    setup->buf.block.frag_size = requested.buf.block.frag_size;
    setup->buf.block.frags = requested.buf.block.frags_max;
    if (bad_setup) {
        setup->format.voices = 2;
    }
    return 0;
}
int snd_pcm_plugin_prepare(snd_pcm_t *p, int channel) {
    (void)p;
    assert(channel == p->channel);
    ++prepares;
    driver_state = SND_PCM_STATUS_RUNNING;
    return prepare_failure ? -EIO : 0;
}
int snd_pcm_plugin_playback_drain(snd_pcm_t *p) {
    assert(p->channel == SND_PCM_CHANNEL_PLAYBACK);
    return 0;
}
int snd_pcm_plugin_flush(snd_pcm_t *p, int channel) {
    (void)p;
    assert(channel == p->channel);
    ++flushes;
    if (limited_reads) {
        available_bytes = 0;
    }
    return flush_failure ? -EIO : 0;
}
int snd_pcm_close(snd_pcm_t *p) {
    ++closes;
    close(p->fd);
    free(p);
    return 0;
}
int snd_pcm_plugin_read(snd_pcm_t *p, void *bytes, int capacity) {
    (void)p;
    ++reads;
    if (zero_reads) {
        --zero_reads;
        return 0;
    }
    if (read_failure) {
        return read_failure;
    }
    if (no_data || (limited_reads && !available_bytes)) {
        return -EAGAIN;
    }
#ifdef WAM_DRIVER_ONLY
    unsigned n = (unsigned)capacity;
    (void)read_size;
#else
    unsigned n = (unsigned)capacity < read_size ? (unsigned)capacity : read_size;
#endif
    if (limited_reads) {
        if (n > available_bytes) {
            n = available_bytes;
        }
        available_bytes -= n;
    }
    memset(bytes, 0, n); /* Synthetic silence, never real microphone data. */
    return (int)n;
}
int snd_pcm_plugin_status(snd_pcm_t *p, snd_pcm_channel_status_t *s) {
    assert(s->channel == p->channel);
    if (p->channel) {
        ++status_calls;
        s->status = driver_state;
        s->count = (int)available_bytes;
        return 0;
    }
    return -ENOTSUP;
}
#ifdef WAM_DRIVER_ONLY
ssize_t snd_pcm_plugin_write(snd_pcm_t *p, const void *bytes, size_t n) {
    (void)bytes;
    assert(!p->channel);
    if (++p->writes % 3 == 1) {
        errno = EAGAIN;
        return -1;
    }
    return n > 128 ? 128 : (ssize_t)n;
}
#endif
#ifndef WAM_DRIVER_ONLY
static int receive_packet(int fd, unsigned char *wire, size_t capacity) {
    fd_set ready;
    struct timeval timeout = {1, 0};
    FD_ZERO(&ready);
    FD_SET(fd, &ready);
    assert(select(fd + 1, &ready, NULL, NULL, &timeout) == 1);
    return (int)recv(fd, wire, capacity, 0);
}
static void key_vector(void) {
    const unsigned char expected[] = {0x41, 0x15, 0xf0, 0xc9, 0xb0, 0x13, 0xc6, 0xfe,
                                      0x1f, 0x91, 0xc5, 0xbd, 0x67, 0x10, 0x7d, 0x6a,
                                      0x3e, 0x50, 0xff, 0xb3, 0xdf, 0x7d, 0xb6, 0x49,
                                      0xe1, 0xef, 0xc,  0xb6, 0x62, 0xe0, 0xc2, 0x59};
    unsigned char shared[32], output[32], read[32];
    for (unsigned i = 0; i < sizeof(shared); ++i) {
        shared[i] = (unsigned char)i;
    }
    assert(iap2_tunnel_derive_write_key(shared, UINT64_C(18446744073709551615), crypto_hmac_sha512,
                                        NULL, output));
    assert(!memcmp(output, expected, sizeof(output)));
    assert(iap2_tunnel_derive_read_key(shared, UINT64_MAX, crypto_hmac_sha512, NULL, read));
    assert(memcmp(output, read, sizeof(output)));
}
static void packet_vector(void) {
    const unsigned char expected[] = {0x80, 0x64, 0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,
                                      0x0,  0x0,  0x4b, 0x8b, 0xd5, 0x15, 0xea, 0x51, 0xd0, 0x5a,
                                      0xa9, 0x4,  0x96, 0x87, 0x9d, 0x78, 0x10, 0x87, 0x2a, 0x63,
                                      0xf1, 0x89, 0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0};
    unsigned char key[32], wire[100];
    const unsigned char body[] = {0x28, 1, 2, 3};
    struct wam_packetizer p;
    for (unsigned i = 0; i < sizeof(key); ++i) {
        key[i] = (unsigned char)(i + 1);
    }
    wam_init(&p, key, UINT64_C(0x40000000));
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)) == sizeof(expected));
    assert(!memcmp(wire, expected, sizeof(expected)));
    assert(p.nonce == 1 && p.timestamp == 960 && p.sequence == 1);
    p.sequence = 65535;
    p.timestamp = UINT32_MAX - 959u;
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)));
    assert(p.sequence == 0 && p.timestamp == 0 && p.nonce == 2);
    p.nonce = UINT64_MAX;
    assert(!wam_seal(&p, body, sizeof(body), wire, sizeof(wire)));
    wam_clear(&p);
    assert(!p.active && !p.nonce);
    wam_init(&p, key, UINT64_C(0x20000000));
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)) == sizeof(expected));
    assert(!memcmp(wire, expected, sizeof(expected)));
    assert(p.timestamp == 480 && p.rtp_samples == 480);
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)));
    assert(wire[4] == 0 && wire[5] == 0 && wire[6] == 1 && wire[7] == 0xe0);
    /* Independent Python cryptography literal: seq1, timestamp480, nonce1. */
    const unsigned char second24[] = {0x80, 0x64, 0x00, 0x01, 0x00, 0x00, 0x01, 0xe0, 0x00, 0x00,
                                      0x00, 0x00, 0x48, 0xd4, 0x42, 0x66, 0x62, 0x43, 0x75, 0x71,
                                      0xb9, 0xce, 0x4d, 0xa0, 0x1c, 0xbc, 0xa3, 0x4c, 0xf0, 0x7c,
                                      0x78, 0xd7, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(!memcmp(wire, second24, sizeof(second24)));
    assert(p.timestamp == 960 && p.nonce == 2);
    p.timestamp = UINT32_MAX - 479u;
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)) && p.timestamp == 0);
    wam_init(&p, key, UINT64_C(0x10000000));
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)) == sizeof(expected));
    assert(!memcmp(wire, expected, sizeof(expected)) && p.timestamp == 320);
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)));
    /* Independent Python cryptography literal: seq1, timestamp320, nonce1. */
    const unsigned char second16[] = {0x80, 0x64, 0x00, 0x01, 0x00, 0x00, 0x01, 0x40, 0x00, 0x00,
                                      0x00, 0x00, 0x48, 0xd4, 0x42, 0x66, 0x20, 0xb0, 0xb1, 0x17,
                                      0x52, 0x5b, 0xc6, 0x82, 0xc3, 0x75, 0x8a, 0x30, 0x12, 0x82,
                                      0x6b, 0xa9, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(!memcmp(wire, second16, sizeof(second16)) && p.timestamp == 640);
    p.timestamp = UINT32_MAX - 319u;
    assert(wam_seal(&p, body, sizeof(body), wire, sizeof(wire)) && p.timestamp == 0);
    wam_init(&p, key, UINT64_C(0x80000000));
    assert(!p.active && !wam_seal(&p, body, sizeof(body), wire, sizeof(wire)));
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "MIC_TEST"));
    key_vector();
    packet_vector();
    int peer = socket(AF_INET, SOCK_DGRAM, 0);
    assert(peer >= 0 && !fcntl(peer, F_SETFL, O_NONBLOCK));
    struct sockaddr_in addr = {0};
    socklen_t length = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    assert(!bind(peer, (struct sockaddr *)&addr, sizeof(addr)));
    assert(!getsockname(peer, (struct sockaddr *)&addr, &length));
    struct wai_configuration c = {0};
    c.input = 1;
    c.format = UINT64_C(0x40000000);
    c.peer_address = c.bind_address = addr.sin_addr.s_addr;
    c.peer_data_port = ntohs(addr.sin_port); /* Local data port intentionally ephemeral. */
    struct microphone m;
    assert(microphone_open(&m, &c));
    assert(!opens && !reads); /* CONFIGURE cannot acquire capture before HMI ACK. */
    assert(microphone_start(&m, 100));
    microphone_snapshot(&m, 100, "periodic");
    assert(!status_calls && !m.status_sampled && m.capture_state == -1);
    unsigned char wire[1400], plain[1275];
    assert(recv(peer, wire, sizeof(wire), 0) < 0 && errno == EAGAIN);
    for (unsigned i = 0; i < 6; ++i) {
        assert(microphone_tick(&m, 100 + i));
    }
    fd_set ready;
    struct timeval timeout = {1, 0};
    FD_ZERO(&ready);
    FD_SET(peer, &ready);
    assert(select(peer + 1, &ready, NULL, NULL, &timeout) == 1);
    int n = (int)recv(peer, wire, sizeof(wire), 0);
    assert(n > 36 && wire[0] == 0x80 && wire[1] == 100);
    unsigned char nonce[12] = {0};
    memcpy(nonce + 4, wire + n - 8, 8);
    assert(crypto_chacha20poly1305_open(c.key, nonce, wire + 4, 8, wire + 12, n - 20, plain));
    int error;
    OpusDecoder *decoder = opus_decoder_create(48000, 1, &error);
    assert(decoder && error == 0);
    opus_int16 samples[960];
    assert(opus_decode(decoder, plain, n - 36, samples, 960, 0) == 960);
    opus_decoder_destroy(decoder);
    unsigned before = reads;
    assert(microphone_tick(&m, 110) && reads == before); /* Pacing, no bursts. */
    assert(m.packets == 1 && m.samples == 960);
    microphone_close(&m);
    assert(closes == 1 && !m.active && m.fd == -1);
    // Continuous 48 kHz capture with short reads at the actual service cadence.
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    limited_reads = 1;
    available_bytes = 0;
    for (unsigned now = 5; now <= 1000; now += 5) {
        available_bytes += 480; // 5 ms * 48 samples/ms * 2 bytes/sample
        assert(microphone_tick(&m, now));
    }
    assert(m.packets == 50 && m.samples == 48000 && available_bytes == 0);
    assert(microphone_tick(&m, 1250) && !m.error && m.recoveries == 1);
    assert(m.recovering && m.skipped_frames == 13 && m.packets == 50);
    available_bytes = WAM_FRAME_BYTES;
    assert(microphone_tick(&m, m.next_packet));
    assert(!m.recovering && m.packets == 51 && m.packetizer.sequence == 51);
    assert(m.packetizer.timestamp == 64u * 960u); // 51 emitted + 13 deliberately skipped frames
    microphone_close(&m);
    limited_reads = 0;
    /* A partial frame and stale device bytes are revoked together. Zero and
     * EAGAIN take one bounded read per tick and do not spin or reset the lane. */
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    limited_reads = 1;
    available_bytes = 320;
    assert(microphone_tick(&m, 0) && m.filled == 320 && !m.packets);
    assert(microphone_tick(&m, 300) && m.recoveries == 1 && !m.filled);
    assert(m.discarded_partial_bytes == 320 && m.packetizer.sequence == 0 &&
           m.packetizer.nonce == 0);
    before = reads;
    zero_reads = 1;
    assert(microphone_tick(&m, m.next_packet) && reads == before + 1);
    assert(microphone_tick(&m, m.next_packet) && reads == before + 2);
    assert(m.recoveries == 1 && m.recovering);
    available_bytes = WAM_FRAME_BYTES;
    assert(microphone_tick(&m, m.next_packet) && m.packets == 1 && !m.recovering);
    microphone_close(&m);
    limited_reads = 0;
    read_size = WAM_FRAME_BYTES;
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    assert(microphone_tick(&m, 0) && m.packets == 1);
    assert(microphone_tick(&m, 140) && m.packets == 5); // at most four catch-up packets per tick
    assert(m.next_packet == 100);                       // absolute timeline, not now + 20
    assert(microphone_tick(&m, 145) && m.packets == 8 && m.next_packet == 160);
    microphone_close(&m);
    for (unsigned failure = 0; failure < 2; ++failure) {
        params_failure = !failure;
        bad_setup = failure;
        assert(microphone_open(&m, &c));
        assert(!microphone_start(&m, 100));
        microphone_close(&m);
    }
    params_failure = bad_setup = 0;
    assert(microphone_open(&m, &c) && microphone_start(&m, 100));
    no_data = 1;
    assert(microphone_tick(&m, 101));
    assert(microphone_tick(&m, 2100) && m.recovering);
    assert(!microphone_tick(&m, m.recovery_deadline) && m.error == ETIMEDOUT);
    microphone_close(&m);
    assert(opens == closes);
    c.format = UINT64_C(0x20000000);
    no_data = 0;
    while (recv(peer, wire, sizeof(wire), 0) >= 0) {
    }
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    opus_int32 bitrate;
    assert(opus_encoder_ctl(m.encoder, OPUS_GET_BITRATE(&bitrate)) == OPUS_OK && bitrate == 64000);
    assert(microphone_tick(&m, 0) && microphone_tick(&m, 20));
    assert(m.samples == 1920 && m.packetizer.timestamp == 960 && m.packets == 2);
    n = (int)recv(peer, wire, sizeof(wire), 0);
    assert(n > 36);
    memset(nonce, 0, sizeof(nonce));
    memcpy(nonce + 4, wire + n - 8, 8);
    assert(crypto_chacha20poly1305_open(c.key, nonce, wire + 4, 8, wire + 12, n - 20, plain));
    decoder = opus_decoder_create(48000, 1, &error);
    assert(decoder && opus_decode(decoder, plain, n - 36, samples, 960, 0) == 960);
    opus_decoder_destroy(decoder);
    microphone_pause(&m);
    assert(!m.pcm && !m.active && m.packetizer.nonce == 2 && m.packetizer.timestamp == 960);
    assert(microphone_start(&m, 1000) && microphone_tick(&m, 1000));
    assert(m.packetizer.nonce == 3 && m.packetizer.timestamp == 1440 && m.packets == 3);
    microphone_close(&m);
    assert(opens == closes);
    c.format = UINT64_C(0x10000000);
    while (recv(peer, wire, sizeof(wire), 0) >= 0) {
    }
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    assert(opus_encoder_ctl(m.encoder, OPUS_GET_BITRATE(&bitrate)) == OPUS_OK && bitrate == 32000);
    opus_int32 bandwidth;
    assert(opus_encoder_ctl(m.encoder, OPUS_GET_MAX_BANDWIDTH(&bandwidth)) == OPUS_OK &&
           bandwidth == OPUS_BANDWIDTH_WIDEBAND);
    assert(microphone_tick(&m, 0) && microphone_tick(&m, 20));
    assert(m.samples == 1920 && m.packetizer.timestamp == 640 && m.packets == 2);
    n = (int)recv(peer, wire, sizeof(wire), 0);
    assert(n > 36);
    memset(nonce, 0, sizeof(nonce));
    memcpy(nonce + 4, wire + n - 8, 8);
    assert(crypto_chacha20poly1305_open(c.key, nonce, wire + 4, 8, wire + 12, n - 20, plain));
    decoder = opus_decoder_create(16000, 1, &error);
    assert(decoder && opus_decode(decoder, plain, n - 36, samples, 320, 0) == 320);
    opus_decoder_destroy(decoder);
    microphone_close(&m);
    assert(opens == closes);
    /* Independent header vectors after a capture reset: one emitted frame,
     * fourteen skipped sampling intervals, then seq1/nonce1 at timestamp15*step.
     * Recovery never consumes an AEAD nonce for discarded capture. */
    const uint64_t formats[] = {UINT64_C(0x10000000), UINT64_C(0x20000000), UINT64_C(0x40000000)};
    const unsigned char recovered_headers[][8] = {{0x80, 0x64, 0, 1, 0, 0, 0x12, 0xc0},
                                                  {0x80, 0x64, 0, 1, 0, 0, 0x1c, 0x20},
                                                  {0x80, 0x64, 0, 1, 0, 0, 0x38, 0x40}};
    for (unsigned profile = 0; profile < 3; ++profile) {
        while (recv(peer, wire, sizeof(wire), 0) >= 0) {
        }
        c.format = formats[profile];
        assert(microphone_open(&m, &c) && microphone_start(&m, 0));
        assert(microphone_tick(&m, 0) && m.packets == 1);
        assert(receive_packet(peer, wire, sizeof(wire)) > 36);
        assert(microphone_tick(&m, 300) && m.recoveries == 1);
        assert(microphone_tick(&m, m.next_packet) && m.packets == 2);
        n = receive_packet(peer, wire, sizeof(wire));
        assert(n > 36 && !memcmp(wire, recovered_headers[profile], 8));
        const unsigned char emitted_nonce[] = {1, 0, 0, 0, 0, 0, 0, 0};
        assert(!memcmp(wire + n - 8, emitted_nonce, sizeof(emitted_nonce)));
        memset(nonce, 0, sizeof(nonce));
        nonce[4] = 1;
        assert(crypto_chacha20poly1305_open(c.key, nonce, wire + 4, 8, wire + 12, n - 20, plain));
        assert(opus_packet_get_nb_samples(plain, n - 36, 48000) == 960);
        microphone_close(&m);
    }
    /* Driver fragments need not equal the 1920-byte codec frame. */
    fragment_min = 256;
    fragment_max = 1024;
    fragment_align = 256;
    buffer_max = 0;
    expected_fragment = 1024;
    expected_fragments = WAM_CAPTURE_FRAGMENTS;
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    read_size = 256;
    assert(microphone_tick(&m, 0) && m.samples == 960 && m.packets == 1);
    microphone_close(&m);
    fragment_align = 255;
    expected_fragment = 1020;
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    microphone_close(&m);
    /* A large device buffer must not override the 200-ms policy cap. */
    fragment_min = fragment_max = expected_fragment = 6144;
    fragment_align = 1;
    buffer_max = 100000;
    expected_fragments = 3;
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    microphone_close(&m);
    fragment_min = 1023;
    fragment_max = 1024;
    fragment_align = 255;
    assert(microphone_open(&m, &c) && !microphone_start(&m, 0) && m.error == EINVAL);
    microphone_close(&m);
    assert(opens == closes);
    fragment_min = fragment_max = expected_fragment = 6144;
    fragment_align = 1;
    for (unsigned cycle = 0; cycle < 4; ++cycle) {
        assert(microphone_open(&m, &c) && microphone_start(&m, 0));
        driver_state = SND_PCM_STATUS_OVERRUN;
        read_failure = -EIO;
        flush_failure = cycle == 1;
        prepare_failure = cycle == 2;
        if (cycle == 0) {
            unsigned before_status = status_calls;
            assert(microphone_tick(&m, 0) && m.recoveries == 1 && m.recovering);
            assert(status_calls == before_status + 1 && m.status_sampled &&
                   m.capture_state == SND_PCM_STATUS_OVERRUN);
            microphone_snapshot(&m, 20, "periodic");
            assert(status_calls == before_status + 1 && m.last_status_ms == 0);
            read_failure = 0;
            assert(microphone_tick(&m, 20) && m.packets == 1 && !m.recovering);
            microphone_pause(&m);
            assert(microphone_start(&m, 40));
            microphone_snapshot(&m, 40, "periodic");
            assert(status_calls == before_status + 1 && !m.status_sampled && m.capture_state == -1);
        } else if (cycle < 3) {
            assert(!microphone_tick(&m, 0) && m.error == EIO);
        } else {
            for (unsigned i = 0; i < MICROPHONE_RECOVERIES_MAX; ++i) {
                driver_state = SND_PCM_STATUS_OVERRUN;
                assert(microphone_tick(&m, i) && m.recovering);
            }
            driver_state = SND_PCM_STATUS_OVERRUN;
            assert(!microphone_tick(&m, 10) && m.error == EIO);
        }
        flush_failure = prepare_failure = read_failure = 0;
        microphone_close(&m);
    }
    assert(microphone_open(&m, &c) && microphone_start(&m, 0));
    driver_state = SND_PCM_STATUS_RUNNING;
    read_failure = -EPIPE;
    assert(!microphone_tick(&m, 0) && m.error == EPIPE);
    read_failure = 0;
    microphone_close(&m);
    assert(opens == closes && flushes && prepares);
    close(peer);
    cp_log_stop();
    return 0;
}

#endif
