#include "../src/carplay_video_service/main_video/apv_delivery.h"
#include "../src/carplay_video_service/main_video/screen_parser.h"
#include "../src/carplay_video_decoder/media.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
int vp_log(const char *format, ...) {
    (void)format;
    return 0;
}
static int peer(struct wsl_live *s, size_t capacity) {
    int f[2], flags;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    flags = fcntl(f[1], F_GETFL, 0);
    assert(flags >= 0 && !fcntl(f[1], F_SETFL, flags | O_NONBLOCK));
    assert(wsl_init(s, f[0], capacity, 0));
    return f[1];
}
static void ready(int fd) {
    assert(write(fd, "R", 1) == 1);
}
int main(int argc, char **argv) {
    struct wsl_live s;
    int fd;
    unsigned char bytes[4096], copy[4096], *data;
    size_t n, size;
    unsigned i;
    struct wsr_stream rx;
    unsigned char shared[32];
    VPStream vp;
    FILE *f;
    assert(argc == 2);
    f = fopen(argv[1], "rb");
    assert(f);
    n = fread(bytes, 1, sizeof(bytes), f);
    assert(feof(f));
    fclose(f);
    fd = peer(&s, 8192);
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    assert(wsr_init(&rx, shared, UINT64_MAX, wsl_sink, &s));
    assert(wsr_feed(&rx, bytes, n));
    assert(wsl_pump(&s, 1));
    assert(read(fd, copy, sizeof(copy)) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    /* Attach the actual decoder's live parser to the connected socket. It
     * sends R itself; only endpoint discovery/OMX initialization is bypassed. */
    assert(!vp_stream_from_fd(&vp, fd));
    assert(vp_stream_next(&vp, &data, &size) == 3);
    assert(wsl_pump(&s, 598)); /* OMX startup must not expire the pending config/IDR. */
    assert(!s.used && s.ready);
    assert(vp_stream_next(&vp, &data, &size) == 3); /* stage config */
    assert(vp_stream_next(&vp, &data, &size) == 1); /* SPS/PPS before deferred frame */
    assert(vp_stream_next(&vp, &data, &size) == 0 && size == 13);
    assert(vp_stream_next(&vp, &data, &size) == 0 && size == 13);
    assert(wsr_finish(&rx));
    wsl_close(&s);
    assert(vp_stream_next(&vp, &data, &size) == 2);
    vp_stream_close(&vp);
    /* Ring wrap preserves byte order. */
    memset(bytes, 0x5a, sizeof(bytes));
    fd = peer(&s, 32);
    ready(fd);
    assert(wsl_sink(&s, bytes, 24));
    assert(wsl_pump(&s, 1));
    assert(read(fd, copy, 24) == 24);
    assert(wsl_sink(&s, bytes, 24));
    assert(wsl_pump(&s, 2));
    assert(wsl_pump(&s, 3));
    assert(read(fd, copy, 24) == 24);
    assert(!memcmp(bytes, copy, 24));
    wsl_close(&s);
    close(fd);
    fd = peer(&s, 32);
    assert(!wsl_sink(&s, bytes, 33) && s.error == WSL_OVERFLOW && s.fd < 0);
    close(fd);
    fd = peer(&s, 32);
    assert(!wsl_pump(&s, 5000) && s.error == WSL_READY_TIMEOUT);
    close(fd);
    fd = peer(&s, 32);
    assert(wsl_sink(&s, bytes, 10));
    ready(fd);
    assert(wsl_pump(&s, 4999) && !s.used);
    assert(read(fd, copy, 10) == 10);
    wsl_close(&s);
    close(fd);
    fd = peer(&s, 32);
    assert(wsl_sink(&s, bytes, 10));
    ready(fd);
    assert(!wsl_pump(&s, 5000) && s.error == WSL_READY_TIMEOUT);
    close(fd);
    fd = peer(&s, 32);
    ready(fd);
    assert(wsl_pump(&s, 0));
    assert(wsl_sink(&s, bytes, 10));
    assert(!wsl_pump(&s, 500) && s.error == WSL_STALE);
    assert(s.failure_at == 500 && s.failure_oldest_age_ms == 500);
    assert(s.failure_queued_bytes == 10 && s.ready_at == 0);
    assert(s.failure_delivery_age_ms == 500);
    wsl_close(&s);
    assert(s.failure_at == 500 && s.failure_oldest_age_ms == 500);
    assert(s.failure_queued_bytes == 10);
    close(fd);
    /* The captured startup: queued at78, ready at598, raw age520ms. */
    fd = peer(&s, 32);
    assert(wsl_pump(&s, 78));
    assert(wsl_sink(&s, bytes, 12));
    ready(fd);
    assert(wsl_pump(&s, 598) && s.ready_at == 598 && !s.used);
    assert(read(fd, copy, 12) == 12 && !memcmp(bytes, copy, 12));
    wsl_close(&s);
    close(fd);
    /* A late owner tick retains the observed age, not just the cutoff. */
    fd = peer(&s, 32);
    ready(fd);
    assert(wsl_pump(&s, 0));
    assert(wsl_pump(&s, 25));
    assert(wsl_sink(&s, bytes, 12));
    assert(!wsl_pump(&s, 812) && s.error == WSL_STALE);
    assert(s.failure_at == 812 && s.failure_oldest_age_ms == 787);
    assert(s.failure_queued_bytes == 12 && s.ready_at == 0);
    assert(s.failure_delivery_age_ms == 787);
    close(fd);
    /* Startup backlog gets only500ms AFTER readiness; stalled output still fails. */
    fd = peer(&s, WSL_LIMIT);
    assert(wsl_pump(&s, 25));
    for (i = 0; i < 1024; i++)
        assert(wsl_sink(&s, bytes, sizeof(bytes)));
    assert(wsl_pump(&s, 599));
    ready(fd);
    assert(wsl_pump(&s, 600));
    for (i = 0; i < 100; i++)
        assert(wsl_pump(&s, 1099));
    assert(s.used > 0);
    assert(!wsl_pump(&s, 1100) && s.error == WSL_STALE);
    assert(s.failure_oldest_age_ms == 1075 && s.failure_delivery_age_ms == 500);
    assert(s.ready_at == 600);
    wsl_close(&s);
    assert(s.failure_oldest_age_ms == 1075 && s.failure_delivery_age_ms == 500);
    close(fd);
    fd = peer(&s, 32);
    assert(write(fd, "X", 1) == 1);
    assert(!wsl_pump(&s, 1) && s.error == WSL_PROTOCOL);
    close(fd);
    fd = peer(&s, 32);
    ready(fd);
    ready(fd);
    assert(!wsl_pump(&s, 1) && s.error == WSL_PROTOCOL);
    close(fd);
    fd = peer(&s, 32);
    close(fd);
    assert(!wsl_pump(&s, 1) && s.error == WSL_CLOSED);
    fd = peer(&s, 32);
    assert(wsl_pump(&s, 10));
    assert(!wsl_pump(&s, 9) && s.error == WSL_CLOCK);
    close(fd);
    /* Non-reading decoder: no blocking and a deterministic stale cutoff. */
    fd = peer(&s, WSL_LIMIT);
    ready(fd);
    assert(wsl_pump(&s, 1));
    for (i = 0; i < 1024; i++)
        assert(wsl_sink(&s, bytes, sizeof(bytes)));
    for (i = 0; i < 100; i++)
        assert(wsl_pump(&s, 2));
    assert(s.used > 0);
    size_t pending = s.used;
    assert(!wsl_pump(&s, 501) && s.error == WSL_STALE && !s.queue);
    assert(s.failure_oldest_age_ms == 500 && s.failure_queued_bytes == pending);
    assert(s.ready_at == 1 && s.failure_at == 501);
    close(fd);
    /* Already-sent old bytes must not age out newer queued bytes. */
    fd = peer(&s, 32);
    ready(fd);
    assert(wsl_sink(&s, bytes, 4));
    assert(wsl_pump(&s, 400));
    assert(read(fd, copy, 4) == 4);
    assert(wsl_sink(&s, bytes, 4));
    assert(wsl_pump(&s, 600));
    assert(read(fd, copy, 4) == 4);
    wsl_close(&s);
    close(fd);
    /* Bounded graceful EOF drains queued bytes before closing. */
    fd = peer(&s, 32);
    assert(wsl_sink(&s, bytes, 20));
    assert(wsl_finish(&s));
    ready(fd);
    assert(wsl_pump(&s, 1));
    assert(s.fd < 0 && s.error == WSL_OK);
    assert(read(fd, copy, 20) == 20);
    assert(read(fd, copy, 1) == 0);
    close(fd);
    /* Many small submissions at distinct times cannot grow metadata unbounded. */
    fd = peer(&s, 1024);
    for (i = 0; i < 64; i++) {
        assert(wsl_pump(&s, i));
        assert(wsl_sink(&s, bytes, 1));
    }
    assert(wsl_pump(&s, 64));
    assert(!wsl_sink(&s, bytes, 1) && s.error == WSL_OVERFLOW);
    close(fd);
    puts("Live APV1: readiness, real decoder parser, ring wrap, limits, stale consumer, disconnect "
         "and teardown passed");
    return 0;
}
