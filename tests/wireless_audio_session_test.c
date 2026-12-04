#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <arpa/inet.h>
#include "../src/carplay_audio_service/audio_session.h"
static unsigned calls, busy;
static void readable(int fd) {
    fd_set r;
    struct timeval t = {1, 0};
    FD_ZERO(&r);
    FD_SET(fd, &r);
    assert(select(fd + 1, &r, NULL, NULL, &t) == 1);
}
static int sink(void *ctx, const unsigned char *p, size_t n, const struct wac_packet *packet) {
    (void)ctx;
    assert(n == 1920 && packet->samples == 480);
    assert(p[0] == (unsigned char)packet->nonce);
    if (busy)
        return 0;
    calls++;
    return 1;
}
static int bound(struct sockaddr_in *a) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    socklen_t n = sizeof(*a);
    assert(fd >= 0);
    memset(a, 0, sizeof(*a));
    a->sin_family = AF_INET;
    a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(!bind(fd, (struct sockaddr *)a, sizeof(*a)) &&
           !getsockname(fd, (struct sockaddr *)a, &n));
    return fd;
}
int main(int argc, char **argv) {
    static struct was_session s;
    static unsigned char packets[18][1956];
    unsigned char shared[32];
    struct sockaddr_in a, peer;
    int fd, sender;
    unsigned i;
    FILE *f;
    assert(argc == 2);
    f = fopen(argv[1], "rb");
    assert(f);
    assert(fread(packets, 1, sizeof(packets), f) == sizeof(packets));
    assert(fgetc(f) == EOF);
    fclose(f);
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    sender = bound(&peer);
    fd = bound(&a);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x8000, sink, NULL, 1000));
#define SEND(i)                                                                                    \
    do {                                                                                           \
        assert(sendto(sender, packets[i], sizeof(packets[i]), 0, (struct sockaddr *)&a,            \
                      sizeof(a)) == (ssize_t)sizeof(packets[i]));                                  \
        readable(s.fd);                                                                            \
    } while (0)
    SEND(1);
    SEND(0);
    SEND(0);
    assert(was_tick(&s, 1000));
    assert(s.queued == 2 && s.replays == 1 && calls == 0);
    assert(was_tick(&s, 1039) && !calls);
    assert(was_tick(&s, 1040) && calls == 1);
    assert(was_tick(&s, 1050) && calls == 2 && !s.queued && s.gap_samples == 0);
    /* A packet with changed AAD must neither advance replay nor pin state. */
    packets[2][4] ^= 1;
    SEND(2);
    assert(was_tick(&s, 1051) && s.auth_failures == 1);
    packets[2][4] ^= 1;
    SEND(2);
    assert(was_tick(&s, 1060) && calls == 3);
    SEND(4);
    assert(was_tick(&s, 1080) && s.gap_samples == 480 && calls == 4);
    assert(!was_tick(&s, 1079) && s.error == WAS_CLOCK && s.fd == -1 && !s.codec.active);
    fd = bound(&a);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x8000, sink, NULL, 2000));
    busy = 1;
    SEND(0);
    assert(was_tick(&s, 2000));
    assert(was_tick(&s, 2040) && s.queued == 1);
    assert(!was_tick(&s, 2141) && s.error == WAS_STALE && !s.queued);
    busy = 0;
    fd = bound(&a);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x8000, sink, NULL, 3000));
    for (i = 0; i < 18; i++)
        SEND(i);
    assert(was_tick(&s, 3000) && s.queued == 16);
    readable(s.fd);
    assert(was_tick(&s, 3000) && s.dropped == 2);
    was_close(&s);
    assert(s.fd == -1 && !s.codec.active);
    fd = bound(&a);
    peer.sin_addr.s_addr = htonl(0x7f000002);
    assert(was_init(&s, fd, peer.sin_addr, shared, UINT64_MAX, 0x8000, sink, NULL, 4000));
    SEND(0);
    assert(was_tick(&s, 4000) && !s.accepted && s.dropped == 1);
    was_close(&s);
    close(sender);
    puts("Audio UDP session: reorder, timestamp wrap, replay/auth, playout, gap, "
         "backpressure/stale, bounded queue, peer filtering and cleanup PASS");
    return 0;
}
