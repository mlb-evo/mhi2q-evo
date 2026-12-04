#ifndef PAIR_VERIFY_H
#define PAIR_VERIFY_H
#include <stddef.h>
/* Crypto/state core only: caller parses TLV8 and supplies an ALREADY enrolled
 * controller's key. No trust-on-first-use, SRP, persistence, HTTP, or discovery.
 * Single use per connection. Terminal on malformed input/auth failure/replay.
 * Caller supplies fresh CSPRNG secret for each M1. No synthetic keys in product.
 */
#define PAIR_VERIFY_ID_MAX 128u
#define PAIR_VERIFY_SUB_MAX (2 + PAIR_VERIFY_ID_MAX + 2 + 64)
struct pair_verify_session {
    unsigned char own[32], peer[32], shared[32], encryption[32], read[32], write[32];
    unsigned state; /* 0=new, 2=M2 prepared, 4=verified, 255=failed/disposed */
};
int pair_verify_start(struct pair_verify_session *, const unsigned char peer[32],
                      const unsigned char fresh_secret[32], const unsigned char identity_sk[64],
                      const unsigned char *identity, size_t identity_n,
                      unsigned char sealed[PAIR_VERIFY_SUB_MAX + 16], size_t *sealed_n);
/* expected_id/key must come from pairing store, not the untrusted request.
 * Decrypts identifier/signature TLVs, checks identifier and signature.
 * Keys/shared are usable ONLY after return 1 and state==4. */
int pair_verify_finish(struct pair_verify_session *, const unsigned char *, size_t,
                       const unsigned char *expected_id, size_t expected_n,
                       const unsigned char trusted_pk[32]);
void pair_verify_clear(struct pair_verify_session *);
#endif
