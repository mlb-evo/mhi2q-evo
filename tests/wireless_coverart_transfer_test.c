#include "../src/carplay_manager/coverart/coverart_transfer.h"
#include "../src/carplay_manager/coverart/jpeg_safety.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
static void feed(coverart_stream_t *s, const unsigned char *p, size_t n, size_t expected) {
    unsigned char *image = NULL;
    size_t bytes = 0;
    coverart_transfer_feed(s, 17, p, n, &image, &bytes);
    assert(bytes == expected);
    assert((image != NULL) == (expected != 0));
    free(image);
}
int main(void) {
    coverart_stream_t s = {0};
    /* Literal file/session payloads, independent of implementation constants.
     * JPEG contains EOI bytes in a metadata segment: completion is opcode only. */
    const unsigned char setup[] = {3, 4, 0, 0, 0, 0, 0, 0, 0, 10};
    const unsigned char first[] = {3, 0x80, 0xff};
    const unsigned char middle[] = {3, 0, 0xd8, 0xff, 0xe1, 0, 4, 0xff, 0xd9};
    const unsigned char last[] = {3, 0x40, 0xff, 0xd9};
    feed(&s, setup, sizeof(setup), 0);
    feed(&s, first, sizeof(first), 0);
    feed(&s, middle, sizeof(middle), 0);
    feed(&s, last, sizeof(last), 10);
    feed(&s, last, sizeof(last), 0); /* duplicate final chunk has no active transfer */
    /* PNG, unknown-length Setup, malformed typed Setup, non-artwork and limits. */
    const unsigned char unknown[] = {3, 4, 0, 0, 0, 0, 0, 0, 0, 0};
    const unsigned char png[] = {3, 0xc0, 137, 80, 78, 71, 13, 10, 26, 10};
    const unsigned char bad_type[] = {3, 4, 0, 0, 0, 0, 0, 0, 0, 8, 0};
    const unsigned char nonart[] = {3, 4, 0, 0, 0, 0, 0, 0, 0, 8, 0, 1};
    const unsigned char typed[] = {3, 4, 0, 0, 0, 0, 0, 0, 0, 8, 0, 2};
    const unsigned char too_large[] = {3, 4, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    feed(&s, unknown, sizeof(unknown), 0);
    feed(&s, png, sizeof(png), 8);
    feed(&s, bad_type, sizeof(bad_type), 0);
    feed(&s, png, sizeof(png), 0);
    feed(&s, nonart, sizeof(nonart), 0);
    feed(&s, png, sizeof(png), 0);
    feed(&s, typed, sizeof(typed), 0);
    feed(&s, png, sizeof(png), 8);
    feed(&s, too_large, sizeof(too_large), 0);
    feed(&s, png, sizeof(png), 0);
    coverart_transfer_reset(&s);
    /* Later completion of an older transfer cannot replace the newer cover. */
    unsigned char older[] = {1, 0x80, 137, 80, 78, 71, 13, 10, 26, 10};
    unsigned char newer[] = {2, 0xc0, 137, 80, 78, 71, 13, 10, 26, 10};
    const unsigned char older_last[] = {1, 0x40};
    feed(&s, older, sizeof(older), 0);
    feed(&s, newer, sizeof(newer), 8);
    feed(&s, older_last, sizeof(older_last), 0);
    /* At most four active files; oldest is evicted rather than unbounded allocation. */
    for (unsigned i = 0; i < 5; ++i) {
        older[0] = (unsigned char)i;
        feed(&s, older, sizeof(older), 0);
    }
    unsigned active = 0;
    for (unsigned i = 0; i < 256; ++i)
        active += s.files[i].started != 0;
    assert(active == 4 && !s.files[0].started);
    coverart_transfer_reset(&s);
    feed(&s, last, sizeof(last), 0);
    assert(coverart_image_dimensions_safe(4096, 2048, 4096, 8388608));
    assert(!coverart_image_dimensions_safe(4096, 2049, 4096, 8388608));
    assert(!coverart_image_dimensions_safe(0, 100, 4096, 8388608));
    /* Crafted EXIF offset UINT32_MAX and truncated entry: no overflow/out-of-bounds. */
    unsigned char exif[] = {255, 216, 255, 225, 0,  16, 'E', 'x', 'i', 'f',
                            0,   0,   'I', 'I', 42, 0,  255, 255, 255, 255};
    assert(!coverart_jpeg_orientation(exif, sizeof(exif)));
    for (size_t i = 0; i < sizeof(exif); ++i)
        assert(!coverart_jpeg_orientation(exif, i));
    puts("Cover art: literal file-transfer boundaries, PNG, setup/size limits, ordering/reset, "
         "EXIF PASS");
    return 0;
}
