#include "../src/carplay_video_service/screen_parser.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "airplay_alt_crypto_fixture.h"
int cp_log_module(const char *module, const char *format, ...) {
    (void)module;
    (void)format;
    return 1;
}
static const uint8_t avcc[] = {1, 66, 0, 30, 255, 225, 0, 2, 0x67, 0x42, 1, 0, 2, 0x68, 0x80};
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 1;
}
int main(void) {
    cp_aes_ctr_api api = {test_ctr_init, test_ctr_update, test_ctr_final, {0}, {0}};
    const uint8_t master[16] = {0};
    test_derive(master, 16, "AirPlayStreamKey77", 18, "AirPlayStreamIV77", 17, api.key, api.iv);
    const uint8_t expected_key[16] = {0xc8, 0xdc, 0xf6, 0xf6, 0x01, 0xd9, 0x52, 0x1f,
                                      0x06, 0xdb, 0x1e, 0xdd, 0x1a, 0x0d, 0x09, 0x1d};
    assert(!memcmp(api.key, expected_key, 16));
    VSVideoPipeline v;
    assert(!vs_video_pipeline_init(&v, &api));
    uint8_t header[128] = {0};
    header[4] = 1;
    uint8_t cfg[sizeof(avcc)];
    memcpy(cfg, avcc, sizeof(cfg));
    assert(!vs_video_pipeline_message(&v, header, cfg, sizeof(cfg)) && v.codec == 1 &&
           v.length_size == 4);
    const uint8_t plain[] = {0, 0, 0, 3, 0x65, 0x80, 0x80, 0, 0, 0, 2, 0x41, 0x80};
    uint8_t encrypted[sizeof(plain)];
    cp_aes_context encoder;
    assert(!test_ctr_init(&encoder, api.key, api.iv));
    assert(!test_ctr_update(&encoder, plain, sizeof(plain), encrypted));
    test_ctr_final(&encoder);
    header[4] = 0;
    header[8] = 1; /* Different timestamp cannot apply config. */
    assert(!vs_video_pipeline_message(&v, header, encrypted, 7));
    assert(v.area_pending);
    header[8] = 0;
    assert(!vs_video_pipeline_message(&v, header, encrypted + 7, 6));
    assert(!v.area_pending);
    assert(v.decrypted == 2 && v.valid == 2 && !v.invalid &&
           !memcmp(encrypted, plain, sizeof(plain)));
    vs_video_pipeline_finish(&v);
    for (size_t i = 0; i < sizeof(v); ++i) {
        assert(!((uint8_t *)&v)[i]);
    }
    /* Every split traverses the real framing/message callback pipeline. */
    uint8_t record[128 + sizeof(avcc)] = {0};
    record[0] = sizeof(avcc);
    record[4] = 1;
    memcpy(record + 128, avcc, sizeof(avcc));
    for (size_t split = 0; split <= sizeof(record); ++split) {
        assert(!vs_video_pipeline_init(&v, NULL));
        VSScreenParser p = {0};
        p.context = &v;
        p.message = vs_video_pipeline_message;
        assert(!vs_screen_parser_feed(&p, record, split));
        assert(!vs_screen_parser_feed(&p, record + split, sizeof(record) - split));
        assert(v.codec == 1 && p.config == 1 && !p.body);
        vs_screen_parser_finish(&p);
        vs_video_pipeline_finish(&v);
    }
    /* Exact 40-byte clear configuration from the 2026-09-24 HU capture.
     * Stock P5092 consumes 36 bytes of SPS/PPS and permits the opaque tail. */
    uint8_t live[] = {0x01, 0x64, 0x00, 0x1f, 0xff, 0xe1, 0x00, 0x15, 0x27, 0x64,
                      0x00, 0x1f, 0xac, 0x13, 0x14, 0x50, 0x16, 0x83, 0xbf, 0x96,
                      0x6e, 0x02, 0x1a, 0x0c, 0x0d, 0xa0, 0x88, 0x46, 0x58, 0x01,
                      0x00, 0x04, 0x28, 0xee, 0x3c, 0xb0, 0x02, 0x00, 0x00, 0x00};
    uint8_t live_record[128 + sizeof(live)] = {0};
    live_record[0] = sizeof(live);
    live_record[4] = 1;
    memcpy(live_record + 128, live, sizeof(live));
    for (size_t split = 0; split <= sizeof(live_record); ++split) {
        assert(!vs_video_pipeline_init(&v, &api));
        VSScreenParser p = {0};
        p.context = &v;
        p.message = vs_video_pipeline_message;
        assert(!vs_screen_parser_feed(&p, live_record, split));
        assert(!vs_screen_parser_feed(&p, live_record + split, sizeof(live_record) - split));
        assert(v.codec == 1 && v.length_size == 4 && v.config_extra == 4);
        /* Verify the real config no longer poisons otherwise-valid video. */
        assert(!test_ctr_init(&encoder, api.key, api.iv));
        assert(!test_ctr_update(&encoder, plain, 7, encrypted));
        test_ctr_final(&encoder);
        header[4] = 0;
        assert(!vs_video_pipeline_message(&v, header, encrypted, 7));
        assert(v.valid == 1 && !v.invalid && !v.unchecked);
        vs_screen_parser_finish(&p);
        vs_video_pipeline_finish(&v);
    }
    /* Truncated SPS/PPS framing still fails; do not relax their bounds. */
    assert(!vs_video_pipeline_init(&v, NULL));
    header[4] = 1;
    for (size_t n = 0; n < 36; ++n) {
        assert(!vs_video_pipeline_message(&v, header, live, n));
        assert(!v.codec);
    }
    live[7] = 0xff;
    assert(!vs_video_pipeline_message(&v, header, live, sizeof(live)) && !v.codec);
    live[7] = 0x15;
    live[32] = 0x29;
    assert(!vs_video_pipeline_message(&v, header, live, sizeof(live)) && !v.codec);
    live[32] = 0x28;
    vs_video_pipeline_finish(&v);
    /* A decrypted frame without a known codec remains unchecked. */
    assert(!vs_video_pipeline_init(&v, &api));
    uint8_t bad_nal[] = {0, 0, 0, 7, 0x65};
    uint8_t bad_cipher[sizeof(bad_nal)];
    assert(!test_ctr_init(&encoder, api.key, api.iv));
    assert(!test_ctr_update(&encoder, bad_nal, sizeof(bad_nal), bad_cipher));
    test_ctr_final(&encoder);
    header[4] = 0;
    assert(!vs_video_pipeline_message(&v, header, bad_cipher, sizeof(bad_cipher)));
    assert(!v.valid && !v.invalid && v.unchecked == 1);
    vs_video_pipeline_finish(&v);
    /* Truncated configs reset old codec; every prefix is rejected safely. */
    assert(!vs_video_pipeline_init(&v, NULL));
    header[4] = 1;
    for (size_t n = 0; n < sizeof(cfg); ++n) {
        assert(!vs_video_pipeline_message(&v, header, cfg, n));
        assert(!v.codec);
    }
    uint8_t box[8 + sizeof(avcc)] = {0};
    box[3] = sizeof(box);
    memcpy(box + 4, "avcC", 4);
    memcpy(box + 8, avcc, sizeof(avcc));
    assert(!vs_video_pipeline_message(&v, header, box, sizeof(box)) && v.codec == 1);
    box[3]--;
    assert(!vs_video_pipeline_message(&v, header, box, sizeof(box)) && !v.codec);
    uint8_t hevc[8 + 23 + 21] = {0};
    hevc[3] = sizeof(hevc);
    memcpy(hevc + 4, "hvcC", 4);
    hevc[8] = 1;
    hevc[8 + 21] = 3;
    hevc[8 + 22] = 3;
    for (unsigned i = 0; i < 3; ++i) {
        size_t o = 8 + 23 + 7 * i;
        hevc[o] = 32 + i;
        hevc[o + 2] = 1;
        hevc[o + 4] = 2;
        hevc[o + 5] = (32 + i) << 1;
        hevc[o + 6] = 1;
    }
    assert(!vs_video_pipeline_message(&v, header, hevc, sizeof(hevc)) && v.codec == 2);
    hevc[sizeof(hevc) - 1] = 0;
    assert(!vs_video_pipeline_message(&v, header, hevc, sizeof(hevc)) && !v.codec);
    VSScreenParser partial = {0};
    partial.context = &v;
    partial.message = vs_video_pipeline_message;
    assert(!vs_screen_parser_feed(&partial, record, 129) && partial.body);
    vs_screen_parser_finish(&partial);
    assert(!partial.body);
    header[4] = 0;
    assert(!vs_video_pipeline_message(&v, header, encrypted, sizeof(encrypted)) && v.skipped == 1 &&
           !v.decrypted);
    vs_video_pipeline_finish(&v);
    /* Repeated codec configs must preserve AES-CTR continuity. */
    assert(!vs_video_pipeline_init(&v, &api));
    assert(!test_ctr_init(&encoder, api.key, api.iv));
    for (unsigned c = 0; c < 34; ++c) {
        header[4] = 1;
        assert(!vs_video_pipeline_message(&v, header, cfg, sizeof(cfg)));
        for (unsigned f = 0; f < 17; ++f) {
            assert(!test_ctr_update(&encoder, plain, sizeof(plain), encrypted));
            header[4] = 0;
            assert(!vs_video_pipeline_message(&v, header, encrypted, sizeof(encrypted)));
            assert(!memcmp(encrypted, plain, sizeof(plain)));
        }
    }
    assert(v.valid == 34 * 17 && !v.invalid);
    /* An IDR followed by a truncated length field still invalidates the frame. */
    uint8_t bad_suffix[] = {0, 0, 0, 3, 0x65, 0x80, 0x80, 0};
    assert(!vs_video_pipeline_authenticated_message(&v, header, bad_suffix, sizeof(bad_suffix)));
    assert(v.valid == 34 * 17 && v.invalid == 1);
    test_ctr_final(&encoder);
    vs_video_pipeline_finish(&v);
    puts("Codec bounds, framing callbacks, AES-CTR continuity and erasure passed");
}
