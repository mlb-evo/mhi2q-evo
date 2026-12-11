/* Independent Python cryptography wire vectors; synthetic keys only. */
#include "../src/carplay_manager/airplay/video_settings.h"
#include <assert.h>
#include <string.h>
#include <stdlib.h>
static const unsigned char input[] = {
    0x13, 0x00, 0x18, 0xb8, 0x42, 0x17, 0xde, 0x9f, 0xc8, 0xb2, 0x13, 0x61, 0x5c, 0x61, 0xaf,
    0x43, 0x4e, 0x27, 0xe9, 0x93, 0xc0, 0x97, 0xd1, 0x91, 0xb2, 0x67, 0x74, 0xc7, 0x72, 0x37,
    0x70, 0xbf, 0xe7, 0x31, 0xb5, 0x74, 0xb6, 0x13, 0x00, 0xdb, 0xa9, 0x2f, 0xe5, 0x2d, 0x5c,
    0xfb, 0x2a, 0x39, 0xb6, 0xae, 0x5c, 0x52, 0xe6, 0xfc, 0xe4, 0xb7, 0x18, 0x9f, 0xfd, 0xc7,
    0x41, 0xa8, 0xfe, 0xa2, 0xbf, 0x89, 0xb3, 0x42, 0x95, 0x98, 0x1d, 0xa7, 0xb7, 0x81};
static const unsigned char expected[] = {
    0x20, 0x00, 0x80, 0x63, 0x5f, 0xfc, 0x61, 0xf8, 0xbb, 0x64, 0x9a, 0x28, 0xf9,
    0xe1, 0xe5, 0x89, 0x4e, 0x1d, 0xc6, 0x69, 0xbb, 0xce, 0xd3, 0x93, 0x00, 0x41,
    0xb3, 0xe4, 0xf1, 0x39, 0x41, 0xb5, 0xb3, 0x16, 0x1d, 0xb3, 0xbc, 0x01, 0x5b,
    0x22, 0x7b, 0x9a, 0x4b, 0x4a, 0xe1, 0x30, 0xff, 0x91, 0xe5, 0xe3};

struct sink {
    unsigned char bytes[200];
    size_t used;
    unsigned reject;
};
static int output(void *owner, const unsigned char *p, size_t n) {
    struct sink *o = owner;
    if (o->reject || n > sizeof(o->bytes) - o->used) {
        return 0;
    }
    memcpy(o->bytes + o->used, p, n);
    o->used += n;
    return 1;
}
int main(void) {
    struct ap_video_settings *s = calloc(1, sizeof(*s));
    struct sink out = {0};
    unsigned char read[32], write[32];
    for (unsigned i = 0; i < 32; ++i) {
        read[i] = i;
        write[i] = i + 32;
    }
    for (unsigned split = 1; split <= sizeof(input); ++split) {
        out.used = 0;
        ap_video_settings_init(s, read, write);
        for (size_t at = 0; at < sizeof(input);) {
            size_t n = sizeof(input) - at;
            if (n > split) {
                n = split;
            }
            assert(ap_video_settings_feed(s, input + at, n, output, &out));
            at += n;
        }
        assert(ap_video_settings_complete(s) && s->packages.packages == 1 &&
               s->packages.replies == 1);
        assert(out.used == sizeof(expected) && !memcmp(out.bytes, expected, sizeof(expected)));
    }
    ap_video_settings_init(s, read, write);
    out.used = 0;
    assert(ap_video_settings_feed(s, input, sizeof(input) - 1, output, &out));
    assert(!ap_video_settings_complete(s) && out.used == 0);
    unsigned char bad[sizeof(input)];
    memcpy(bad, input, sizeof(bad));
    bad[20] ^= 1;
    ap_video_settings_init(s, read, write);
    assert(!ap_video_settings_feed(s, bad, sizeof(bad), output, &out));
    assert(s->failed && !ap_video_settings_complete(s) && !out.used);
    for (unsigned i = 0; i < 32; ++i) {
        assert(!s->cipher.read[i] && !s->cipher.write[i]);
    }
    ap_video_settings_init(s, read, write);
    out.reject = 1;
    assert(!ap_video_settings_feed(s, input, sizeof(input), output, &out));
    assert(s->failed);
    out.reject = 0;
    /* Invalid package sizes, including the complete unsigned high bit. */
    const unsigned sizes[] = {0, 31, 8 * 1024 * 1024 + 1, 0xffffffffu};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        struct ap_record_cipher peer;
        ap_record_init(&peer, write, read);
        unsigned char plain[32] = {0}, wire[50];
        size_t n;
        for (unsigned j = 0; j < 4; ++j) {
            plain[j] = (unsigned char)(sizes[i] >> (24 - 8 * j));
        }
        assert(ap_record_seal(&peer, plain, sizeof(plain), wire, sizeof(wire), &n));
        ap_video_settings_init(s, read, write);
        assert(!ap_video_settings_feed(s, wire, n, output, &out));
    }
    /* Unknown packages are consumed without an unsolicited reply. */
    struct ap_record_cipher peer;
    ap_record_init(&peer, write, read);
    unsigned char plain[64] = {0}, wire[82];
    size_t n;
    plain[3] = 32;
    memcpy(plain + 4, "rply", 4);
    plain[35] = 32;
    memcpy(plain + 36, "sync", 4);
    ap_video_settings_init(s, read, write);
    out.used = 0;
    assert(ap_record_seal(&peer, plain, sizeof(plain), wire, sizeof(wire), &n));
    assert(ap_video_settings_feed(s, wire, n, output, &out));
    assert(ap_video_settings_complete(s) && s->packages.packages == 2 && s->packages.replies == 1);
    ap_video_settings_init(s, read, write);
    s->cipher.rx_end = 1;
    assert(!ap_video_settings_feed(s, input, sizeof(input), output, &out));
    ap_video_settings_clear(s);
    free(s);
    return 0;
}
