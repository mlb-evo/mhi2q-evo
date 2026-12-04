#include "wpa_psk.h"
#include <string.h>
/* Reuse the vendored BSD SHA1 implementation, with private project symbols.
 * Its notice is shipped as WIFI-SHA1-NOTICE in the deployment bundle. */
#define SHA1Reset cp_wpa_sha1_reset
#define SHA1Result cp_wpa_sha1_result
#define SHA1Input cp_wpa_sha1_input
#include "../../../third_party/fdk-aac/sha1.c"
static void wipe(void *data, size_t size) {
    volatile unsigned char *p = data;
    while (size--) {
        *p++ = 0;
    }
}
static int hmac(const unsigned char *key, size_t key_size, const unsigned char *input,
                size_t input_size, unsigned char out[CP_WPA_SHA1_BYTES]) {
    SHA1Context context;
    unsigned char pad[CP_WPA_SHA1_BLOCK_BYTES], inner[CP_WPA_SHA1_BYTES];
    size_t i;
    int ok;
    memset(pad, CP_WPA_HMAC_INNER_PAD, sizeof(pad));
    for (i = 0; i < key_size; ++i) {
        pad[i] ^= key[i];
    }
    SHA1Reset(&context);
    SHA1Input(&context, pad, sizeof(pad));
    SHA1Input(&context, input, (unsigned)input_size);
    ok = SHA1Result(&context, inner);
    memset(pad, CP_WPA_HMAC_OUTER_PAD, sizeof(pad));
    for (i = 0; i < key_size; ++i) {
        pad[i] ^= key[i];
    }
    SHA1Reset(&context);
    SHA1Input(&context, pad, sizeof(pad));
    SHA1Input(&context, inner, sizeof(inner));
    ok = ok && SHA1Result(&context, out);
    wipe(&context, sizeof(context));
    wipe(pad, sizeof(pad));
    wipe(inner, sizeof(inner));
    return ok;
}
int cp_wpa_psk(const unsigned char *password, size_t password_size, const unsigned char *ssid,
               size_t ssid_size, unsigned char out[CP_WPA_PSK_BYTES]) {
    unsigned char salt[CP_WPA_SSID_MAX_BYTES + CP_WPA_PBKDF2_COUNTER_BYTES];
    unsigned char u[CP_WPA_SHA1_BYTES], block[CP_WPA_SHA1_BYTES];
    size_t written = 0, i, count;
    unsigned index = 1, round;
    int ok = 0;
    memset(out, 0, CP_WPA_PSK_BYTES);
    if (!password || !ssid || password_size < CP_WPA_PASSWORD_MIN_BYTES ||
        password_size > CP_WPA_PASSWORD_MAX_BYTES || !ssid_size ||
        ssid_size > CP_WPA_SSID_MAX_BYTES) {
        return 0;
    }
    memcpy(salt, ssid, ssid_size);
    while (written < CP_WPA_PSK_BYTES) {
        memset(salt + ssid_size, 0, CP_WPA_PBKDF2_COUNTER_BYTES);
        salt[ssid_size + CP_WPA_PBKDF2_COUNTER_BYTES - 1] = (unsigned char)index++;
        if (!hmac(password, password_size, salt, ssid_size + CP_WPA_PBKDF2_COUNTER_BYTES, u)) {
            goto done;
        }
        memcpy(block, u, sizeof(block));
        for (round = 1; round < CP_WPA_PBKDF2_ITERATIONS; ++round) {
            if (!hmac(password, password_size, u, sizeof(u), u)) {
                goto done;
            }
            for (i = 0; i < sizeof(block); ++i) {
                block[i] ^= u[i];
            }
        }
        count = CP_WPA_PSK_BYTES - written;
        if (count > sizeof(block)) {
            count = sizeof(block);
        }
        memcpy(out + written, block, count);
        written += count;
    }
    ok = 1;
done:
    wipe(salt, sizeof(salt));
    wipe(u, sizeof(u));
    wipe(block, sizeof(block));
    if (!ok) {
        wipe(out, CP_WPA_PSK_BYTES);
    }
    return ok;
}
