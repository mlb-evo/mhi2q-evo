/* Independent literal plaintext packages; no project encoder. */
#include "../src/carplay_manager/airplay/settings_packages.h"
#include <assert.h>
#include <string.h>
struct sink {
    unsigned char bytes[128];
    size_t used;
    unsigned reject;
};
static int output(void *owner, const unsigned char *p, size_t n) {
    struct sink *s = owner;
    if (s->reject || n > sizeof(s->bytes) - s->used) {
        return 0;
    }
    memcpy(s->bytes + s->used, p, n);
    s->used += n;
    return 1;
}
int main(void) {
    struct ap_settings_packages s;
    struct sink out = {0};
    const unsigned char packet[38] = {0,    0,    0,    38,   's',  'y',  'n',  'c',  0,    0,
                                      0,    0,    0,    0,    0,    0,    0x11, 0x22, 0x33, 0x44,
                                      0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10, 0,    0,
                                      0,    0,    's',  'e',  'c',  'r',  'e',  't'};
    const unsigned char expected[32] = {0,    0,    0,    32,   'r',  'p',  'l', 'y', 0, 0,    0,
                                        0,    0,    0,    0,    0,    0,    0,   0,   0, 0xfe, 0xdc,
                                        0xba, 0x98, 0x76, 0x54, 0x32, 0x10, 0,   0,   0, 0};
    for (size_t split = 1; split <= sizeof(packet); ++split) {
        ap_settings_packages_init(&s);
        out.used = 0;
        for (size_t at = 0; at < sizeof(packet);) {
            size_t n = sizeof(packet) - at;
            if (n > split) {
                n = split;
            }
            assert(ap_settings_packages_feed(&s, packet + at, n, output, &out));
            at += n;
            if (at < sizeof(packet)) {
                assert(!out.used && !ap_settings_packages_complete(&s));
            }
        }
        assert(ap_settings_packages_complete(&s) && s.packages == 1 && s.replies == 1);
        assert(out.used == sizeof(expected) && !memcmp(out.bytes, expected, sizeof(expected)));
    }
    /* The largest admitted body is consumed incrementally, without retention. */
    unsigned char header[32] = {0, 0x80, 0, 0, 's', 'y', 'n', 'c'}, body[4096] = {0};
    ap_settings_packages_init(&s);
    out.used = 0;
    assert(ap_settings_packages_feed(&s, header, sizeof(header), output, &out));
    for (size_t left = 8 * 1024 * 1024 - 32; left;) {
        size_t n = left < sizeof(body) ? left : sizeof(body);
        assert(!out.used && ap_settings_packages_feed(&s, body, n, output, &out));
        left -= n;
    }
    assert(ap_settings_packages_complete(&s) && s.packages == 1 && out.used == 32);
    const unsigned char invalid[][4] = {{0, 0, 0, 31}, {0, 0x80, 0, 1}, {0xff, 0xff, 0xff, 0xff}};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        ap_settings_packages_init(&s);
        out.used = 0;
        assert(!ap_settings_packages_feed(&s, invalid[i], 4, output, &out));
        assert(s.failed && !ap_settings_packages_complete(&s) && !out.used);
    }
    ap_settings_packages_init(&s);
    out.reject = 1;
    assert(!ap_settings_packages_feed(&s, packet, sizeof(packet), output, &out) && s.failed);
    return 0;
}
