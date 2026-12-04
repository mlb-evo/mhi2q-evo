#ifndef CP_WPA_PSK_H
#define CP_WPA_PSK_H
#include <stddef.h>
enum {
    CP_WPA_PSK_BYTES = 32,
    CP_WPA_SSID_MAX_BYTES = 32,
    CP_WPA_PASSWORD_MIN_BYTES = 8,
    CP_WPA_PASSWORD_MAX_BYTES = 63,
    CP_WPA_PBKDF2_ITERATIONS = 4096,
    CP_WPA_SHA1_BYTES = 20,
    CP_WPA_SHA1_BLOCK_BYTES = 64,
    CP_WPA_PBKDF2_COUNTER_BYTES = 4,
    CP_WPA_HMAC_INNER_PAD = 0x36,
    CP_WPA_HMAC_OUTER_PAD = 0x5c
};
/* WPA2 PBKDF2-HMAC-SHA1. No entropy, AP writes, or logging. */
int cp_wpa_psk(const unsigned char *password, size_t password_size, const unsigned char *ssid,
               size_t ssid_size, unsigned char out[CP_WPA_PSK_BYTES]);
#endif
