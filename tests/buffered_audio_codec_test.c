#include "../src/common/wireless_audio/buffered_audio.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include "../src/common/async_log.h"
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    assert(argc == 2);
    assert(!cp_log_start(STDERR_FILENO, "BAP_CODEC_TEST"));
    unsigned char key[32], wire[BAP_RECORD_BYTES], plain[BAP_RECORD_BYTES];
    for (unsigned i = 0; i < sizeof(key); ++i) {
        key[i] = (unsigned char)i;
    }
    FILE *f = fopen(argv[1], "rb");
    assert(f);
    unsigned count = 0;
    for (;;) {
        unsigned char header[5];
        size_t got = fread(header, 1, sizeof(header), f);
        if (!got) {
            break;
        }
        assert(got == sizeof(header));
        unsigned n = (unsigned)bap_be(header + 1, 4);
        assert(n <= sizeof(wire) && fread(wire, 1, n, f) == n);
        struct bap_packet p;
        memset(plain, 0x42, sizeof(plain));
        int accepted = bap_open(key, wire, n, plain, &p);
        if (accepted != header[0]) {
            cp_log_printf("APAP vector %u: expected %u, got %d\n", count, header[0], accepted);
        }
        assert(accepted == header[0]);
        if (!count) {
            assert(p.sample == -1024 && p.sequence == 0xffffff && p.unit_bytes == 3);
            assert(!memcmp(p.unit, "\x01\x02\x03", 3));
            assert(p.trim_start == 48 && p.trim_end == 96);
        }
        ++count;
    }
    fclose(f);
    assert(count >= 15);
    /* Legacy buffered RTP: full 24-bit sequence, 32-bit timestamp, AAD-bound header. */
    char rtp_path[4096];
    assert(snprintf(rtp_path, sizeof(rtp_path), "%s.rtp", argv[1]) < (int)sizeof(rtp_path));
    f = fopen(rtp_path, "rb");
    assert(f);
    unsigned rtp_count = 0;
    for (;;) {
        unsigned char header[5];
        size_t got = fread(header, 1, sizeof(header), f);
        if (!got) {
            break;
        }
        assert(got == sizeof(header));
        unsigned n = (unsigned)bap_be(header + 1, 4);
        assert(n <= sizeof(wire) && fread(wire, 1, n, f) == n);
        struct bap_packet p;
        int accepted = bap_rtp_open(key, wire, n, plain, &p);
        assert(accepted == header[0]);
        if (!rtp_count) {
            assert(p.sequence == 0xfedcba && p.sample == 0x89abcdef && p.unit_bytes == 3);
            assert(!memcmp(p.unit, "\x01\x02\x03", 3));
        }
        if (rtp_count == 3) {
            assert(p.sequence == 0xfedcba && p.sample == 0x89abcdef && !p.unit_bytes);
        }
        ++rtp_count;
    }
    fclose(f);
    assert(rtp_count == 5);
    int64_t result;
    assert(bap_samples(-1, 1, &result) && result == -48000);
    assert(bap_samples(1024, 48000, &result) && result == 1024);
    assert(!bap_samples(INT64_MAX, 1, &result));
    assert(!bap_samples(INT64_MIN, 1, &result));
    assert(!bap_samples(1, 0, &result));
    assert(!bap_open(NULL, wire, 1, plain, NULL));
    const unsigned char cookie[] = {0x03, 0x80, 0x80, 0x80, 0x22, 0,    0,    0,    0x04, 0x80,
                                    0x80, 0x80, 0x14, 0x40, 0x14, 0,    0x18, 0,    0,    1,
                                    0xf4, 0,    0,    1,    0xf4, 0,    0x05, 0x80, 0x80, 0x80,
                                    2,    0x11, 0x90, 6,    0x80, 0x80, 0x80, 1,    2};
    assert(bap_aac_cookie(cookie, sizeof(cookie)));
    for (unsigned i = 0; i < sizeof(cookie); ++i) {
        assert(!bap_aac_cookie(cookie, i));
    }
    cp_log_puts(
        "APAP independent original-ChaCha vectors, legacy RTP vectors, TLV/cookie bounds and "
        "time overflow PASS");
    cp_log_stop();
    return 0;
}
