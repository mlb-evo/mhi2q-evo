#include "../src/carplay_video_service/main_video/geometry.h"
#include "../src/carplay_video_service/main_video/screen_parser.h"
#include "../src/carplay_video_service/main_video/session.h"
#include <sys/socket.h>
#include <unistd.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int sink(void *context, const unsigned char *p, size_t n) {
    size_t *size = context;
    (void)p;
    *size += n;
    return 1;
}
int main(int argc, char **argv) {
    unsigned char sps[4096], wire[4096], shared[32], copy[4096];
    size_t n, wn, i, used = 0, config_n;
    struct wsg_geometry g;
    struct wsr_stream rx;
    FILE *f;
    unsigned width;
    assert(argc == 3);
    f = fopen(argv[1], "rb");
    assert(f);
    n = fread(sps, 1, sizeof(sps), f);
    assert(feof(f));
    fclose(f);
    assert(wsg_sps(sps, n, &g) && g.width == 1440 && g.height == 456 && g.coded_height == 464 &&
           g.profile == 66);
    for (i = 0; i + 1 < n; i++)
        assert(!wsg_sps(sps, i, &g));
    memcpy(copy, sps, n);
    copy[1] = 110;
    assert(!wsg_sps(copy, n, &g));
    copy[1] = 66;
    copy[0] |= 0x80;
    assert(!wsg_sps(copy, n, &g));
    f = fopen(argv[2], "rb");
    assert(f);
    wn = fread(wire, 1, sizeof(wire), f);
    assert(feof(f));
    fclose(f);
    config_n = wire[0];
    assert(wsg_config(wire + 128, config_n, 1440, 456));
    assert(!wsg_config(wire + 128, config_n, 1920, 1080));
    memcpy(copy, wire + 128, config_n);
    memcpy(copy + config_n, "\2\0\0\0", 4);
    assert(wsr_avcc(copy, config_n + 4, &width));
    copy[config_n + 3] = 1;
    assert(!wsr_avcc(copy, config_n + 4, &width));
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    assert(wsr_init(&rx, shared, UINT64_MAX, sink, &used));
    rx.expected_width = 1440;
    rx.expected_height = 456;
    assert(wsr_feed(&rx, wire, wn));
    assert(rx.skipped == 1 && rx.idr_started && rx.codec.counter == 3 && rx.messages == 5);
    assert(used == 8 + 8 + config_n + 2 * (8 + 13));
    assert(wsr_finish(&rx));
    used = 0;
    assert(wsr_init(&rx, shared, UINT64_MAX, sink, &used));
    rx.expected_width = 1920;
    rx.expected_height = 1080;
    assert(!wsr_feed(&rx, wire, wn) && used == 0 && !rx.codec.active);
    {
        struct wss_session session;
        int a[2], b[2];
        size_t prefix = 128 + config_n + 128 + 29;
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, a) && !socketpair(AF_UNIX, SOCK_STREAM, 0, b));
        assert(wss_init(&session, a[0], b[0], shared, UINT64_MAX, 8192, 0));
        assert(write(b[1], "R", 1) == 1 && write(a[1], wire, prefix) == (ssize_t)prefix);
        assert(wss_tick(&session, 1) == WSS_RUNNING && session.idr_wait);
        assert(wss_tick(&session, 2001) == WSS_FAILED && session.error == WSS_IDR &&
               !session.rx.codec.active);
        close(a[1]);
        close(b[1]);
    }
    puts("SPS geometry/crop, mismatch rejection, known AVC suffix and IDR gating with "
         "uninterrupted AEAD counters passed");
    return 0;
}
