#ifndef WCP_UTF8_H
#define WCP_UTF8_H
#include <stddef.h>
#include <stdint.h>
enum {
    WCP_UTF8_ASCII_LIMIT = 0x80,
    WCP_UTF8_TWO_MIN = 0xc2,
    WCP_UTF8_TWO_MAX = 0xdf,
    WCP_UTF8_THREE_MIN = 0xe0,
    WCP_UTF8_THREE_MAX = 0xef,
    WCP_UTF8_FOUR_MIN = 0xf0,
    WCP_UTF8_FOUR_MAX = 0xf4,
    WCP_UTF8_TWO_MASK = 0x1f,
    WCP_UTF8_THREE_MASK = 0x0f,
    WCP_UTF8_FOUR_MASK = 7,
    WCP_UTF8_CONTINUATION_MASK = 0xc0,
    WCP_UTF8_CONTINUATION_TAG = 0x80,
    WCP_UTF8_PAYLOAD_MASK = 0x3f,
    WCP_UTF8_PAYLOAD_BITS = 6,
    WCP_UTF8_TWO_CONTINUATIONS = 1,
    WCP_UTF8_THREE_CONTINUATIONS = 2,
    WCP_UTF8_FOUR_CONTINUATIONS = 3,
    WCP_UTF8_THREE_SCALAR_MIN = 0x800,
    WCP_UTF8_FOUR_SCALAR_MIN = 0x10000,
    WCP_UNICODE_SCALAR_MAX = 0x10ffff,
    WCP_UTF16_HIGH_SURROGATE = 0xd800,
    WCP_UTF16_LOW_SURROGATE = 0xdc00,
    WCP_UTF16_SURROGATE_MAX = 0xdfff,
    WCP_UTF16_SURROGATE_MASK = 0x3ff,
    WCP_UTF16_SURROGATE_BITS = 10,
    WCP_UTF16_UNIT_BYTES = 2,
    WCP_UTF16_SURROGATE_UNITS = 2,
    WCP_UTF16_SUPPLEMENTARY_MIN = 0x10000
};
static inline int wcp_utf8_next(const unsigned char *p, size_t n, size_t *at, uint32_t *scalar) {
    size_t i = *at;
    unsigned count, value, minimum;
    unsigned char c;
    if (i >= n || !(c = p[i++]))
        return 0;
    if (c < WCP_UTF8_ASCII_LIMIT) {
        *scalar = c;
        *at = i;
        return 1;
    }
    if (c >= WCP_UTF8_TWO_MIN && c <= WCP_UTF8_TWO_MAX) {
        count = WCP_UTF8_TWO_CONTINUATIONS;
        value = c & WCP_UTF8_TWO_MASK;
        minimum = WCP_UTF8_ASCII_LIMIT;
    } else if (c >= WCP_UTF8_THREE_MIN && c <= WCP_UTF8_THREE_MAX) {
        count = WCP_UTF8_THREE_CONTINUATIONS;
        value = c & WCP_UTF8_THREE_MASK;
        minimum = WCP_UTF8_THREE_SCALAR_MIN;
    } else if (c >= WCP_UTF8_FOUR_MIN && c <= WCP_UTF8_FOUR_MAX) {
        count = WCP_UTF8_FOUR_CONTINUATIONS;
        value = c & WCP_UTF8_FOUR_MASK;
        minimum = WCP_UTF8_FOUR_SCALAR_MIN;
    } else
        return 0;
    if (count > n - i)
        return 0;
    while (count--) {
        c = p[i++];
        if ((c & WCP_UTF8_CONTINUATION_MASK) != WCP_UTF8_CONTINUATION_TAG)
            return 0;
        value = (value << WCP_UTF8_PAYLOAD_BITS) | (c & WCP_UTF8_PAYLOAD_MASK);
    }
    if (value < minimum || value > WCP_UNICODE_SCALAR_MAX ||
        (value >= WCP_UTF16_HIGH_SURROGATE && value <= WCP_UTF16_SURROGATE_MAX))
        return 0;
    *at = i;
    *scalar = value;
    return 1;
}
static inline int wcp_utf8_valid(const unsigned char *p, size_t n) {
    size_t at = 0;
    uint32_t scalar;
    while (at < n)
        if (!wcp_utf8_next(p, n, &at, &scalar))
            return 0;
    return 1;
}
#endif
