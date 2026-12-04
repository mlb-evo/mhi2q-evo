#ifndef CARPLAY_NAME_TARGET_H
#define CARPLAY_NAME_TARGET_H
#include "carplay_usb_target.h"
#include "utf8.h"
/* Session metadata, never an identity key. Reuse the token/hex envelope used
 * by USB capture, under a separate filename. Token LF LF explicitly records
 * an absent optional name; a missing file means metadata is not ready yet. */
#define WCN_TARGET_SUFFIX ".name"
enum {
    WCN_NAME_MAX_BYTES = 255 /* Local display-name storage bound, excludes NUL. */,
    WCN_EMPTY_RECORD_BYTES = WCU_PREFIX_BYTES + 1,
    WCN_RECORD_MAX_BYTES = WCU_RECORD_MAX_BYTES
};
static inline size_t wcn_encode(const char *token, const unsigned char *name, size_t n,
                                unsigned char *out, size_t capacity) {
    if (!token || !name || !out || n > WCN_NAME_MAX_BYTES || memchr(name, 0, n) ||
        !wcp_utf8_valid(name, n))
        return 0;
    if (n)
        return wcu_encode(token, name, n, out, capacity);
    if (capacity < WCN_EMPTY_RECORD_BYTES)
        return 0;
    memcpy(out, token, WCC_TOKEN_BYTES);
    out[WCC_TOKEN_BYTES] = out[WCU_PREFIX_BYTES] = '\n';
    return WCN_EMPTY_RECORD_BYTES;
}
static inline int wcn_decode(const char *token, const unsigned char *record, size_t size,
                             unsigned char *name, size_t capacity, size_t *name_size) {
    unsigned char decoded[WCN_NAME_MAX_BYTES];
    size_t n;
    if (!token || !record || !name || !name_size)
        return 0;
    if (size == WCN_EMPTY_RECORD_BYTES) {
        if (memcmp(token, record, WCC_TOKEN_BYTES) || record[WCC_TOKEN_BYTES] != '\n' ||
            record[WCU_PREFIX_BYTES] != '\n')
            return 0;
        *name_size = 0;
        return 1;
    }
    if (!wcu_decode(token, record, size, decoded, sizeof(decoded), &n) || n > capacity ||
        !wcp_utf8_valid(decoded, n))
        return 0;
    memcpy(name, decoded, n);
    *name_size = n;
    return 1;
}
#endif
