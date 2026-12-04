#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_audio_service/audio_session.h"
#include "../src/carplay_audio_service/pcm_output.h"
#include "../src/common/async_log.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <sys/select.h>
#include <unistd.h>
/* Literal synthetic PCM, never captured audio. */
static unsigned char written[65536];
static size_t written_bytes;
ssize_t pcm_test_driver_write(snd_pcm_t *, const void *, size_t);
ssize_t snd_pcm_plugin_write(snd_pcm_t *pcm, const void *bytes, size_t size) {
    ssize_t result = pcm_test_driver_write(pcm, bytes, size);
    if (result > 0) {
        assert(written_bytes + (size_t)result <= sizeof(written));
        memcpy(written + written_bytes, bytes, (size_t)result);
        written_bytes += (size_t)result;
    }
    return result;
}
static void codec_vectors(void) {
    unsigned char wire[] = {0x80, 0xe0, 0xff, 0xfe, 0x11, 0x22, 0x33, 0x44, 0xaa, 0xbb,
                            0xcc, 0xdd, 0x12, 0x34, 0xff, 0xfe, 0x00, 0x01, 0x80, 0x00};
    static const unsigned char expected[] = {0x34, 0x12, 0xfe, 0xff, 0x01, 0x00, 0x00, 0x80};
    unsigned char out[8];
    struct wac_packet p, zero = {0};
    assert(wac_pcm_open(0x8000, wire, sizeof(wire), out, sizeof(out), &p) == WAC_OK);
    assert(!memcmp(out, expected, sizeof(out)) && p.samples == 2 && p.bytes == 8);
    assert(p.timestamp == 0x11223344 && p.ssrc == 0xaabbccdd && p.sequence == 65534);
    assert(p.payload_type == 96 && !p.nonce);
    assert(wac_pcm_open(0x10, wire, sizeof(wire), out, sizeof(out), &p) == WAC_OK);
    assert(p.samples == 4 && !memcmp(out, expected, sizeof(out)));
    assert(wac_pcm_open(0x8010, wire, sizeof(wire), out, sizeof(out), &p) == WAC_ARGUMENT);
    assert(!memcmp(&p, &zero, sizeof(p)));
    assert(wac_pcm_open(0x8000, wire, sizeof(wire) - 2, out, sizeof(out), &p) == WAC_ALIGNMENT);
    assert(wac_pcm_open(0x10, wire, sizeof(wire) - 1, out, sizeof(out), &p) == WAC_ALIGNMENT);
    assert(wac_pcm_open(0x8000, wire, sizeof(wire), out, sizeof(out) - 1, &p) == WAC_ARGUMENT);
    assert(wac_pcm_open(0x8000, wire, sizeof(wire), wire, sizeof(wire), &p) == WAC_ARGUMENT);
    assert(wac_pcm_open(0x8000, wire, 12, out, sizeof(out), &p) == WAC_PACKET);
    assert(wac_pcm_open(0x8000, wire, WAC_MAX_DATAGRAM + 1, out, sizeof(out), &p) == WAC_PACKET);
    for (unsigned header = 0; header <= 255; ++header) {
        if (header == 0x80) {
            continue;
        }
        wire[0] = (unsigned char)header;
        assert(wac_pcm_open(0x8000, wire, sizeof(wire), out, sizeof(out), &p) == WAC_PACKET);
        assert(!memcmp(&p, &zero, sizeof(p)));
    }
}
struct endpoint {
    struct sockaddr_storage socket_address;
    struct cp_ip_address ip;
    socklen_t size;
    int fd;
};
static struct endpoint endpoint(unsigned version) {
    struct endpoint e;
    memset(&e, 0, sizeof(e));
    if (version == 4) {
        cp_ip_v4(&e.ip, htonl(INADDR_LOOPBACK));
    } else {
        struct sockaddr_in6 p = {0};
        p.sin6_family = AF_INET6;
        assert(inet_pton(AF_INET6, "::1", &p.sin6_addr) == 1);
        cp_ip_v6(&e.ip, &p);
    }
    e.size = cp_ip_sockaddr(&e.ip, 0, &e.socket_address);
    e.fd = socket(version == 4 ? AF_INET : AF_INET6, SOCK_DGRAM, 0);
    assert(e.fd >= 0 && e.size);
    assert(!bind(e.fd, (struct sockaddr *)&e.socket_address, e.size));
    assert(!getsockname(e.fd, (struct sockaddr *)&e.socket_address, &e.size));
    return e;
}
static unsigned port(const struct endpoint *e) {
    return e->ip.version == 4
               ? ((const struct sockaddr_in *)(const void *)&e->socket_address)->sin_port
               : ((const struct sockaddr_in6 *)(const void *)&e->socket_address)->sin6_port;
}
static void send_packet(int sender, const struct endpoint *target, const void *p, size_t n) {
    assert(sendto(sender, p, n, 0, (const struct sockaddr *)&target->socket_address,
                  target->size) == (ssize_t)n);
    struct timeval timeout = {1, 0};
    fd_set reads;
    FD_ZERO(&reads);
    FD_SET(target->fd, &reads);
    assert(select(target->fd + 1, &reads, NULL, NULL, &timeout) == 1);
}
static void packet(unsigned char *p, unsigned sequence, uint32_t timestamp, uint32_t ssrc,
                   size_t payload) {
    p[0] = 0x80;
    p[1] = 0x60;
    p[2] = (unsigned char)(sequence >> 8);
    p[3] = (unsigned char)sequence;
    for (unsigned i = 0; i < 4; i++) {
        p[4 + i] = (unsigned char)(timestamp >> (24 - i * 8));
        p[8 + i] = (unsigned char)(ssrc >> (24 - i * 8));
    }
    for (size_t i = 0; i < payload; ++i) {
        p[12 + i] = (unsigned char)i;
    }
}
static int discard(void *unused, const unsigned char *bytes, size_t n, const struct wac_packet *p) {
    (void)unused;
    assert(n == 4 && p->samples == 1 && bytes[0] == 1 && bytes[1] == 0);
    return 1;
}
static void playback(unsigned version) {
    static struct was_session s;
    struct pcm_output output;
    struct endpoint receiver = endpoint(version), sender = endpoint(version),
                    other = endpoint(version);
    unsigned char wire[972], expected[2880];
    written_bytes = 0;
    assert(pcm_output_open(&output, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, pcm_output_sink, &output, 1000));
    assert(s.nonblock_result > 0 && s.cloexec_result > 0);
    assert((fcntl(s.fd, F_GETFL) & O_NONBLOCK) && (fcntl(s.fd, F_GETFD) & FD_CLOEXEC));
    packet(wire, 65535, 0xffffff10, 7, 960);
    wire[12] = 0x10;
    wire[13] = 0x20;
    wire[0] = 0x90;
    send_packet(other.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1000) && !s.port && !s.pcm_source_seen);
    wire[0] = 0x80;
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1000) && s.port == port(&sender) && s.pcm_ssrc == 7);
    assert(s.queued == 1 && !written_bytes);
    /* A changed source port cannot enter the pinned lane. */
    packet(wire, 65534, 0xfffffe20, 7, 960);
    wire[12] = 0x30;
    wire[13] = 0x40;
    send_packet(other.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1001) && s.queued == 1);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1001) && s.queued == 2 && s.origin == 0xfffffe20);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1001) && s.replays == 1);
    /* Rejected timeline and SSRC cannot poison the sequence window. */
    uint64_t highest = s.pcm_highest;
    packet(wire, 100, 240000, 7, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1002) && s.pcm_highest == highest);
    packet(wire, 0, 0, 8, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1002) && s.pcm_highest == highest && s.pcm_ssrc == 7);
    packet(wire, 0, 0, 7, 960);
    wire[12] = 0x50;
    wire[13] = 0x60;
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1002) && s.queued == 3 && s.pcm_highest == highest + 1);
    packet(wire, 65472, 0, 7, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1002) && s.replays == 2 && s.queued == 3);
    /* Three decoded packets must reach actual partial mock driver writes. */
    for (uint64_t now = 1040; now < 1080; ++now) {
        assert(was_tick(&s, now));
    }
    for (size_t i = 0; i < sizeof(expected); i += 2) {
        expected[i] = (unsigned char)((i % 960) + 1);
        expected[i + 1] = (unsigned char)(i % 960);
    }
    expected[0] = 0x40;
    expected[1] = 0x30;
    expected[960] = 0x20;
    expected[961] = 0x10;
    expected[1920] = 0x60;
    expected[1921] = 0x50;
    assert(written_bytes == sizeof(expected) && !memcmp(written, expected, sizeof(expected)));
    assert(output.driver_bytes == written_bytes && output.write_partial && output.write_eagain);
    assert(s.delivered == 3 && !s.queued && !s.authenticated && !s.auth_failures);
    assert(s.received_bytes >= written_bytes && s.received >= 3);
    int fd = s.fd;
    was_close(&s);
    assert(s.fd == -1 && !s.queued && !s.pcm_seen && !s.open_packet);
    assert(fcntl(fd, F_GETFD) < 0 && errno == EBADF);
    for (unsigned i = 0; i < WAS_SLOTS; ++i) {
        assert(!s.slots[i].occupied && !s.slots[i].pcm[0]);
    }
    pcm_output_close(&output);
    close(sender.fd);
    close(other.fd);
}
static void underrun_with_late_packet(unsigned family) {
    struct endpoint receiver = endpoint(family), sender = endpoint(family);
    struct was_session s;
    struct pcm_output output;
    unsigned char wire[972];
    written_bytes = 0;
    assert(pcm_output_open(&output, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, pcm_output_sink, &output, 1000));
    packet(wire, 0, 0, 7, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    for (uint64_t now = 1000; now < 1050; ++now) {
        assert(was_tick(&s, now));
    }
    assert(s.delivered == 1 && written_bytes == 960);
    /* Packet 2 begins recovery before delayed packet 1 arrives. The sink owns
     * packet 2 until completion, including its accepted partial-write prefix. */
    packet(wire, 2, 480, 7, 960);
    wire[12] = 0x60;
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(!setenv("WAI_TEST_UNDERRUN", "1", 1));
    assert(was_tick(&s, 1050));
    assert(!unsetenv("WAI_TEST_UNDERRUN"));
    assert(output.underrun_recoveries == 1 && output.pending && !output.offset);
    assert(was_tick(&s, 1051) && output.offset);
    packet(wire, 1, 240, 7, 960);
    wire[12] = 0x30;
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    for (uint64_t now = 1052; now < 1075; ++now) {
        assert(was_tick(&s, now));
    }
    assert(s.delivered == 2 && !s.queued && s.queue_drops == 1);
    assert(output.underrun_recoveries == 1 && !output.pending);
    assert(written_bytes == 1920 && output.driver_bytes == written_bytes);
    assert(written[961] == 0x60); /* no replay or substituted delayed payload */
    was_close(&s);
    pcm_output_close(&output);
    close(sender.fd);
}

static void stale_rebuffer(unsigned family) {
    struct endpoint receiver = endpoint(family), sender = endpoint(family);
    struct was_session s;
    struct pcm_output output;
    unsigned char wire[972];
    written_bytes = 0;
    assert(pcm_output_open(&output, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, pcm_output_sink, &output, 1000));
    s.reset_sink = pcm_output_reset;
    packet(wire, 0, 0, 7, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1000));
    assert(was_tick(&s, 1040) && output.pending && output.offset == 256);
    assert(was_tick(&s, 1140) && !s.rebuffers); /* exactly 100 ms is allowed */
    assert(was_tick(&s, 1141) && s.rebuffers == 1 && s.fd == receiver.fd);
    assert(!s.queued && !s.sink_slot && !s.anchored && !s.playing);
    assert(!output.pending && !output.offset && output.prepared);
    assert(s.rebuffer_drops == 1 && s.late_ms == 101 && s.late_max_ms == 101);
    assert(s.port == port(&sender) && s.pcm_source_seen && s.pcm_ssrc == 7);
    assert(s.discard_backlog && !s.sequence_seen);
    /* Datagrams that queued behind the stall/reset are already late. They are
     * discarded unparsed, so the next anchor is a fresh arrival rather than the
     * oldest backlog entry (which would keep the stall as permanent latency). */
    unsigned char late[972];
    const unsigned backlog = WAI_STREAM_QUEUE_SLOTS + 2u;
    for (unsigned i = 0; i < backlog; ++i) {
        packet(late, 10u + i, 2400u + 240u * i, 7, 960);
        send_packet(sender.fd, &receiver, late, sizeof(late));
    }
    /* One receive budget is not enough: discard continues on the next tick. */
    assert(was_tick(&s, 1142) && s.discard_backlog && !s.anchored && !s.queued);
    assert(was_tick(&s, 1142) && !s.discard_backlog && !s.anchored && !s.queued);
    assert(s.rebuffer_drops == 1u + backlog && !s.replays && !s.sequence_skips);
    /* Rebuffer does not revoke duplicate suppression or pinned source. */
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1142) && s.replays == 1 && !s.anchored);
    packet(wire, 1, 240, 8, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1142) && !s.anchored);
    packet(wire, 1, 240, 7, 960);
    wire[12] = 0x60;
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1142) && s.anchored && s.play_at == 1182);
    size_t before = written_bytes;
    for (uint64_t now = 1182; now < 1200; ++now) {
        assert(was_tick(&s, now));
    }
    assert(s.delivered == 1 && !s.queued && !output.pending);
    assert(written_bytes == before + 960 && written[before + 1] == 0x60);
    /* A second stall recovers within the same socket/lane lifetime. */
    packet(wire, 2, 480, 7, 960);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1400) && s.rebuffers == 2 && !s.anchored);
    was_close(&s);
    pcm_output_close(&output);
    close(sender.fd);
}

static void bounded_and_restart(void) {
    static struct was_session s;
    struct endpoint receiver = endpoint(6), sender = endpoint(6);
    unsigned char wire[16];
    assert(was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, discard, NULL, 1000));
    for (unsigned i = 0; i < WAI_STREAM_QUEUE_SLOTS + 1; ++i) {
        packet(wire, i, i, 7, 4);
        send_packet(sender.fd, &receiver, wire, sizeof(wire));
        assert(was_tick(&s, 1000));
    }
    assert(s.queued == WAI_STREAM_QUEUE_SLOTS && !s.queue_drops && s.receive_backpressure);
    uint64_t highest = s.pcm_highest;
    for (uint64_t now = 1040; now <= 1042; ++now) {
        assert(was_tick(&s, now));
    }
    /* The packet left in the socket is delivered without phone retransmission. */
    assert(!s.queued && s.delivered == WAI_STREAM_QUEUE_SLOTS + 1);
    assert(s.pcm_highest == highest + 1 && !s.queue_drops);
    was_close(&s);
    receiver = endpoint(6);
    assert(was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, discard, NULL, 2000));
    packet(wire, 0, 0, 7, 4);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 2000) && s.queued == 1 && !s.replays);
    assert(!was_tick(&s, 1999) && s.error == WAS_CLOCK && s.fd == -1 && !s.pcm_seen);
    assert(s.failure.tick_at_ms == 1999 && !s.failure.tick_gap_ms && s.failure.queued == 1);
    assert(s.now == 2000 && !strcmp(was_error_name(s.error), "clock"));
    close(sender.fd);
}
static int diagnostic_sink(void *context, const unsigned char *bytes, size_t n,
                           const struct wac_packet *p) {
    (void)bytes;
    (void)n;
    (void)p;
    errno = ENOSPC; /* Not a socket errno; the failure domains stay separate. */
    return *(enum was_error *)context == WAS_SINK ? -1 : 0;
}
static void failure_snapshots(void) {
    enum was_error errors[] = {WAS_STALE, WAS_SINK, WAS_SOCKET, WAS_TIMELINE};
    for (unsigned i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
        struct endpoint receiver = endpoint(6), sender = endpoint(6);
        struct was_session s;
        unsigned char wire[16];
        assert(
            was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, diagnostic_sink, &errors[i], 1000));
        packet(wire, 7, 0, 7, 4);
        send_packet(sender.fd, &receiver, wire, sizeof(wire));
        assert(was_tick(&s, 1000) && s.queued == 1);
        if (errors[i] == WAS_STALE) {
            assert(was_tick(&s, 1040) && s.sink_slot);
            assert(!was_tick(&s, 1141));
            assert(s.failure.tick_gap_ms == 101 && s.failure.due_ms == 1040 &&
                   s.failure.late_ms == 101);
            assert(s.failure.sink_slot && s.failure.due_valid);
            assert(!strcmp(s.operation, "packet_stale"));
        } else if (errors[i] == WAS_SOCKET) {
            assert(!close(s.fd));
            assert(!was_tick(&s, 1001));
            assert(s.failure.socket_errno == EBADF && errno == EBADF);
            assert(!strcmp(s.operation, "recvfrom"));
        } else {
            if (errors[i] == WAS_TIMELINE) {
                s.origin = 1; /* Force a queued timestamp before the origin. */
            }
            assert(!was_tick(&s, 1040));
        }
        assert(s.error == errors[i] && s.fd == -1 && !s.queued && !s.sink_slot);
        assert(s.failure.queued == 1 && s.failure.capacity == WAI_STREAM_QUEUE_SLOTS);
        assert(s.failure.head_present && s.failure.head_sequence == 7 && !s.failure.head_timestamp);
        assert(s.failure.head_bytes == 4 && s.failure.rate == 48000 && s.failure.anchored);
        assert(!s.slots[0].occupied && !s.codec.active);
        if (errors[i] != WAS_SOCKET) {
            assert(!s.failure.socket_errno);
        }
        assert(strcmp(was_error_name(s.error), "unknown"));
        close(sender.fd);
    }
}

static int voice_sink(void *context, const unsigned char *bytes, size_t n,
                      const struct wac_packet *p) {
    unsigned *calls = context;
    const unsigned char expected[] = {1, 0, 3, 2};
    assert(n == 4 && p->samples == 2 && !memcmp(bytes, expected, n));
    ++*calls;
    return 1;
}
static void voice(void) {
    static struct was_session s;
    struct endpoint receiver = endpoint(6), sender = endpoint(6);
    unsigned char wire[16];
    unsigned calls = 0;
    assert(was_init_pcm(&s, receiver.fd, &sender.ip, 0x10, voice_sink, &calls, 1000));
    packet(wire, 0, 0, 7, 4);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1000) && !calls);
    assert(was_tick(&s, 1040) && calls == 1 && s.delivered == 1);
    assert(s.codec.format.rate == 16000 && s.codec.format.channels == 1);
    was_close(&s);
    close(sender.fd);
}
static void no_cipher_downgrade(void) {
    static struct was_session s;
    struct endpoint receiver = endpoint(4), sender = endpoint(4);
    struct in_addr peer;
    unsigned char key[32] = {0}, wire[972];
    memcpy(&peer, sender.ip.bytes, sizeof(peer));
    assert(was_init_key(&s, receiver.fd, peer, key, 0x8000, discard, NULL, 1000));
    packet(wire, 0, 0, 7, 960);
    wire[12] = 0x50;
    wire[13] = 0x60;
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1000) && !s.queued && !s.port && s.auth_failures == 1);
    assert(!s.received && !s.pcm_source_seen);
    was_close(&s);
    close(sender.fd);
}
static void invalid_addresses(void) {
    static struct was_session s;
    struct endpoint receiver = endpoint(6), sender = endpoint(6);
    struct cp_ip_address bad = sender.ip;
    struct sockaddr_in6 v6 = {0};
    v6.sin6_family = AF_INET6;
    assert(inet_pton(AF_INET6, "fe80::1234", &v6.sin6_addr) == 1);
    cp_ip_v6(&bad, &v6);
    assert(!was_init_pcm(&s, receiver.fd, &bad, 0x8000, discard, NULL, 1000));
    assert(s.error == WAS_ARGUMENT && s.fd == -1);
    assert(fcntl(receiver.fd, F_GETFD) < 0 && errno == EBADF);
    v6.sin6_scope_id = 8;
    cp_ip_v6(&bad, &v6);
    struct sockaddr_storage actual;
    memcpy(&actual, &v6, sizeof(v6));
    assert(cp_ip_matches(&bad, &actual));
    ((struct sockaddr_in6 *)(void *)&actual)->sin6_scope_id = 9;
    assert(!cp_ip_matches(&bad, &actual));
    receiver = endpoint(6);
    bad = sender.ip;
    bad.bytes[CP_IP_V6_BYTES - 1] = 2; /* Configured peer ::2, packet source ::1. */
    assert(was_init_pcm(&s, receiver.fd, &bad, 0x8000, discard, NULL, 1000));
    unsigned char wire[16];
    packet(wire, 0, 0, 7, 4);
    send_packet(sender.fd, &receiver, wire, sizeof(wire));
    assert(was_tick(&s, 1000) && !s.port && !s.pcm_source_seen && s.dropped == 1);
    was_close(&s);
    receiver = endpoint(4);
    assert(!was_init_pcm(&s, receiver.fd, &sender.ip, 0x8000, discard, NULL, 1000));
    assert(s.error == WAS_ARGUMENT && s.fd == -1);
    close(sender.fd);
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "wired-pcm-test"));
    codec_vectors();
    playback(4);
    playback(6);
    underrun_with_late_packet(4);
    underrun_with_late_packet(6);
    stale_rebuffer(4);
    stale_rebuffer(6);
    bounded_and_restart();
    failure_snapshots();
    invalid_addresses();
    no_cipher_downgrade();
    voice();
    cp_log_puts("Wired PCM: literal BE16/LE16, IPv4/IPv6, source/replay/queue/close and partial "
                "driver writes PASS");
    cp_log_stop();
    return 0;
}
