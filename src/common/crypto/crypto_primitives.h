#ifndef CRYPTO_PRIMITIVES_H
#define CRYPTO_PRIMITIVES_H
#include <stddef.h>
#include <stdint.h>
#define CRYPTO_SHA512_BYTES 64u
/* Full SHA-512 digest. Raw hash, not HMAC or HKDF. */
int crypto_sha512_digest(const unsigned char *, size_t, unsigned char out[CRYPTO_SHA512_BYTES]);
/* ChaCha20-Poly1305 IETF framing shared by control, audio and screen codecs. */
#define CRYPTO_CHACHA20POLY1305_TAG_BYTES 16u
#define CRYPTO_CHACHA20POLY1305_NONCE_BYTES 12u
/* Buffers supplied by caller; seal capacity n+16, open capacity n-16.
 * No overlapping buffers. Nonce uniqueness belongs to the session owner. */
int crypto_chacha20poly1305_seal(const unsigned char key[32], const unsigned char nonce[12],
                                 const unsigned char *ad, size_t ad_n, const unsigned char *plain,
                                 size_t n, unsigned char *sealed);
int crypto_chacha20poly1305_open(const unsigned char key[32], const unsigned char nonce[12],
                                 const unsigned char *ad, size_t ad_n, const unsigned char *sealed,
                                 size_t n, unsigned char *plain);
int crypto_hmac_sha512(void *, const unsigned char *, size_t, const unsigned char *, size_t,
                       unsigned char out[64]);
void crypto_hkdf_sha512_32(const unsigned char shared[32], const char *salt, const char *info,
                           unsigned char out[32]);
/* Reject all-zero shared secret from low-order peer public keys. */
int crypto_x25519_shared_secret(unsigned char out[32], const unsigned char sk[32],
                                const unsigned char pk[32]);
#endif
