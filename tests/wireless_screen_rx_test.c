#include "../src/carplay_video_service/main_video/screen_parser.h"
#include "../src/carplay_video_decoder/media.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Actual media parser linked below; no OMX, socket or graphics initialization. */
int vp_log(const char *format, ...) {
    (void)format;
    return 0;
}
struct sink {
    unsigned char bytes[8192];
    size_t n;
    int reject;
    unsigned calls, reject_at;
};
static int collect(void *ctx, const unsigned char *p, size_t n) {
    struct sink *s = ctx;
    s->calls++;
    if ((s->reject_at && s->calls == s->reject_at) || s->reject || n > sizeof(s->bytes) - s->n)
        return 0;
    memcpy(s->bytes + s->n, p, n);
    s->n += n;
    return 1;
}
static void init(struct wsr_stream *s, struct sink *out) {
    unsigned char key[32];
    unsigned i;
    for (i = 0; i < 32; i++)
        key[i] = (unsigned char)i;
    memset(out, 0, sizeof(*out));
    assert(wsr_init(s, key, UINT64_MAX, collect, out));
}
int main(int argc, char **argv) {
    unsigned char wire[4096], *result;
    size_t n, split, i, size, config_end;
    struct wsr_stream s;
    struct sink out, expected;
    VPStream vp;
    FILE *f;
    const unsigned char frames[] = {0, 0, 0, 1, 0x65, 1, 2, 0, 0, 0, 1, 0x41, 3};
    const unsigned char config[] = {0, 0, 0, 1, 0x67, 0x42, 0, 0x1e, 0, 0, 0, 1, 0x68, 0xce};
    assert(argc == 3);
    f = fopen(argv[1], "rb");
    assert(f);
    n = fread(wire, 1, sizeof(wire), f);
    assert(feof(f));
    fclose(f);
    assert(n > 256);
    config_end = 128 + wire[0];
    init(&s, &expected);
    assert(wsr_feed(&s, wire, n));
    assert(wsr_finish(&s));
    /* Every possible two-chunk split plus byte-at-a-time feeding. */
    for (split = 0; split <= n; split++) {
        init(&s, &out);
        assert(wsr_feed(&s, wire, split));
        assert(wsr_feed(&s, wire + split, n - split));
        assert(wsr_finish(&s));
        assert(out.n == expected.n && !memcmp(out.bytes, expected.bytes, out.n));
    }
    init(&s, &out);
    for (i = 0; i < n; i++)
        assert(wsr_feed(&s, wire + i, 1));
    assert(wsr_finish(&s));
    f = fopen(argv[2], "wb");
    assert(f);
    assert(fwrite(out.bytes, 1, out.n, f) == out.n);
    fclose(f);
    assert(!vp_stream_open(&vp, argv[2]));
    assert(vp_stream_next(&vp, &result, &size) == 1 && size == sizeof(config) &&
           !memcmp(result, config, size));
    for (i = 0; i < 2; i++)
        assert(vp_stream_next(&vp, &result, &size) == 0 && size == sizeof(frames) &&
               !memcmp(result, frames, size));
    assert(vp_stream_next(&vp, &result, &size) == 2);
    vp_stream_close(&vp);
    /* Duplicate config is coalesced; frame nonce must not be reset by it. */
    init(&s, &out);
    assert(wsr_feed(&s, wire, config_end));
    assert(wsr_feed(&s, wire, config_end));
    assert(wsr_feed(&s, wire + config_end, n - config_end));
    assert(wsr_finish(&s));
    assert(out.n == expected.n && !memcmp(out.bytes, expected.bytes, out.n));
    /* Literal wire opcodes and lengths, independent of implementation constants.
     * Insert before config, before IDR, and between authenticated nonce0/1.
     * Every split must produce identical APV1 and preserve crypto state. */
    {
        const unsigned kinds[] = {2, 4, 5};
        unsigned kind_index, empty;
        for (kind_index = 0; kind_index < 3; kind_index++) {
            for (empty = 0; empty < (kinds[kind_index] == 5 ? 1u : 2u); empty++) {
                unsigned char keepalive[128 + 194] = {194, 0, 0, 0, 5};
                unsigned char combined[8192];
                size_t positions[3] = {0, config_end, config_end + 128 + wire[config_end]};
                size_t keepalive_n = empty ? 128 : sizeof(keepalive);
                size_t pos, total = n + keepalive_n, cut;
                keepalive[4] = (unsigned char)kinds[kind_index];
                keepalive[0] = empty ? 0 : 194;
                memcpy(keepalive + 128, "bplist00", 8); /* Synthetic opaque body. */
                for (pos = 0; pos < 3; pos++) {
                    size_t at = positions[pos];
                    memcpy(combined, wire, at);
                    memcpy(combined + at, keepalive, keepalive_n);
                    memcpy(combined + at + keepalive_n, wire + at, n - at);
                    for (cut = 0; cut <= total; cut++) {
                        init(&s, &out);
                        assert(wsr_feed(&s, combined, cut));
                        assert(wsr_feed(&s, combined + cut, total - cut));
                        assert(s.messages == 4 && s.codec.counter == 2 && s.idr_started == 1);
                        assert(s.config_n == config_end - 128);
                        assert(out.n == expected.n && !memcmp(out.bytes, expected.bytes, out.n));
                        assert(wsr_finish(&s));
                    }
                    init(&s, &out);
                    for (cut = 0; cut < total; cut++)
                        assert(wsr_feed(&s, combined + cut, 1));
                    assert(s.codec.counter == 2 && s.messages == 4);
                    assert(out.n == expected.n && !memcmp(out.bytes, expected.bytes, out.n));
                    assert(wsr_finish(&s));
                }
                /* Metadata alone must not initialize config, IDR, APV1 or nonce. */
                init(&s, &out);
                assert(wsr_feed(&s, keepalive, keepalive_n));
                assert(s.messages == 1 && s.codec.counter == 0 && !s.idr_started);
                assert(!s.width && !s.config && !s.started && !s.skipped && out.n == 0);
                assert(wsr_finish(&s));
                /* Incomplete metadata remains a truncation, never a completed record. */
                for (cut = 1; cut < keepalive_n; cut++) {
                    init(&s, &out);
                    assert(wsr_feed(&s, wire, positions[2]));
                    assert(wsr_feed(&s, keepalive, cut));
                    assert(s.codec.counter == 1 && s.messages == 2);
                    assert(!wsr_finish(&s));
                    assert(s.failure.error == WSR_TRUNCATED_EOF && s.failure.message_index == 2);
                    assert(s.failure.header_bytes == (cut < 128 ? cut : 128));
                    assert(s.failure.body_bytes == (cut > 128 ? cut - 128 : 0));
                    assert(!s.codec.active);
                }
                /* Literal 8MiB+1 is rejected before allocation, for every supported control opcode.
                 */
                keepalive[0] = 1;
                keepalive[2] = 0x80;
                init(&s, &out);
                assert(!wsr_feed(&s, keepalive, 128));
                assert(s.failure.error == WSR_HEADER_LENGTH && s.failure.kind == kinds[kind_index]);
                assert(s.failure.body_length == 8388609 && s.failure.body_bytes == 0);
                keepalive[0] = keepalive[2] = 0;
                init(&s, &out);
                if (kinds[kind_index] == 5) {
                    assert(!wsr_feed(&s, keepalive, 128));
                    assert(s.failure.error == WSR_HEADER_LENGTH); /* Type5 stays nonempty. */
                } else {
                    assert(wsr_feed(&s, keepalive, 128));
                    assert(s.messages == 1 && s.codec.counter == 0 && out.n == 0);
                    assert(wsr_finish(&s));
                }
            }
        }
    }
    /* EOF at any incomplete header/body is an error. */
    for (i = 1; i < config_end; i++) {
        init(&s, &out);
        assert(wsr_feed(&s, wire, i));
        assert(!wsr_finish(&s));
        assert(s.failure.error == WSR_TRUNCATED_EOF &&
               s.failure.header_bytes == (i < CV_FRAME_HEADER_BYTES ? i : CV_FRAME_HEADER_BYTES));
        assert(s.failure.body_bytes == (i > CV_FRAME_HEADER_BYTES ? i - CV_FRAME_HEADER_BYTES : 0));
        wsr_close(&s);
        assert(s.failure.error == WSR_TRUNCATED_EOF);
    }
    init(&s, &out);
    assert(wsr_feed(&s, wire, n - 1));
    assert(!wsr_finish(&s));
    assert(s.failure.error == WSR_TRUNCATED_EOF && s.failure.message_index == 2);
    assert(s.failure.body_bytes + 1 == s.failure.body_length);
    init(&s, &out);
    assert(!wsr_feed(&s, wire + config_end, n - config_end));
    assert(s.failure.error == WSR_MISSING_CONFIG);
    assert(!s.codec.active);
    init(&s, &out);
    out.reject = 1;
    assert(!wsr_feed(&s, wire, n));
    assert(s.failure.error == WSR_DELIVERY && s.failure.message_index == 0);
    assert(!s.codec.active);
    init(&s, &out);
    assert(wsr_feed(&s, wire, config_end));
    wire[config_end - 1] ^= 1;
    assert(!wsr_feed(&s, wire, config_end));
    assert(s.failure.error == WSR_CONFIG_CHANGED && s.failure.message_index == 1);
    wire[config_end - 1] ^= 1;
    init(&s, &out);
    wire[3] = 1;
    assert(!wsr_feed(&s, wire, 128));
    assert(s.failure.error == WSR_HEADER_LENGTH && s.failure.header_bytes == 128);
    wire[3] = 0;
    init(&s, &out);
    wire[4] = 3;
    assert(!wsr_feed(&s, wire, 128));
    assert(s.failure.error == WSR_HEADER_KIND && s.failure.kind_valid && s.failure.kind == 3);
    assert(s.failure.body_bytes == 0 && !strcmp(wsr_error_name(s.failure.error), "header_kind"));
    wsr_close(&s);
    assert(s.failure.error == WSR_HEADER_KIND && s.failure.kind == 3);
    wire[4] = 1;
    init(&s, &out);
    wire[n - 1] ^= 1;
    assert(!wsr_feed(&s, wire, n));
    assert(s.failure.error == WSR_FRAME_VALIDATION && s.failure.message_index == 2);
    assert(s.failure.body_bytes == s.failure.body_length);
    assert(!s.codec.active);
    wire[n - 1] ^= 1;
    /* Failure after APV1 preamble/header, or while delivering a frame body,
     * must stop the stream rather than retrying a partial record. */
    for (i = 2; i <= 5; i++) {
        init(&s, &out);
        out.reject_at = (unsigned)i;
        assert(!wsr_feed(&s, wire, n));
        assert(!s.codec.active);
        assert(!wsr_feed(&s, wire, n));
    }
    /* avcC bounds/unsupported length width/empty parameter sets/trailing bytes. */
    {
        unsigned width;
        unsigned char cfg[64];
        size_t cn = wire[0];
        assert(cn < sizeof(cfg));
        memcpy(cfg, wire + 128, cn);
        assert(wsr_avcc(cfg, cn, &width));
        {
            unsigned char box[80] = {0};
            box[3] = (unsigned char)(cn + 8);
            memcpy(box + 4, "avcC", 4);
            memcpy(box + 8, cfg, cn);
            assert(wsr_avcc(box, cn + 8, &width));
            box[3]--;
            assert(!wsr_avcc(box, cn + 8, &width));
        }

        for (i = 0; i < cn; i++)
            assert(!wsr_avcc(cfg, i, &width));
        cfg[4] = 0xfe;
        assert(!wsr_avcc(cfg, cn, &width));
        memcpy(cfg, wire + 128, cn);
        cfg[5] = 0xe0;
        assert(!wsr_avcc(cfg, cn, &width));
        memcpy(cfg, wire + 128, cn);
        cfg[cn] = 0;
        assert(!wsr_avcc(cfg, cn + 1, &width));
    }
    puts("Screen receive -> APV1 -> existing decoder parser: "
         "chunking/config/nonce/EOF/backpressure checks passed");
    return 0;
}
