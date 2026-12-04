#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/common/wireless_audio/wireless_audio_codec.h"
int main(int argc, char **argv) {
    unsigned char shared[32], packets[9][64], out[64], bad[64];
    size_t lengths[9];
    struct wac_stream s;
    struct wac_packet result;
    struct wac_format f;
    unsigned i;
    FILE *in;
    assert(argc == 2);
    in = fopen(argv[1], "rb");
    assert(in);
    for (i = 0; i < 9; i++) {
        unsigned char n;
        assert(fread(&n, 1, 1, in) == 1 && n <= 64);
        lengths[i] = n;
        assert(fread(packets[i], 1, n, in) == n);
    }
    assert(fgetc(in) == EOF);
    fclose(in);
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    assert(wac_format(16, &f) && f.rate == 16000 && f.channels == 1);
    assert(!wac_format(0x8010, &f) && !f.rate);
    assert(!wac_format(0x400000, &f));
    assert(wac_init(&s, shared, UINT64_MAX, 0x8000));
#define OPEN(i) wac_open(&s, packets[i], lengths[i], out, sizeof(out), &result)
    assert(OPEN(1) == WAC_OK && result.nonce == 1 && result.samples == 1);
    assert(!memcmp(out, "\x01\x02\x03\x04", 4));
    assert(OPEN(0) == WAC_OK);
    assert(OPEN(0) == WAC_REPLAY && !result.bytes && !out[0]);
    memcpy(bad, packets[2], lengths[2]);
    bad[4] ^= 1;
    assert(wac_open(&s, bad, lengths[2], out, sizeof(out), &result) == WAC_AUTH);
    assert(s.highest == 1 && !result.bytes && !out[0]);
    memcpy(bad, packets[2], lengths[2]);
    bad[16] ^= 1;
    assert(wac_open(&s, bad, lengths[2], out, sizeof(out), &result) == WAC_AUTH);
    assert(OPEN(2) == WAC_OK);
    assert(OPEN(5) == WAC_SOURCE && s.highest == 2);
    assert(OPEN(6) == WAC_ALIGNMENT && s.highest == 2);
    assert(OPEN(7) == WAC_OK);
    assert(OPEN(3) == WAC_OK && s.highest == 65);
    assert(OPEN(1) == WAC_REPLAY);
    assert(OPEN(4) == WAC_OK && s.highest == UINT64_MAX);
    assert(OPEN(0) == WAC_REPLAY);
    assert(OPEN(4) == WAC_REPLAY);
    wac_clear(&s);
    assert(!s.active && !s.key[0]);
    assert(OPEN(2) == WAC_ARGUMENT);
    assert(wac_init(&s, shared, UINT64_MAX, 0x8000));
    assert(OPEN(8) == WAC_PACKET);
    assert(wac_open(&s, packets[0], 12, out, 64, &result) == WAC_PACKET);
    assert(wac_open(&s, packets[0], lengths[0], out, 3, &result) == WAC_ARGUMENT);
    assert(wac_open(&s, packets[0], lengths[0], packets[0], 64, &result) == WAC_ARGUMENT);
    /* Sequence/PT are not authenticated by this wire mode. Replay remains nonce based. */
    memcpy(bad, packets[0], lengths[0]);
    bad[1] ^= 1;
    bad[2] ^= 1;
    assert(wac_open(&s, bad, lengths[0], out, 64, &result) == WAC_OK);
    assert(OPEN(0) == WAC_REPLAY);
    assert(wac_init(&s, shared, 1, 0x8000));
    assert(OPEN(0) == WAC_AUTH);
    assert(!wac_init(&s, shared, 1, 0x8010) && !s.active);
    assert(wac_init(&s, shared, UINT64_MAX, 0x800000));
    assert(s.wire_format.encoding == WAC_AAC_LC && !s.format.bits);
    const unsigned char literal_key[32] = {0x73, 0x8d, 0xba, 0xfe, 0xb6, 0xb5, 0x78, 0xa7,
                                           0x7b, 0x07, 0x32, 0x3a, 0xdc, 0xf0, 0x98, 0x67,
                                           0xec, 0x59, 0x21, 0xaa, 0xc0, 0x40, 0x31, 0xc4,
                                           0xd6, 0x41, 0x59, 0x74, 0xb6, 0xc5, 0xa8, 0x0c};
    assert(!memcmp(s.key, literal_key, sizeof(literal_key)));
    /* Literal independent AEAD vector with three payload bytes. Compressed
     * admission must not enforce PCM alignment or derive sample counts. */
    assert(OPEN(6) == WAC_OK && result.bytes == 3 && result.samples == 0);
    wac_clear(&s);
    puts("Audio codec: independent AEAD vectors, reorder/replay window, source, bounds, formats "
         "and authenticated metadata PASS");
    return 0;
}
