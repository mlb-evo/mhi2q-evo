#include "../src/common/iap2/iap2_control_codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define TEXT(s)                                                                                    \
    { (const unsigned char *)(s), sizeof(s) - 1 }
static struct iap2_control_endpoint fixture = {TEXT("LIVI"),
                                               TEXT("secret123"),
                                               TEXT("02:00:00:00:00:01"),
                                               TEXT("test-public-key"),
                                               TEXT("test-version"),
                                               {TEXT("192.0.2.1"), TEXT("2001:db8::1")},
                                               1,
                                               36,
                                               7000};
static void dump(const unsigned char *p, size_t n) {
    size_t i;
    assert(n);
    for (i = 0; i < n; i++)
        printf("%02x", p[i]);
    puts("");
}
int main(void) {
    unsigned char out[1024], space[768], invalid[] = {0xf0, 0x80, 0x80, 0x80};
    struct iap2_control_endpoint e = fixture;
    size_t n, i;
    n = iap2_control_encode(0x5703, &e, out, sizeof(out));
    dump(out, n);
    n = iap2_control_encode(0x4301, &e, out, sizeof(out));
    dump(out, n);
    e.address_count = 2;
    n = iap2_control_encode(0x4301, &e, out, sizeof(out));
    dump(out, n);
    for (i = 0; i < n; i++) {
        memset(out, 0xa5, sizeof(out));
        assert(!iap2_control_encode(0x4301, &e, out, i));
        if (i)
            assert(out[i - 1] == 0);
        assert(out[i] == 0xa5);
    }
    assert(iap2_control_encode(0x4301, &e, out, n) == n);
    e.port = 65536;
    assert(!iap2_control_encode(0x4301, &e, out, sizeof(out)));
    e = fixture;
    e.channel = 256;
    assert(!iap2_control_encode(0x5703, &e, out, sizeof(out)));
    e = fixture;
    e.address_count = 5;
    assert(!iap2_control_encode(0x4301, &e, out, sizeof(out)));
    e = fixture;
    {
        const char *bad[] = {"127.0.0.1", "0.0.0.0", "224.0.0.1",        "255.255.255.255", "::",
                             "::1",       "ff02::1", "::ffff:127.0.0.1", "not-an-ip"};
        for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
            e.addresses[0].data = (const unsigned char *)bad[i];
            e.addresses[0].size = strlen(bad[i]);
            assert(!iap2_control_encode(0x4301, &e, out, sizeof(out)));
        }
    }
    e = fixture;
    e.ssid.data = invalid;
    e.ssid.size = sizeof(invalid);
    assert(!iap2_control_encode(0x5703, &e, out, sizeof(out)));
    e = fixture;
    e.ssid.size = 33;
    assert(!iap2_control_encode(0x5703, &e, out, sizeof(out)));
    e = fixture;
    e.passphrase.size = 7;
    assert(!iap2_control_encode(0x5703, &e, out, sizeof(out)));
    assert(!iap2_control_encode(0x5703, NULL, out, sizeof(out)));
    assert(!iap2_control_encode(0, &fixture, out, sizeof(out)));
    memset(space, 'a', sizeof(space));
    e = fixture;
    e.ssid.data = e.passphrase.data = e.device_id.data = e.public_key.data = e.source_version.data =
        space;
    e.ssid.size = 32;
    e.passphrase.size = 63;
    e.device_id.size = e.public_key.size = 128;
    e.source_version.size = 64;
    e.address_count = 4;
    for (i = 0; i < 4; i++)
        e.addresses[i] = fixture.addresses[1];
    assert(iap2_control_encode(0x4301, &e, out, sizeof(out)) > 500);
    return 0;
}
