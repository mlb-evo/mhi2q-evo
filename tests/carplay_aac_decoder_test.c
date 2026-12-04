#include "../src/carplay_audio_service/aac_decoder.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
int main(void) {
    FILE *units = fopen("tests/fixtures/wireless-media/aac-lc-48000-stereo.hex", "r");
    FILE *reference = fopen("tests/fixtures/wireless-media/ffmpeg-s16le.pcm", "rb");
    struct aac_decoder decoder = {0};
    char line[WAC_AAC_MAX_UNIT_BYTES * 2u + 2u];
    unsigned char unit[WAC_AAC_MAX_UNIT_BYTES + 1], pcm[WAC_PCM_MAX_BYTES],
        expected[WAC_PCM_MAX_BYTES];
    uint64_t squared = 0, values = 0;
    unsigned frames = 0;
    assert(units && reference && aac_decoder_open(&decoder));
    while (fgets(line, sizeof(line), units)) {
        size_t bytes = strcspn(line, "\n") / 2u;
        assert(bytes && bytes <= WAC_AAC_MAX_UNIT_BYTES);
        for (size_t i = 0; i < bytes; ++i) {
            char hex[3] = {line[2 * i], line[2 * i + 1], 0};
            unit[i] = (unsigned char)strtoul(hex, NULL, 16);
        }
        assert(aac_decoder_decode(&decoder, unit, bytes, pcm) == 1024);
        assert(fread(expected, 1, sizeof(expected), reference) == sizeof(expected));
        for (unsigned i = 0; i < WAC_PCM_MAX_BYTES; i += 2) {
            int a = (int16_t)((unsigned)pcm[i] | (unsigned)pcm[i + 1] << 8);
            int b = (int16_t)((unsigned)expected[i] | (unsigned)expected[i + 1] << 8);
            int difference = a - b;
            /* Independent floating-point FFmpeg versus fixed-point FDK.
             * No shifted/lag-searched comparison; identical frame alignment. */
            assert(abs(difference) <= 200);
            squared += (uint64_t)(difference * difference);
            ++values;
        }
        ++frames;
    }
    assert(frames == 13 && fgetc(reference) == EOF && squared / values < 256);
    aac_decoder_close(&decoder);
    /* Independent encoded fixture: omit valid access units, advance FDK's
     * own concealment, then resume without replacing the decoder handle. */
    rewind(units);
    assert(aac_decoder_open(&decoder));
    void *same_handle = decoder.handle;
    unsigned index = 0;
    while (fgets(line, sizeof(line), units)) {
        size_t bytes = strcspn(line, "\n") / 2u;
        for (size_t i = 0; i < bytes; ++i) {
            char hex[3] = {line[2 * i], line[2 * i + 1], 0};
            unit[i] = (unsigned char)strtoul(hex, NULL, 16);
        }
        if (index == 3 || index == 4)
            assert(aac_decoder_conceal(&decoder, pcm) == WAC_AAC_FRAME_SAMPLES);
        else
            assert(aac_decoder_decode(&decoder, unit, bytes, pcm) == WAC_AAC_FRAME_SAMPLES);
        assert(decoder.handle == same_handle);
        ++index;
    }
    assert(index == frames);
    /* Repeated losses also retain state; the next valid frame still decodes. */
    for (unsigned i = 0; i < 20; ++i)
        assert(aac_decoder_conceal(&decoder, pcm) == WAC_AAC_FRAME_SAMPLES &&
               decoder.handle == same_handle);
    assert(aac_decoder_decode(&decoder, unit, strcspn(line, "\n") / 2u, pcm) ==
           WAC_AAC_FRAME_SAMPLES);
    aac_decoder_close(&decoder);
    assert(!aac_decoder_conceal(&decoder, pcm));
    assert(!decoder.handle && !aac_decoder_decode(&decoder, unit, 1, pcm));
    assert(aac_decoder_open(&decoder));
    assert(!aac_decoder_decode(&decoder, unit, sizeof(unit), pcm));
    assert(!aac_decoder_decode(&decoder, unit, 0, pcm));
    memset(unit, 0xff, sizeof(unit));
    /* Before a valid frame establishes the output shape, malformed input
     * still has no usable PCM. */
    assert(!aac_decoder_decode(&decoder, unit, 10, pcm));
    aac_decoder_close(&decoder);
    assert(aac_decoder_open(&decoder));
    rewind(units);
    assert(fgets(line, sizeof(line), units));
    size_t first_bytes = strcspn(line, "\n") / 2u;
    for (size_t i = 0; i < first_bytes; ++i) {
        char hex[3] = {line[2 * i], line[2 * i + 1], 0};
        unit[i] = (unsigned char)strtoul(hex, NULL, 16);
    }
    assert(aac_decoder_decode(&decoder, unit, first_bytes, pcm) == WAC_AAC_FRAME_SAMPLES);
    memset(unit, 0xff, sizeof(unit));
    /* Literal malformed raw AAC: FDK reports a decode error with usable
     * substitute PCM. It must not kill the lane or count as a missing unit. */
    assert(aac_decoder_decode(&decoder, unit, 10, pcm) == WAC_AAC_FRAME_SAMPLES);
    assert(decoder.concealed_units == 1 && decoder.last_conceal_error);
    same_handle = decoder.handle;
    rewind(units);
    index = 0;
    while (fgets(line, sizeof(line), units)) {
        size_t bytes = strcspn(line, "\n") / 2u;
        for (size_t i = 0; i < bytes; ++i) {
            char hex[3] = {line[2 * i], line[2 * i + 1], 0};
            unit[i] = (unsigned char)strtoul(hex, NULL, 16);
        }
        assert(aac_decoder_decode(&decoder, unit, bytes, pcm) == WAC_AAC_FRAME_SAMPLES);
        assert(decoder.handle == same_handle && decoder.concealed_units == 1);
        ++index;
    }
    assert(index == frames);
    assert(aac_decoder_conceal(&decoder, pcm) == WAC_AAC_FRAME_SAMPLES);
    assert(decoder.concealed_units == 1);
    aac_decoder_close(&decoder);
    for (unsigned n = 1; n < 64; ++n) {
        assert(aac_decoder_open(&decoder));
        for (unsigned i = 0; i < n; ++i)
            unit[i] = (unsigned char)(n * 17 + i * 31);
        (void)aac_decoder_decode(&decoder, unit, n, pcm);
        aac_decoder_close(&decoder);
    }
    fclose(units);
    fclose(reference);
    puts("AAC: independent raw FFmpeg vector -> aligned S16LE, "
         "damaged-unit-resume/bounds/loss-conceal-resume PASS");
    return 0;
}
