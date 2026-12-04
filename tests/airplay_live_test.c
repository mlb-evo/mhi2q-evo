#include "../src/carplay_video_service/apv_stream.h"
#include "../src/carplay_video_decoder/media.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <poll.h>
#include <sys/socket.h>
#include <errno.h>
static void request_idr(void *p, int mode) {
    int fd = *(int *)p;
    char byte = mode < 0 ? 'K' : mode == 2 ? 'C' : mode ? 'S' : 'F';
    assert(write(fd, &byte, 1) == 1);
}

static int next(VPStream *s) {
    for (unsigned i = 0; i < 2000; ++i) {
        uint8_t *p = NULL;
        size_t n = 0;
        int r = vp_stream_next(s, &p, &n);
        if (r != 3) {
            if (r == 0 || r == 1) {
                assert(n >= 5 && !memcmp(p, "\0\0\0\1", 4));
            }
            return r;
        }
        usleep(1000);
    }
    return -9;
}
int main(int argc, char **argv) {
    char endpoint[100];
    snprintf(endpoint, sizeof(endpoint), "/tmp/apalt-test-%ld.endpoint", (long)getpid());
    int requests[2];
    assert(!pipe(requests));
    VSAPVStream *l = vs_apv_stream_open(request_idr, &requests[1]);
    assert(l);
    const uint8_t cfg[] = {1, 66, 0, 30, 255, 225, 0, 2, 0x67, 0, 1, 0, 2, 0x68, 0};
    const uint8_t p[] = {0, 0, 0, 2, 0x41, 0}, idr[] = {0, 0, 0, 2, 0x65, 0};
    vs_apv_stream_set_config(l, cfg, sizeof(cfg));
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    vs_apv_stream_send_frame(l, idr, sizeof(idr), 1);
    VPStream s;
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!vs_apv_stream_attach_decoder(l, pair[0]));
    assert(!vp_stream_from_fd(&s, pair[1]));
    s.view_supported = 1;
    struct pollfd request_poll = {requests[0], POLLIN, 0};
    assert(poll(&request_poll, 1, 150) == 0); /* no IDR before decoder readiness */
    uint8_t *initial = NULL;
    size_t initial_size = 0;
    assert(vp_stream_next(&s, &initial, &initial_size) == 3);
    assert(poll(&request_poll, 1, 1500) == 1);
    char request;
    assert(read(requests[0], &request, 1) == 1 && request == 'K');
    uint8_t *pending = NULL;
    size_t pending_size = 0;
    assert(vp_stream_next(&s, &pending, &pending_size) == 3); /* pre-connect IDR not cached */
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    assert(vp_stream_next(&s, &pending, &pending_size) == 3); /* wait for fresh IDR */
    vs_apv_stream_set_config(l, cfg, sizeof(cfg));
    vs_apv_stream_set_config(l, cfg, sizeof(cfg));
    vs_apv_stream_send_frame(l, idr, sizeof(idr), 1);
    assert(next(&s) == 1);
    assert(next(&s) == 0);
    assert(s.view_supported);
    assert(!vp_stream_view(&s, 1));
    assert(poll(&request_poll, 1, 1500) == 1);
    assert(read(requests[0], &request, 1) == 1 && request == 'S');
    assert(!vp_stream_view(&s, 1));
    assert(!vp_stream_view(&s, -1));
    assert(poll(&request_poll, 1, 150) == 0);
    assert(!vp_stream_view(&s, 0));
    assert(poll(&request_poll, 1, 1500) == 1);
    assert(read(requests[0], &request, 1) == 1 && request == 'F');
    s.view_supported = 0;
    assert(!vp_stream_view(&s, 1));
    assert(poll(&request_poll, 1, 150) == 0);
    s.view_supported = 1;
    assert(!vp_stream_view(&s, 2));
    assert(poll(&request_poll, 1, 1500) == 1);
    assert(read(requests[0], &request, 1) == 1 && request == 'C');
    assert(!vp_stream_view(&s, 2));
    assert(poll(&request_poll, 1, 150) == 0);
    uint8_t with_metadata[sizeof(cfg) + 4];
    memcpy(with_metadata, cfg, sizeof(cfg));
    memset(with_metadata + sizeof(cfg), 0x22, 4);
    vs_apv_stream_set_config(l, with_metadata, sizeof(with_metadata));
    vs_apv_stream_send_frame(l, idr, sizeof(idr), 1);
    assert(next(&s) == 0); /* same SPS/PPS despite metadata */
    uint8_t *out = NULL;
    size_t size;
    assert(vp_stream_next(&s, &out, &size) == 3); /* P frame before IDR omitted */
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    assert(next(&s) == 0);
    /* Repeated SPS/PPS, including changing opaque metadata, must not make
     * an uninterrupted stream wait for another IDR. Exercise real sockets. */
    for (unsigned cycle = 0; cycle < 6; ++cycle) {
        assert(!vp_stream_view(&s, (int)((cycle + 1) & 1)));
        assert(poll(&request_poll, 1, 1500) == 1);
        assert(read(requests[0], &request, 1) == 1 && request == (((cycle + 1) & 1) ? 'S' : 'F'));
        with_metadata[sizeof(cfg)] = (uint8_t)cycle;
        unsigned area = cycle & 1 ? 1440 : 600;
        vs_apv_stream_set_view_width(l, area);
        vs_apv_stream_set_config(l, with_metadata, sizeof(with_metadata));
        vs_apv_stream_send_frame(l, p, sizeof(p), 0);
        assert(next(&s) == 0);
        assert(s.area_width == area);             /* Repeated SPS does not swallow area. */
        assert(poll(&request_poll, 1, 150) == 0); /* No forceKeyFrame round trip. */
    }
    /* Geometry is captured when queued, not read from the newest config. */
    vs_apv_stream_set_view_width(l, 600);
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    vs_apv_stream_set_view_width(l, 1440);
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    assert(next(&s) == 0 && s.area_width == 600);
    assert(next(&s) == 0 && s.area_width == 1440);
    vs_apv_stream_set_view_width(l, 0);
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    assert(next(&s) == 0 && !s.area_width);
    vs_apv_stream_set_view_width(l, 600);
    /* Reconnect loses decoder reference state even with identical SPS/PPS.
     * Repeated configs must never clear that gate or replenish retry budget. */
    vp_stream_close(&s);
    usleep(200000);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!vs_apv_stream_attach_decoder(l, pair[0]));
    assert(!vp_stream_from_fd(&s, pair[1]));
    s.view_supported = 1;
    assert(vp_stream_next(&s, &out, &size) == 3);
    assert(poll(&request_poll, 1, 1500) == 1);
    assert(read(requests[0], &request, 1) == 1 && request == 'K');
    for (unsigned retry = 0; retry < 2; ++retry) {
        vs_apv_stream_set_config(l, cfg, sizeof(cfg));
        vs_apv_stream_send_frame(l, p, sizeof(p), 0);
        assert(poll(&request_poll, 1, 1500) == 1);
        assert(read(requests[0], &request, 1) == 1 && request == 'K');
    }
    vs_apv_stream_set_config(l, cfg, sizeof(cfg));
    assert(poll(&request_poll, 1, 1200) == 0);
    for (unsigned drain = 0; drain < 20; ++drain) {
        assert(vp_stream_next(&s, &out, &size) == 3);
        usleep(1000);
    }
    vs_apv_stream_send_frame(l, idr, sizeof(idr), 1);
    assert(next(&s) == 1);
    assert(next(&s) == 0);
    assert(s.area_width == 600); /* Deferred first frame and reconnect. */
    vs_apv_stream_send_frame(l, p, sizeof(p), 0);
    assert(next(&s) == 0);
    puts("Live repeated AVC: six changes pass P frames; reconnect retains IDR gate and bounded "
         "retries");
    uint8_t changed_cfg[sizeof(cfg)];
    memcpy(changed_cfg, cfg, sizeof(cfg));
    changed_cfg[9] = 1;
    vs_apv_stream_set_config(l, changed_cfg, sizeof(changed_cfg));
    assert(next(&s) == -1); /* actual SPS change requires a decoder restart */
    /* Slow/abandoned reader cannot block producer or teardown. */
    uint8_t *large = calloc(1, 1024 * 1024);
    assert(large);
    for (unsigned i = 0; i < 100; ++i) {
        vs_apv_stream_send_frame(l, large, 1024 * 1024, 1);
    }
    free(large);
    /* Overflow closes the active stream, rather than hiding lost P frames. */
    int ended = 0;
    uint8_t discard[65536];
    for (unsigned tries = 0; tries < 3000 && !ended; ++tries) {
        ssize_t n = recv(s.fd, discard, sizeof(discard), 0);
        if (!n || (n < 0 && errno == ECONNRESET)) {
            ended = 1;
        } else if (n < 0) {
            assert(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
            usleep(1000);
        }
    }
    assert(ended);
    vp_stream_close(&s);
    vs_apv_stream_close(l);
    close(requests[0]);
    close(requests[1]);
    assert(access(endpoint, F_OK));
    FILE *bad = fopen(endpoint, "w");
    assert(bad);
    fputs("tcp:192.168.1.2:6100", bad);
    fclose(bad);
    assert(vp_stream_live(&s, endpoint) < 0);
    bad = fopen(endpoint, "w");
    assert(bad);
    fputs("tcp:127.0.0.1:65536", bad);
    fclose(bad);
    assert(vp_stream_live(&s, endpoint) < 0);
    unlink(endpoint);
    if (argc == 2) {
        assert(!vp_stream_open(&s, argv[1]));
        unsigned frames = 0, configs = 0;
        int r;
        while ((r = vp_stream_next(&s, &out, &size)) != 2) {
            assert(r == 0 || r == 1);
            if (r == 0) {
                ++frames;
            } else {
                ++configs;
            }
        }
        assert(frames == 180 && configs == 1);
        vp_stream_close(&s);
    }
    puts("Live APV: config/IDR gate, delivery, bounded backpressure, teardown; YUV bounds; media "
         "parser passed");
}
