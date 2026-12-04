#ifndef IAP2_TUNNEL_KEY_H
#define IAP2_TUNNEL_KEY_H
#include <stddef.h>
#include <stdint.h>
/* HMAC-SHA512 backend: return 1 and exactly 64 digest bytes, else 0.
 * No default QNX crypto backend is selected by this module.
 */
typedef int (*iap2_tunnel_key_hmac_fn)(void *, const unsigned char *, size_t, const unsigned char *,
                                       size_t, unsigned char digest[64]);
/* shared must be the authenticated network pairing X25519 secret (32 bytes).
 * Not an MFi signature, certificate, or screen AES key. seed is unsigned plist
 * data-stream seed. Produces receiver READ key (phone Output direction).
 * Input/output must not alias. Wipes output on failure.
 */
int iap2_tunnel_derive_read_key(const unsigned char shared[32], uint64_t seed,
                                iap2_tunnel_key_hmac_fn hmac, void *opaque,
                                unsigned char output[32]);
/* Receiver WRITE key (phone Input direction), with identical seed serialization. */
int iap2_tunnel_derive_write_key(const unsigned char shared[32], uint64_t seed,
                                 iap2_tunnel_key_hmac_fn hmac, void *opaque,
                                 unsigned char output[32]);
#endif
