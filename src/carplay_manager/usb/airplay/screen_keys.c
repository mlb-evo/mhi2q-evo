#include "screen_keys.h"
#include "../../../common/crypto/crypto_primitives.h"
#include <stdio.h>
#include <string.h>
static void erase(unsigned char *key, unsigned char *iv) {
    if (key)
        mss_wipe(key, WIRED_SCREEN_KEY_BYTES);
    if (iv)
        mss_wipe(iv, WIRED_SCREEN_IV_BYTES);
}
static int derive(const unsigned char master[MSS_KEY_BYTES], uint64_t id, const char *prefix,
                  unsigned char *out, unsigned out_size) {
    char salt[WIRED_SCREEN_SALT_CAPACITY];
    unsigned char input[WIRED_SCREEN_HASH_INPUT_CAPACITY], digest[CRYPTO_SHA512_BYTES];
    int size = snprintf(salt, sizeof(salt), "%s%llu", prefix, (unsigned long long)id);
    int okay = size >= 0 && (unsigned)size < sizeof(salt) && out_size <= sizeof(digest);
    if (okay) {
        memcpy(input, salt, (unsigned)size);
        memcpy(input + size, master, MSS_KEY_BYTES);
        okay = crypto_sha512_digest(input, (unsigned)size + MSS_KEY_BYTES, digest);
        if (okay)
            memcpy(out, digest, out_size);
    }
    mss_wipe(salt, sizeof(salt));
    mss_wipe(input, sizeof(input));
    mss_wipe(digest, sizeof(digest));
    return okay;
}
int usb_airplay_screen_derive(const unsigned char master[MSS_KEY_BYTES], uint64_t id,
                              unsigned char key[WIRED_SCREEN_KEY_BYTES],
                              unsigned char iv[WIRED_SCREEN_IV_BYTES]) {
    unsigned char owned[MSS_KEY_BYTES];
    if (!master || !key || !iv) {
        erase(key, iv);
        return 0;
    }
    uintptr_t a = (uintptr_t)key, b = (uintptr_t)iv;
    if ((a <= b ? b - a < WIRED_SCREEN_KEY_BYTES : a - b < WIRED_SCREEN_IV_BYTES)) {
        erase(key, iv);
        return 0;
    }
    memcpy(owned, master, sizeof(owned));
    int okay = derive(owned, id, WIRED_SCREEN_KEY_PREFIX, key, WIRED_SCREEN_KEY_BYTES) &&
               derive(owned, id, WIRED_SCREEN_IV_PREFIX, iv, WIRED_SCREEN_IV_BYTES);
    mss_wipe(owned, sizeof(owned));
    if (!okay)
        erase(key, iv);
    return okay;
}
int usb_airplay_sap_screen_keys(const struct usb_airplay_sap *s, uint64_t epoch, uint64_t id,
                                unsigned char key[WIRED_SCREEN_KEY_BYTES],
                                unsigned char iv[WIRED_SCREEN_IV_BYTES]) {
    unsigned char master[MSS_KEY_BYTES], initial_iv[MSS_IV_BYTES];
    int okay = usb_airplay_sap_keys(s, epoch, master, initial_iv) &&
               usb_airplay_screen_derive(master, id, key, iv);
    mss_wipe(master, sizeof(master));
    mss_wipe(initial_iv, sizeof(initial_iv));
    if (!okay)
        erase(key, iv);
    return okay;
}
