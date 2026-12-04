#include "../src/carplay_audio_service/audio_session.h"
#include "../src/common/crypto/crypto_primitives.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <unistd.h>
static unsigned busy, calls;
static uint32_t timestamps[32];
static int sink(void *unused, const unsigned char *unit, size_t bytes, const struct wac_packet *p) {
    (void)unused;
    (void)unit;
    assert(bytes > 0 && bytes <= 2048 && p->samples == 0);
    if (busy) {
        return 0;
    }
    timestamps[calls++] = p->timestamp;
    return 1;
}
static int bound(struct sockaddr_in *address) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    socklen_t length = sizeof(*address);
    memset(address, 0, sizeof(*address));
    address->sin_family = AF_INET;
    address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(fd >= 0 && !bind(fd, (struct sockaddr *)address, sizeof(*address)));
    assert(!getsockname(fd, (struct sockaddr *)address, &length));
    return fd;
}
static void network_ready(int fd) {
    fd_set set;
    struct timeval timeout = {1, 0};
    FD_ZERO(&set);
    FD_SET(fd, &set);
    assert(select(fd + 1, &set, NULL, NULL, &timeout) == 1);
    /* macOS loopback delivery is asynchronous; wait for the tiny sent burst. */
    timeout.tv_sec = 0;
    timeout.tv_usec = 5000;
    assert(select(0, NULL, NULL, NULL, &timeout) == 0);
}
/* Live real-time AAC stream whose decoder sink stops accepting units for
 * longer than the queue span (P5092 2026-11-11 capture: slow driver at ~66 s,
 * then every packet dropped until the phone tore the stream down). The stale
 * rebuffer must restore the configured delay and keep admitting live units. */
enum { LIVE_LATENCY_MS = 1000, LIVE_TICK_MS = 10, LIVE_STALL_MS = 2500, LIVE_TAIL_MS = 3000 };
static uint64_t live_now, live_stall_from, live_stall_to, live_after;
static unsigned live_resets;
static int live_sink(void *unused, const unsigned char *unit, size_t bytes,
                     const struct wac_packet *p) {
    (void)unused;
    (void)unit;
    (void)p;
    assert(bytes > 0);
    if (live_now >= live_stall_from && live_now < live_stall_to) {
        return 0;
    }
    if (live_now >= live_stall_to) {
        ++live_after;
    }
    return 1;
}
static int live_reset(void *unused) {
    (void)unused;
    ++live_resets;
    return 1;
}
static void put_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}
static void live_send(int sender, const struct sockaddr_in *target, const unsigned char key[32],
                      uint64_t unit) {
    unsigned char wire[WAC_MAX_DATAGRAM], plain[64], nonce[CRYPTO_CHACHA20POLY1305_NONCE_BYTES];
    size_t n = WAC_RTP_HEADER_BYTES + sizeof(plain) + CRYPTO_CHACHA20POLY1305_TAG_BYTES +
               WAC_WIRE_NONCE_BYTES;
    memset(plain, 0x21, sizeof(plain));
    memset(nonce, 0, sizeof(nonce));
    for (unsigned i = 0; i < WAC_WIRE_NONCE_BYTES; ++i) {
        nonce[WAC_NONCE_PREFIX_BYTES + i] = (unsigned char)((unit + 1u) >> (8u * i));
    }
    memset(wire, 0, WAC_RTP_HEADER_BYTES);
    wire[0] = WAC_RTP_FIXED_HEADER;
    wire[WAC_RTP_SEQUENCE_OFFSET] = (unsigned char)(unit >> 8);
    wire[WAC_RTP_SEQUENCE_OFFSET + 1] = (unsigned char)unit;
    put_be32(wire + WAC_RTP_TIMESTAMP_OFFSET, (uint32_t)(unit * WAC_AAC_FRAME_SAMPLES));
    put_be32(wire + WAC_RTP_SSRC_OFFSET, 0x5092u);
    assert(crypto_chacha20poly1305_seal(key, nonce, wire + WAC_RTP_AAD_OFFSET, WAC_RTP_AAD_BYTES,
                                        plain, sizeof(plain), wire + WAC_RTP_HEADER_BYTES));
    memcpy(wire + n - WAC_WIRE_NONCE_BYTES, nonce + WAC_NONCE_PREFIX_BYTES, WAC_WIRE_NONCE_BYTES);
    assert(sendto(sender, wire, n, 0, (const struct sockaddr *)target, sizeof(*target)) ==
           (ssize_t)n);
}
static void live_stall_resumes(int sender, const struct sockaddr_in *peer) {
    unsigned char key[32];
    struct was_session s;
    struct sockaddr_in target;
    uint64_t unit = 0, start = 10000, end;
    for (unsigned i = 0; i < sizeof(key); ++i) {
        key[i] = (unsigned char)(0xa5u ^ i);
    }
    live_now = start;
    live_stall_from = start + 4000;
    live_stall_to = live_stall_from + LIVE_STALL_MS;
    end = live_stall_to + LIVE_TAIL_MS;
    assert(was_init_key(&s, bound(&target), peer->sin_addr, key, WAC_FORMAT_REFERENCE_AAC_LC_48000,
                        live_sink, NULL, live_now));
    assert(was_set_media_latency(&s, LIVE_LATENCY_MS));
    s.reset_sink = live_reset;
    for (; live_now < end; live_now += LIVE_TICK_MS) {
        struct timeval pause = {0, 300};
        while (unit * WAC_AAC_FRAME_SAMPLES * 1000u / WAC_MEDIA_RATE <= live_now - start) {
            live_send(sender, &target, key, unit++);
        }
        /* Let asynchronous loopback delivery settle before the virtual tick. */
        select(0, NULL, NULL, NULL, &pause);
        assert(was_tick(&s, live_now) && s.error == WAS_OK);
    }
    /* Old anchor-on-late-head behavior delivered only the stale queue (~63
     * units), then rejected every live unit as beyond the admission horizon. */
    uint64_t tail_units = (uint64_t)(LIVE_TAIL_MS - LIVE_LATENCY_MS) * WAC_MEDIA_RATE /
                          (WAC_AAC_FRAME_SAMPLES * 1000u);
    assert(live_resets >= 1 && s.rebuffers == live_resets);
    assert(live_after >= tail_units);
    assert(!s.timeline_drops);
    was_close(&s);
}
int main(int argc, char **argv) {
    unsigned char shared[32], packets[32][WAC_MAX_DATAGRAM];
    unsigned sizes[32];
    struct was_session s;
    struct sockaddr_in target, peer;
    int fd, sender;
    FILE *f;
    assert(argc == 2);
    f = fopen(argv[1], "rb");
    assert(f);
    for (unsigned i = 0; i < 32; ++i) {
        unsigned char size[2];
        assert(fread(size, 1, 2, f) == 2);
        sizes[i] = ((unsigned)size[0] << 8) | size[1];
        assert(sizes[i] <= sizeof(packets[i]) && fread(packets[i], 1, sizes[i], f) == sizes[i]);
    }
    fclose(f);
    for (unsigned i = 0; i < 32; ++i) {
        shared[i] = (unsigned char)i;
    }
    sender = bound(&peer);
    fd = bound(&target);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x800000, sink, NULL, 1000));
#define SEND(i)                                                                                    \
    assert(sendto(sender, packets[i], sizes[i], 0, (struct sockaddr *)&target, sizeof(target)) ==  \
           (ssize_t)sizes[i])
    SEND(1);
    SEND(0);
    network_ready(s.fd);
    assert(was_tick(&s, 1000));
    assert(s.queued == 2 && calls == 0);
    assert(was_tick(&s, 1099) && !calls);
    assert(was_tick(&s, 1100));
    assert(calls == 2);
    assert(timestamps[0] == 0xfffffff0u);
    assert(timestamps[1] == 0x3f0u);
    SEND(4);
    network_ready(s.fd);
    assert(was_tick(&s, 1190) && calls == 3 && timestamps[2] == 0xff0u);
    was_close(&s);
    fd = bound(&target);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x800000, sink, NULL, 2000));
    busy = 1;
    for (unsigned i = 0; i < 32; ++i) {
        SEND(i);
    }
    network_ready(s.fd);
    assert(was_tick(&s, 2000) && s.queued == 16 && s.authenticated == 32);
    assert(was_tick(&s, 2000) && s.authenticated == 32 && s.queue_drops == 16 && s.queued == 16);
    assert(was_tick(&s, 2100) && s.queued == 16);
    /* Stale rebuffer keeps only one media delay (100 ms = 4800 samples) ending
     * at the newest unit: 4 * 1024 earlier units plus the newest, and that
     * newest unit is due one media delay after the rebuffer. */
    assert(was_tick(&s, 2250) && s.queued == 5 && s.rebuffers == 1 && s.rebuffer_drops == 11);
    assert(s.play_at == 2250 + 100 - 4 * 1024 * 1000 / 48000);
    busy = 0;
    calls = 0;
    assert(was_tick(&s, 2265) && !s.queued && calls == 5 && s.error == WAS_OK);
    for (unsigned i = 1; i < 5; ++i) {
        assert(timestamps[i] - timestamps[i - 1] == 1024);
    }
    was_close(&s);
    assert(!s.queued && !s.codec.active && !s.slots[0].occupied);
    fd = bound(&target);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x800000, sink, NULL, 3000));
    assert(!was_set_media_latency(&s, WAI_MEDIA_BUFFER_MAX_MS + 1));
    assert(was_set_media_latency(&s, 1000));
    assert(s.capacity >= 47 && s.capacity <= WAS_SLOTS);
    for (unsigned i = 0; i < 32; ++i) {
        SEND(i);
    }
    network_ready(s.fd);
    assert(was_tick(&s, 3000) && was_tick(&s, 3000));
    assert(s.queued == 32 && !s.queue_drops && s.play_at == 4000);
    assert(s.receive_buffer_bytes >= (int)WAS_UDP_RECEIVE_BYTES);
    unsigned before = calls;
    assert(was_tick(&s, 3999) && calls == before);
    was_close(&s);
    /* Decode contiguous frames ahead, but wait for missing frames until
     * their presentation deadline approaches. Independent fixture wraps RTP. */
    calls = 0;
    fd = bound(&target);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, WAC_FORMAT_REFERENCE_AAC_LC_48000,
                    sink, NULL, 5000));
    assert(was_set_media_latency(&s, 1000));
    for (unsigned i = 0; i < 21; ++i) {
        SEND(i);
    }
    SEND(23);
    network_ready(s.fd);
    assert(was_tick(&s, 5000) && s.queued == 22);
    assert(was_tick(&s, 6000) && was_tick(&s, 6000));
    assert(calls == 21 && s.queued == 1);
    SEND(22);
    SEND(21);
    network_ready(s.fd);
    assert(was_tick(&s, 6010) && calls == 24 && !s.queued && !s.queue_drops);
    assert(s.sequence_skips && s.sequence_reordered);
    was_close(&s);
    calls = 0;
    fd = bound(&target);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, WAC_FORMAT_REFERENCE_AAC_LC_48000,
                    sink, NULL, 7000));
    assert(was_set_media_latency(&s, 1000));
    for (unsigned i = 0; i < 21; ++i) {
        SEND(i);
    }
    SEND(23);
    network_ready(s.fd);
    assert(was_tick(&s, 7000) && was_tick(&s, 8000) && was_tick(&s, 8000));
    assert(calls == 21 && s.queued == 1);
    assert(was_tick(&s, 8247) && calls == 21);
    assert(was_tick(&s, 8248) && calls == 22 && !s.queued);
    was_close(&s);
    live_stall_resumes(sender, &peer);
    close(sender);
    puts("Compressed queue: authenticated AU ordering, wrap/gap, capacity, retry/rebuffer, erasure "
         "PASS");
    return 0;
}
