#ifndef USB_AIRPLAY_SCREEN_KEYS_H
#define USB_AIRPLAY_SCREEN_KEYS_H
#include "sap.h"
#define WIRED_SCREEN_KEY_PREFIX "AirPlayStreamKey"
#define WIRED_SCREEN_IV_PREFIX "AirPlayStreamIV"
enum {
    WIRED_SCREEN_KEY_BYTES = MSS_KEY_BYTES,
    WIRED_SCREEN_IV_BYTES = MSS_IV_BYTES,
    WIRED_SCREEN_ID_DECIMAL_MAX = 20,
    WIRED_SCREEN_SALT_CAPACITY = sizeof(WIRED_SCREEN_KEY_PREFIX) + WIRED_SCREEN_ID_DECIMAL_MAX,
    WIRED_SCREEN_HASH_INPUT_CAPACITY = WIRED_SCREEN_SALT_CAPACITY - 1 + MSS_KEY_BYTES
};
/* First 16 bytes SHA512(ASCII salt || media master), independently for key/IV.
 * Caller-owned output arrays must not overlap each other/security state. */
int usb_airplay_screen_derive(const unsigned char master[MSS_KEY_BYTES], uint64_t stream_id,
                              unsigned char key[WIRED_SCREEN_KEY_BYTES],
                              unsigned char iv[WIRED_SCREEN_IV_BYTES]);
int usb_airplay_sap_screen_keys(const struct usb_airplay_sap *, uint64_t epoch, uint64_t stream_id,
                                unsigned char key[WIRED_SCREEN_KEY_BYTES],
                                unsigned char iv[WIRED_SCREEN_IV_BYTES]);
#endif
