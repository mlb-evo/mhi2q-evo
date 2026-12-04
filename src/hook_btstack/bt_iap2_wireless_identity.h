#ifndef BT_IAP2_WIRELESS_IDENTITY_H
#define BT_IAP2_WIRELESS_IDENTITY_H
#include <string.h>
/* Wireless profile additionally advertises the Bluetooth transport name (4)
 * and CarPlay support marker (5), as in the pinned xcertplay reference.
 * The base auth-only profile and its runtime MAC are left unchanged. */
static unsigned bt_iap2_extend_wireless_identity(unsigned char *out, unsigned n, unsigned capacity,
                                                 const unsigned char *wireless,
                                                 unsigned wireless_n) {
    static const unsigned char extra[] = {0,   14,  0,   4,   'B', 'l', 'u', 'e', 't',
                                          'o', 'o', 't', 'h', 0,   0,   4,   0,   5};
    unsigned at = 6, component = 0, length = 0, total;
    if (n < 6 || n > capacity || sizeof(extra) > capacity - n ||
        wireless_n > capacity - n - sizeof(extra))
        return 0;
    while (at < n) {
        if (n - at < 4)
            return 0;
        length = ((unsigned)out[at] << 8) | out[at + 1];
        if (length < 4 || length > n - at)
            return 0;
        if (out[at + 2] == 0 && out[at + 3] == 17) {
            if (component || at + length != n)
                return 0;
            component = at;
        }
        at += length;
    }
    if (!component || length > 65535 - sizeof(extra) || n + sizeof(extra) + wireless_n > 65535)
        return 0;
    length += sizeof(extra);
    out[component] = (unsigned char)(length >> 8);
    out[component + 1] = (unsigned char)length;
    memcpy(out + n, extra, sizeof(extra));
    n += sizeof(extra);
    memcpy(out + n, wireless, wireless_n);
    total = n + wireless_n;
    out[2] = (unsigned char)(total >> 8);
    out[3] = (unsigned char)total;
    return total;
}
#endif
