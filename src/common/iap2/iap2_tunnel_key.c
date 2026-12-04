#include "iap2_tunnel_key.h"
#include <string.h>
static void iap2_tunnel_key_wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--)
        *v++ = 0;
}
static int derive_key(const unsigned char shared[32], uint64_t seed, iap2_tunnel_key_hmac_fn hmac,
                      void *opaque, unsigned char output[32], const unsigned char *info,
                      size_t info_length) {
    static const unsigned char prefix[] = "DataStream-Salt";
    unsigned char salt[sizeof(prefix) - 1 + 20], digits[20], prk[64], block[64], expand[64];
    size_t n = 0, i, length = sizeof(prefix) - 1;
    int ok = 0;
    if (!output)
        return 0;
    iap2_tunnel_key_wipe(output, 32);
    memset(prk, 0, sizeof(prk));
    memset(block, 0, sizeof(block));
    if (!shared || !hmac)
        return 0;
    do {
        digits[n++] = (unsigned char)('0' + seed % 10);
        seed /= 10;
    } while (seed);
    memcpy(salt, prefix, length);
    for (i = 0; i < n; i++)
        salt[length + i] = digits[n - 1 - i];
    length += n;
    /* HKDF extract, then first expand block; no NUL in salt/info. */
    memcpy(expand, info, info_length);
    expand[info_length] = 1;
    if (hmac(opaque, salt, length, shared, 32, prk) &&
        hmac(opaque, prk, 64, expand, info_length + 1, block)) {
        memcpy(output, block, 32);
        ok = 1;
    }
    iap2_tunnel_key_wipe(prk, sizeof(prk));
    iap2_tunnel_key_wipe(block, sizeof(block));
    return ok;
}

int iap2_tunnel_derive_read_key(const unsigned char shared[32], uint64_t seed,
                                iap2_tunnel_key_hmac_fn hmac, void *opaque,
                                unsigned char output[32]) {
    static const unsigned char info[] = "DataStream-Output-Encryption-Key";
    return derive_key(shared, seed, hmac, opaque, output, info, sizeof(info) - 1);
}

int iap2_tunnel_derive_write_key(const unsigned char shared[32], uint64_t seed,
                                 iap2_tunnel_key_hmac_fn hmac, void *opaque,
                                 unsigned char output[32]) {
    static const unsigned char info[] = "DataStream-Input-Encryption-Key";
    return derive_key(shared, seed, hmac, opaque, output, info, sizeof(info) - 1);
}
