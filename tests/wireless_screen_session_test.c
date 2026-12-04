#include "../src/carplay_video_service/main_video/session.h"
#include "../src/carplay_video_decoder/media.h"
#include <assert.h>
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
static void start(struct wss_session *s, int *net, int *decoder, size_t capacity) {
    int a[2], b[2];
    unsigned char shared[32];
    unsigned i;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, a));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, b));
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    assert(wss_init(s, a[0], b[0], shared, UINT64_MAX, capacity, 0));
    *net = a[1];
    *decoder = b[1];
}
static void cleaned(const struct wss_session *s) {
    VSScreenAEAD zero;
    memset(&zero, 0, sizeof(zero));
    assert(s->network < 0 && s->live.fd < 0 && !s->live.queue && !s->rx.body && !s->rx.plain &&
           !s->rx.config);
    assert(!memcmp(&s->rx.codec, &zero, sizeof(zero)));
}
int main(int argc, char **argv) {
    unsigned char wire[4096], *out;
    size_t n, size;
    FILE *f;
    struct wss_session s;
    int net, decoder;
    VPStream vp;
    assert(argc == 3);
    f = fopen(argv[1], "rb");
    assert(f);
    n = fread(wire, 1, sizeof(wire), f);
    assert(feof(f));
    fclose(f);
    start(&s, &net, &decoder, 8192);
    assert(!vp_stream_from_fd(&vp, decoder));
    assert(vp_stream_next(&vp, &out, &size) == 3);
    assert(write(net, wire, n) == (ssize_t)n);
    assert(!shutdown(net, SHUT_WR));
    assert(wss_tick(&s, 1) == WSS_DONE);
    cleaned(&s);
    assert(vp_stream_next(&vp, &out, &size) == 3);
    assert(vp_stream_next(&vp, &out, &size) == 1);
    assert(vp_stream_next(&vp, &out, &size) == 0 && size == 13);
    assert(vp_stream_next(&vp, &out, &size) == 0 && size == 13);
    assert(vp_stream_next(&vp, &out, &size) == 2);
    vp_stream_close(&vp);
    close(net);
    /* A complete authenticated main IDR may remain static for a minute.
     * Decoder readiness, nonce/parser and EOF ownership still apply. */
    start(&s, &net, &decoder, 8192);
    s.allow_static_video = 1;
    assert(!vp_stream_from_fd(&vp, decoder));
    assert(vp_stream_next(&vp, &out, &size) == 3);
    assert(write(net, wire, n) == (ssize_t)n);
    assert(wss_tick(&s, 1) == WSS_RUNNING && s.rx.idr_started);
    assert(s.rx.frames == 2 && s.rx.idr_frames >= 1);
    assert(vp_stream_next(&vp, &out, &size) == 3);
    assert(vp_stream_next(&vp, &out, &size) == 1);
    assert(vp_stream_next(&vp, &out, &size) == 0);
    assert(vp_stream_next(&vp, &out, &size) == 0);
    assert(wss_tick(&s, 60001) == WSS_RUNNING && s.error == WSS_OK);
    assert(!shutdown(net, SHUT_WR));
    assert(wss_tick(&s, 60002) == WSS_DONE);
    vp_stream_close(&vp);
    close(net);
    /* EOF clears crypto immediately, even while decoder is not ready. */
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, n) == (ssize_t)n);
    shutdown(net, SHUT_WR);
    assert(wss_tick(&s, 1) == WSS_DRAINING && !s.rx.codec.active && s.live.used);
    assert(write(decoder, "R", 1) == 1);
    assert(wss_tick(&s, 2) == WSS_DONE);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, n - 1) == (ssize_t)n - 1);
    shutdown(net, SHUT_WR);
    assert(wss_tick(&s, 1) == WSS_FAILED && s.error == WSS_RECEIVE);
    assert(s.rx.failure.error == WSR_TRUNCATED_EOF && s.rx.failure.detected_at_ms == 1);
    assert(s.rx.failure.message_index == 2 &&
           s.rx.failure.body_bytes + 1 == s.rx.failure.body_length);
    wss_cancel(&s);
    assert(wss_tick(&s, 999) == WSS_FAILED && s.rx.failure.detected_at_ms == 1);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    close(decoder);
    assert(wss_tick(&s, 1) == WSS_FAILED && s.error == WSS_DECODER &&
           s.decoder_error == WSL_CLOSED);
    cleaned(&s);
    close(net);
    start(&s, &net, &decoder, 16);
    assert(write(net, wire, n) == (ssize_t)n);
    assert(wss_tick(&s, 1) == WSS_FAILED && s.error == WSS_DECODER &&
           s.decoder_error == WSL_OVERFLOW);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    wire[n - 1] ^= 1;
    assert(write(net, wire, n) == (ssize_t)n);
    wire[n - 1] ^= 1;
    assert(wss_tick(&s, 1) == WSS_FAILED && s.error == WSS_RECEIVE);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, 1) == 1);
    assert(wss_tick(&s, 1) == WSS_RUNNING);
    assert(write(net, wire + 1, 1) == 1);
    assert(wss_tick(&s, 1000) == WSS_RUNNING);
    assert(wss_tick(&s, 2001) == WSS_FAILED && s.error == WSS_PARTIAL);
    assert(!strcmp(wss_error_name(s.error), "partial_message_timeout"));
    assert(s.failure.header_bytes == 2 && s.failure.body_bytes == 0);
    assert(s.failure.last_data_ms == 1000 && s.failure.partial_age_ms == 2000);
    assert(s.failure.messages == 0 && !s.failure.kind_valid);
    cleaned(&s);
    close(net);
    close(decoder);
    /* A body stall retains its last byte gap without retaining plaintext/key state. */
    start(&s, &net, &decoder, 8192);
    assert(write(decoder, "R", 1) == 1);
    assert(write(net, wire, n - 1) == (ssize_t)n - 1);
    assert(wss_tick(&s, 1) == WSS_RUNNING);
    assert(wss_tick(&s, 2001) == WSS_FAILED && s.error == WSS_PARTIAL);
    assert(s.failure.messages == 2 && s.failure.kind_valid && s.failure.kind == 0);
    assert(s.failure.header_bytes == 128 && s.failure.body_bytes + 1 == s.failure.body_length);
    assert(s.failure.last_data_ms == 1 && s.failure.partial_age_ms == 2000);
    wss_cancel(&s);
    assert(s.failure.messages == 2 && s.failure.body_bytes + 1 == s.failure.body_length);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    assert(write(decoder, "R", 1) == 1);
    assert(wss_tick(&s, 5000) == WSS_FAILED && s.decoder_error == WSL_READY_TIMEOUT);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    assert(write(decoder, "R", 1) == 1);
    assert(wss_tick(&s, 1) == WSS_RUNNING);
    assert(wss_tick(&s, 5000) == WSS_FAILED && s.error == WSS_IDLE);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    assert(wss_tick(&s, 10) == WSS_RUNNING);
    assert(wss_tick(&s, 9) == WSS_FAILED && s.error == WSS_CLOCK);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    wss_cancel(&s);
    cleaned(&s);
    assert(s.error == WSS_CANCELLED);
    wss_cancel(&s);
    assert(wss_tick(&s, 999) == WSS_FAILED);
    cleaned(&s);
    close(net);
    close(decoder);
    /* Decoder timeout/staleness propagate to network and crypto too. */
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, n) == (ssize_t)n);
    shutdown(net, SHUT_WR);
    assert(wss_tick(&s, 1) == WSS_DRAINING);
    assert(wss_tick(&s, 5000) == WSS_FAILED && s.decoder_error == WSL_READY_TIMEOUT);
    cleaned(&s);
    close(net);
    close(decoder);
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, n) == (ssize_t)n);
    assert(wss_tick(&s, 1) == WSS_RUNNING);
    assert(write(decoder, "R", 1) == 1);
    assert(wss_tick(&s, 501) == WSS_RUNNING && s.live.ready && !s.live.used);
    /* Runtime expiry still closes network and erases the key epoch. */
    assert(wsl_sink(&s.live, wire, n));
    assert(wss_tick(&s, 1001) == WSS_FAILED && s.decoder_error == WSL_STALE);
    cleaned(&s);
    close(net);
    close(decoder);
    /* A slow startup must not replay stale compressed frames. The first
     * fresh P frame consumes its nonce, and only the next IDR reaches APV1. */
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, n) == (ssize_t)n);
    assert(wss_tick(&s, 1) == WSS_RUNNING && s.rx.idr_started);
    assert(!vp_stream_from_fd(&vp, decoder));
    assert(vp_stream_next(&vp, &out, &size) == 3); /* Sends decoder ready. */
    assert(wss_tick(&s, 1600) == WSS_RUNNING && s.startup_discarded_bytes && s.idr_wait);
    assert(vp_stream_next(&vp, &out, &size) == 3); /* Staged config. */
    assert(vp_stream_next(&vp, &out, &size) == 3); /* No old video. */
    unsigned char fresh[4096];
    f = fopen(argv[2], "rb");
    assert(f);
    size_t fresh_n = fread(fresh, 1, sizeof(fresh), f);
    assert(feof(f));
    fclose(f);
    assert(fresh_n > 0 && write(net, fresh, fresh_n) == (ssize_t)fresh_n);
    assert(wss_tick(&s, 1610) == WSS_RUNNING && !s.idr_wait && s.rx.skipped == 1);
    assert(vp_stream_next(&vp, &out, &size) == 1); /* Config before fresh IDR. */
    assert(vp_stream_next(&vp, &out, &size) == 0 && size == 13 && out[5] == 7);
    assert(vp_stream_next(&vp, &out, &size) == 3);
    wss_cancel(&s);
    cleaned(&s);
    vp_stream_close(&vp);
    close(net);
    /* Cancelling while draining must discard all pending records. */
    start(&s, &net, &decoder, 8192);
    assert(write(net, wire, n) == (ssize_t)n);
    shutdown(net, SHUT_WR);
    assert(wss_tick(&s, 1) == WSS_DRAINING);
    wss_cancel(&s);
    cleaned(&s);
    close(net);
    close(decoder);
    puts("Screen session: real live parser, network EOF/drain, key erasure, cross-layer failures, "
         "deadlines and cancellation passed");
    return 0;
}
