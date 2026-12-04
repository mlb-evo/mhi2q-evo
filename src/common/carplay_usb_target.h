#ifndef CARPLAY_USB_TARGET_H
#define CARPLAY_USB_TARGET_H
#include "carplay_control_target.h"
#include "iap2/iap2_control_codec.h"
/* Private immutable capture record: token LF, opaque USB field as hex, LF.
 * Token is checked against the current gate; it must never be logged. */
#define WCU_TARGET_SUFFIX ".usb"
enum {
    WCU_ID_MAX_BYTES = IAP2_CONTROL_STRING_MAX_BYTES - 1,
    WCU_HEX_PER_BYTE = 2,
    WCU_PREFIX_BYTES = WCC_TOKEN_BYTES + 1,
    WCU_RECORD_MAX_BYTES = WCU_PREFIX_BYTES + WCU_ID_MAX_BYTES * WCU_HEX_PER_BYTE + 1
};
static inline size_t wcu_encode(const char *token, const unsigned char *id, size_t n,
                                unsigned char *out, size_t capacity) {
    static const char hex[] = "0123456789abcdef";
    size_t i, bytes = WCU_PREFIX_BYTES + n * WCU_HEX_PER_BYTE + 1;
    if (!token || !id || !out || !n || n > WCU_ID_MAX_BYTES || bytes > capacity)
        return 0;
    memcpy(out, token, WCC_TOKEN_BYTES);
    out[WCC_TOKEN_BYTES] = '\n';
    for (i = 0; i < n; i++) {
        out[WCU_PREFIX_BYTES + i * WCU_HEX_PER_BYTE] = hex[id[i] >> 4];
        out[WCU_PREFIX_BYTES + i * WCU_HEX_PER_BYTE + 1] = hex[id[i] & 0xf];
    }
    out[bytes - 1] = '\n';
    return bytes;
}
/* Decode only a complete current-token record. No trimming, case conversion,
 * VID/PID synthesis, saved-row lookup, or partial writes to the result. */
static inline int wcu_decode(const char *token, const unsigned char *record, size_t size,
                             unsigned char *id, size_t capacity, size_t *id_size) {
    unsigned char decoded[WCU_ID_MAX_BYTES];
    size_t i, n;
    if (!token || !record || !id || !id_size || size <= WCU_PREFIX_BYTES + 1 ||
        size > WCU_RECORD_MAX_BYTES || record[WCC_TOKEN_BYTES] != '\n' ||
        record[size - 1] != '\n' || memcmp(token, record, WCC_TOKEN_BYTES) ||
        (size - WCU_PREFIX_BYTES - 1) % WCU_HEX_PER_BYTE)
        return 0;
    n = (size - WCU_PREFIX_BYTES - 1) / WCU_HEX_PER_BYTE;
    if (n > capacity)
        return 0;
    for (i = 0; i < n; i++) {
        unsigned value = 0, digit;
        size_t j;
        for (j = 0; j < WCU_HEX_PER_BYTE; j++) {
            unsigned c = record[WCU_PREFIX_BYTES + i * WCU_HEX_PER_BYTE + j];
            if (c >= '0' && c <= '9')
                digit = c - '0';
            else if (c >= 'a' && c <= 'f')
                digit = c - 'a' + 10;
            else
                return 0;
            value = (value << 4) | digit;
        }
        if (!value)
            return 0;
        decoded[i] = (unsigned char)value;
    }
    memcpy(id, decoded, n);
    *id_size = n;
    memset(decoded, 0, sizeof(decoded));
    return 1;
}
#endif
