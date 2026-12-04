/* Count real parser allocations, including repeated config and deferred IDR. */
#include <stdlib.h>
#include <assert.h>
static unsigned allocations;
static int allocation_fail;
static void *count_malloc(size_t n) {
    ++allocations;
    return allocation_fail ? NULL : malloc(n);
}
static void *count_realloc(void *p, size_t n) {
    ++allocations;
    return allocation_fail ? NULL : realloc(p, n);
}
#define malloc count_malloc
#define realloc count_realloc
#include "../src/carplay_video_decoder/media.c"
#undef malloc
#undef realloc
static const uint8_t cfg[] = {1, 66, 0, 30, 0xff, 0xe1, 0, 2, 0x67, 0, 1, 0, 2, 0x68, 0};
static const uint8_t frame[] = {0, 0, 0, 2, 0x65, 0x42};
static void record(int fd, unsigned type, const uint8_t *body, size_t n) {
    uint8_t h[8] = {0};
    h[0] = (uint8_t)type;
    for (unsigned i = 0; i < 4; ++i)
        h[4 + i] = (uint8_t)(n >> (8 * i));
    assert(write(fd, h, 8) == 8 && write(fd, body, n) == (ssize_t)n);
}
int main(void) {
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!fcntl(pair[0], F_SETFL, O_NONBLOCK));
    VPStream s;
    memset(&s, 0, sizeof(s));
    s.live = s.ready_sent = 1;
    s.fd = pair[0];
    s.pending = malloc(VP_LIMIT + 8);
    assert(s.pending);
    s.want = 8;
    s.remaining = 1;
    uint8_t *out;
    size_t size;
    assert(write(pair[1], "APV1", 4) == 4);
    assert(vp_stream_next(&s, &out, &size) == 3 && !out);
    assert(write(pair[1], "\0\0\0\0", 4) == 4);
    record(pair[1], 1, cfg, sizeof(cfg));
    assert(vp_stream_next(&s, &out, &size) == 3);
    record(pair[1], 0, frame, sizeof(frame));
    assert(vp_stream_next(&s, &out, &size) == 1 && out == s.config && size == 12);
    uint8_t *buffer = s.result;
    unsigned warm = allocations;
    assert(vp_stream_next(&s, &out, &size) == 0 && out == buffer && size == 6);
    assert(!memcmp(out, "\0\0\0\1\x65\x42", 6));
    for (unsigned i = 0; i < 100; ++i) {
        record(pair[1], 1, cfg, sizeof(cfg));
        assert(vp_stream_next(&s, &out, &size) == 3);
        record(pair[1], 0, frame, sizeof(frame));
        assert(vp_stream_next(&s, &out, &size) == 0 && out == buffer && size == 6);
        assert(out[5] == 0x42 && allocations == warm);
    }
    uint8_t changed[sizeof(cfg)];
    memcpy(changed, cfg, sizeof(cfg));
    changed[9] = 1;
    record(pair[1], 1, changed, sizeof(changed));
    assert(vp_stream_next(&s, &out, &size) == -1 && !out && allocations == warm);
    vp_stream_close(&s);
    close(pair[1]);
    /* Replay follows the same borrowed-buffer contract, with NAL expansion. */
    char path[] = "/tmp/vp-buffer-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(write(fd, "APV1\0\0\0\0", 8) == 8);
    uint8_t short_cfg[sizeof(cfg)];
    memcpy(short_cfg, cfg, sizeof(cfg));
    short_cfg[4] = 0xfc;
    record(fd, 1, short_cfg, sizeof(short_cfg));
    const uint8_t short_frame[] = {2, 0x65, 0x11, 1, 0x61};
    record(fd, 0, short_frame, sizeof(short_frame));
    record(fd, 0, short_frame, sizeof(short_frame));
    close(fd);
    assert(!vp_stream_open(&s, path));
    assert(vp_stream_next(&s, &out, &size) == 1);
    buffer = out;
    warm = allocations;
    for (unsigned i = 0; i < 2; ++i) {
        assert(vp_stream_next(&s, &out, &size) == 0 && out == buffer && size == 11);
        assert(!memcmp(out, "\0\0\0\1\x65\x11\0\0\0\1\x61", 11));
        assert(allocations == warm);
    }
    assert(vp_stream_next(&s, &out, &size) == 2 && !out);
    vp_stream_close(&s);
    assert(!vp_stream_open(&s, path));
    allocation_fail = 1;
    assert(vp_stream_next(&s, &out, &size) == -1 && !out);
    allocation_fail = 0;
    vp_stream_close(&s);
    unlink(path);
    /* Public inherited-fd constructor consumes fd, enables readiness, and
     * rejects unrelated descriptors without falling back to an endpoint. */
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!vp_stream_from_fd(&s, pair[0]));
    assert((fcntl(s.fd, F_GETFL, 0) & O_NONBLOCK) && (fcntl(s.fd, F_GETFD, 0) & FD_CLOEXEC));
    assert(!s.ready_sent && !s.view_supported);
    assert(vp_stream_next(&s, &out, &size) == 3);
    char ready;
    assert(read(pair[1], &ready, 1) == 1 && ready == 'R');
    vp_stream_close(&s);
    assert(read(pair[1], &ready, 1) == 0);
    close(pair[1]);
    assert(!pipe(pair));
    assert(vp_stream_from_fd(&s, pair[0]) == -1);
    assert(fcntl(pair[0], F_GETFD, 0) == -1 && errno == EBADF);
    close(pair[1]);
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    assert(vp_stream_from_fd(&s, pair[0]) == -1);
    close(pair[1]);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    allocation_fail = 1;
    assert(vp_stream_from_fd(&s, pair[0]) == -1);
    allocation_fail = 0;
    assert(fcntl(pair[0], F_GETFD, 0) == -1 && errno == EBADF);
    close(pair[1]);
    puts("Media buffers: fragmented input, config/deferred frame, zero steady-state allocations, "
         "replay expansion, EOF and allocation failure passed");
}
