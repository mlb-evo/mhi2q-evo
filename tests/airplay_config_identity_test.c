/* Actual comparator: truncations and framing must fail closed. */
#include "../src/carplay_video_service/apv_stream.c"
#include <assert.h>
int cp_log_module(const char *module, const char *fmt, ...) {
    (void)module;
    (void)fmt;
    return 1;
}
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 1;
}
int main(void) {
    const uint8_t raw[] = {1, 66, 0, 30, 255, 225, 0, 2, 0x67, 0, 1, 0, 2, 0x68, 0};
    uint8_t meta[sizeof(raw) + 4], box[sizeof(raw) + 8], changed[sizeof(raw)];
    memcpy(meta, raw, sizeof(raw));
    memset(meta + sizeof(raw), 0x22, 4);
    memset(box, 0, sizeof(box));
    box[3] = sizeof(box);
    memcpy(box + 4, "avcC", 4);
    memcpy(box + 8, raw, sizeof(raw));
    assert(same_avc(raw, sizeof(raw), meta, sizeof(meta)));
    assert(same_avc(raw, sizeof(raw), box, sizeof(box)));
    assert(!same_avc(NULL, 0, raw, sizeof(raw)));
    for (size_t n = 0; n < sizeof(raw); ++n) {
        assert(!same_avc(raw, sizeof(raw), raw, n));
    }
    for (size_t n = 0; n < sizeof(box); ++n) {
        assert(!same_avc(raw, sizeof(raw), box, n));
    }
    const unsigned changes[] = {4, 7, 8, 9, 10, 12, 13, 14};
    for (unsigned i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i) {
        memcpy(changed, raw, sizeof(raw));
        changed[changes[i]] ^= 1;
        assert(!same_avc(raw, sizeof(raw), changed, sizeof(changed)));
    }
    memcpy(changed, raw, sizeof(raw));
    changed[6] = changed[7] = 255;
    assert(!same_avc(raw, sizeof(raw), changed, sizeof(changed)));
    box[3]--;
    assert(!same_avc(raw, sizeof(raw), box, sizeof(box)));
    puts("AVC identity: raw/boxed/trailing metadata, SPS/PPS changes, framing and all truncations "
         "passed");
}
