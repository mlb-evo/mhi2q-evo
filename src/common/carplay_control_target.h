#ifndef CARPLAY_CONTROL_TARGET_H
#define CARPLAY_CONTROL_TARGET_H
#include <stddef.h>
#include <string.h>
enum {
    WCC_ID_BYTES = 6,
    WCC_ID_HEX_BYTES = WCC_ID_BYTES * 2,
    WCC_TOKEN_BYTES = 32,
    WCC_TARGET_BYTES = WCC_TOKEN_BYTES + 1 + WCC_ID_HEX_BYTES + 1
};
#define WCC_TARGET_SUFFIX ".phone"
/* TXT id and iAP2 Bluetooth identifier: accept exact colon MAC or hex form. */
static inline int wcc_normalize_id(const unsigned char *s, size_t n,
                                   char out[WCC_ID_HEX_BYTES + 1]) {
    size_t i, at = 0;
    if (n != WCC_ID_HEX_BYTES && n != WCC_ID_HEX_BYTES + WCC_ID_BYTES - 1)
        return 0;
    for (i = 0; i < WCC_ID_HEX_BYTES; i++) {
        unsigned c;
        if (n != WCC_ID_HEX_BYTES && i && !(i % 2) && s[at++] != ':')
            return 0;
        c = s[at++];
        if (c >= 'a' && c <= 'f')
            c -= 'a' - 'A';
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')))
            return 0;
        out[i] = (char)c;
    }
    out[WCC_ID_HEX_BYTES] = 0;
    return 1;
}
#endif
