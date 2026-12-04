#include "crypto_primitives.h"
#include "../../../third_party/monocypher/monocypher-ed25519.h"
#include <string.h>
#include <stdint.h>
int crypto_chacha20poly1305_seal(const unsigned char key[32], const unsigned char nonce[12],
                                 const unsigned char *ad, size_t ad_n, const unsigned char *p,
                                 size_t n, unsigned char *s) {
    crypto_aead_ctx ctx;
    if (n > SIZE_MAX - CRYPTO_CHACHA20POLY1305_TAG_BYTES)
        return 0;
    crypto_aead_init_ietf(&ctx, key, nonce);
    crypto_aead_write(&ctx, s, s + n, ad, ad_n, p, n);
    crypto_wipe(&ctx, sizeof(ctx));
    return 1;
}
int crypto_chacha20poly1305_open(const unsigned char key[32], const unsigned char nonce[12],
                                 const unsigned char *ad, size_t ad_n, const unsigned char *s,
                                 size_t n, unsigned char *p) {
    crypto_aead_ctx ctx;
    int rc;
    if (n < CRYPTO_CHACHA20POLY1305_TAG_BYTES)
        return 0;
    crypto_aead_init_ietf(&ctx, key, nonce);
    rc = crypto_aead_read(&ctx, p, s + n - CRYPTO_CHACHA20POLY1305_TAG_BYTES, ad, ad_n, s,
                          n - CRYPTO_CHACHA20POLY1305_TAG_BYTES);
    crypto_wipe(&ctx, sizeof(ctx));
    if (rc)
        crypto_wipe(p, n - CRYPTO_CHACHA20POLY1305_TAG_BYTES);
    return rc == 0;
}
int crypto_hmac_sha512(void *unused, const unsigned char *key, size_t key_n,
                       const unsigned char *msg, size_t msg_n, unsigned char out[64]) {
    (void)unused;
    crypto_sha512_hmac(out, key, key_n, msg, msg_n);
    return 1;
}
void crypto_hkdf_sha512_32(const unsigned char shared[32], const char *salt, const char *info,
                           unsigned char out[32]) {
    crypto_sha512_hkdf(out, 32, shared, 32, (const unsigned char *)salt, strlen(salt),
                       (const unsigned char *)info, strlen(info));
}
int crypto_x25519_shared_secret(unsigned char out[32], const unsigned char sk[32],
                                const unsigned char pk[32]) {
    static const unsigned char zero[32] = {0};
    crypto_x25519(out, sk, pk);
    return crypto_verify32(out, zero) != 0;
}

int crypto_sha512_digest(const unsigned char *p, size_t n, unsigned char out[CRYPTO_SHA512_BYTES]) {
    if (!out)
        return 0;
    if (!p && n) {
        crypto_wipe(out, CRYPTO_SHA512_BYTES);
        return 0;
    }
    crypto_sha512(out, p, n);
    return 1;
}
