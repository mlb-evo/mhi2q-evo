#include "../src/carplay_manager/usb/airplay/screen_keys.h"
#include "../src/common/crypto/crypto_primitives.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    unsigned char master[MSS_KEY_BYTES], key[WIRED_SCREEN_KEY_BYTES], iv[WIRED_SCREEN_IV_BYTES];
    if (argc == 2) {
        for (unsigned i = 0; i < sizeof(master); ++i)
            master[i] = (unsigned char)i;
        assert(usb_airplay_screen_derive(master, strtoull(argv[1], NULL, 10), key, iv));
        /* Synthetic vector output, never a runtime key log. */
        for (unsigned i = 0; i < sizeof(key); ++i)
            printf("%02x", key[i]);
        putchar(' ');
        for (unsigned i = 0; i < sizeof(iv); ++i)
            printf("%02x", iv[i]);
        putchar('\n');
        return 0;
    }
    memset(key, 0xaa, sizeof(key));
    memset(iv, 0xaa, sizeof(iv));
    assert(!usb_airplay_screen_derive(NULL, 7, key, iv));
    for (unsigned i = 0; i < sizeof(key); ++i)
        assert(!key[i] && !iv[i]);
    struct usb_airplay_sap s;
    usb_airplay_sap_init(&s);
    assert(!usb_airplay_sap_screen_keys(&s, 7, 77, key, iv));
    for (unsigned i = 0; i < sizeof(key); ++i)
        assert(!key[i] && !iv[i]);
    unsigned char digest[CRYPTO_SHA512_BYTES];
    memset(digest, 0xaa, sizeof(digest));
    assert(!crypto_sha512_digest(NULL, 1, digest));
    for (unsigned i = 0; i < sizeof(digest); ++i)
        assert(!digest[i]);
    assert(crypto_sha512_digest(NULL, 0, digest));
    return 0;
}
