#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/common/iap2/iap2_identity.h"
static size_t unhex(const char *hex, unsigned char *out) {
    unsigned n;
    size_t size = 0;
    while (*hex) {
        assert(sscanf(hex, "%2x", &n) == 1);
        out[size++] = (unsigned char)n;
        hex += 2;
    }
    return size;
}
int main(void) {
    struct iap2_identity_values v;
    unsigned char out[1024], source[1024], expected[1024], profile[1024];
    size_t n, en, pn, i;
    memset(&v, 0, sizeof(v));
    strcpy(v.name, "AP");
    strcpy(v.manufacturer, "Maker");
    strcpy(v.firmware, "FW");
    /* Independent MD5('abc') literal: adapter hashes raw bytes, not this text. */
    strcpy(v.serial, "900150983cd24fb0d6963f7d28e17f72");
    en = unhex("4040006b1d0100070000415000000900014d49423200000a00024d616b6572000025000339303031353"
               "039383363643234666230643639363366376432386531376637320000070004465700000a0005312e30"
               "2e30000007000c656e000007000d656e000007000d646500",
               expected);
    n = iap2_identity_encode_p5092(&v, source, sizeof(source));
    assert(n == en && !memcmp(source, expected, n));
    pn = unhex("404000131d0100040006000400070005000800", profile);
    assert(iap2_identity_merge(source, n, profile, pn, out, sizeof(out)) == n + pn - 6);
    assert(!memcmp(out + 6, source + 6, n - 6));
    assert(!memcmp(out + n, profile + 6, pn - 6));
    /* Historical source strings in the capabilities template must be rejected. */
    assert(!iap2_identity_merge(source, n, source, n, out, sizeof(out)));
    for (i = 0; i < sizeof(out); ++i)
        assert(!out[i]);
    for (i = 0; i < n; ++i)
        assert(!iap2_identity_merge(source, i, profile, pn, out, sizeof(out)));
    for (i = 0; i < pn; ++i)
        assert(!iap2_identity_merge(source, n, profile, i, out, sizeof(out)));
    assert(!iap2_identity_merge(source, n, profile, pn, out, n));
    /* Missing/duplicated fields, bad termination and invalid digest. */
    source[n - 4] = IAP2_ID_CURRENT_LANGUAGE;
    assert(!iap2_identity_merge(source, n, profile, pn, out, sizeof(out)));
    source[n - 4] = IAP2_ID_SUPPORTED_LANGUAGE;
    source[n - 1] = 'x';
    assert(!iap2_identity_merge(source, n, profile, pn, out, sizeof(out)));
    v.serial[0] = 'A';
    assert(!iap2_identity_encode_p5092(&v, out, sizeof(out)));
    v.serial[0] = '9';
    memset(v.name, 'X', sizeof(v.name));
    assert(!iap2_identity_encode_p5092(&v, out, sizeof(out)));
    memset(&v, 0, sizeof(v));
    assert(!iap2_identity_encode_p5092(&v, out, sizeof(out)));
    /* Captured stock EA/location group vector followed by the 86-byte
     * RouteGuidanceDisplayComponent (0x001e) the retired dio_manager hook
     * advertised; exact/short buffers and canary. */
    en = unhex(
        "0021000a000500000100130001636f6d2e617564692e65786c61700000050002000029000a0005000002"
        "001b0001636f6d2e617564692e636172706c61792e65786c61700000050002000027000a000500000300"
        "190001636f6d2e766f6c6b73776167656e2e65786c61700000050002000036000a000500000400280001"
        "636f6d2e767761672e696e666f7461696e6d656e742e636172706c61792e65786c617000000500020000"
        "2d00160006000000010017000143696e656d6f475053436f6d706f6e656e7400000400110004001200040014"
        "0056001e00060000001000220001526f75746547756964616e6365446973706c6179436f6d706f6e656e74"
        "00000600020100000600030100000600040100000600050100000600060006000600070100000600080006",
        expected);
    memset(out, 0xa5, sizeof(out));
    assert(iap2_identity_application_components(out, en) == en);
    assert(!memcmp(out, expected, en) && out[en] == 0xa5);
    for (i = 0; i < en; ++i) {
        memset(out, 0xa5, sizeof(out));
        assert(!iap2_identity_application_components(out, i));
        assert(out[i] == 0xa5);
    }
    assert(!iap2_identity_application_components(NULL, en));
    puts("iap2 identity source/merge and common EA/location/route guidance passed");
    return 0;
}
