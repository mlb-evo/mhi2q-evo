#include "pair_verify.h"
#include "pair_tlv8.h"
#include "../../../common/crypto/crypto_primitives.h"
#include "../../../../third_party/monocypher/monocypher-ed25519.h"
#include <string.h>
static const unsigned char pair_verify_m2_nonce[12] = {0,   0,   0,   0,   'P', 'V',
                                                       '-', 'M', 's', 'g', '0', '2'};
static const unsigned char pair_verify_m3_nonce[12] = {0,   0,   0,   0,   'P', 'V',
                                                       '-', 'M', 's', 'g', '0', '3'};
void pair_verify_clear(struct pair_verify_session *s) {
    crypto_wipe(s, sizeof(*s));
    s->state = PAIR_TLV8_SESSION_CLEARED;
}
int pair_verify_start(struct pair_verify_session *s, const unsigned char peer[32],
                      const unsigned char fresh[32], const unsigned char identity_sk[64],
                      const unsigned char *id, size_t id_n, unsigned char *sealed,
                      size_t *sealed_n) {
    unsigned char msg[64 + PAIR_VERIFY_ID_MAX], sub[PAIR_VERIFY_SUB_MAX];
    int ok = 0;
    *sealed_n = 0;
    if (s->state || !id_n || id_n > PAIR_VERIFY_ID_MAX)
        goto done;
    memcpy(s->peer, peer, 32);
    crypto_x25519_public_key(s->own, fresh);
    if (!crypto_x25519_shared_secret(s->shared, fresh, peer))
        goto done;
    crypto_hkdf_sha512_32(s->shared, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info",
                          s->encryption);
    memcpy(msg, s->own, 32);
    memcpy(msg + 32, id, id_n);
    memcpy(msg + 32 + id_n, peer, 32);
    sub[0] = PAIR_TLV8_IDENTIFIER;
    sub[1] = (unsigned char)id_n;
    memcpy(sub + 2, id, id_n);
    sub[2 + id_n] = PAIR_TLV8_SIGNATURE;
    sub[3 + id_n] = 64;
    crypto_ed25519_sign(sub + 4 + id_n, identity_sk, msg, 64 + id_n);
    if (!crypto_chacha20poly1305_seal(s->encryption, pair_verify_m2_nonce, NULL, 0, sub, 68 + id_n,
                                      sealed))
        goto done;
    *sealed_n = 84 + id_n;
    s->state = PAIR_TLV8_M2;
    ok = 1;
done:
    crypto_wipe(msg, sizeof(msg));
    crypto_wipe(sub, sizeof(sub));
    if (!ok)
        pair_verify_clear(s);
    return ok;
}
int pair_verify_finish(struct pair_verify_session *s, const unsigned char *sealed, size_t n,
                       const unsigned char *id, size_t id_n, const unsigned char pk[32]) {
    unsigned char sub[PAIR_VERIFY_SUB_MAX], msg[64 + PAIR_VERIFY_ID_MAX];
    const unsigned char *got_id = NULL, *sig = NULL;
    size_t at = 0, got_n = 0, len;
    int ok = 0;
    if (s->state != PAIR_TLV8_M2 || !id_n || id_n > PAIR_VERIFY_ID_MAX || n < 16 ||
        n > sizeof(sub) + 16)
        goto done;
    if (!crypto_chacha20poly1305_open(s->encryption, pair_verify_m3_nonce, NULL, 0, sealed, n, sub))
        goto done;
    n -= 16;
    /* Bounded fields never need TLV8 continuation (each <=128). Reject
     * duplicate/unknown fields and truncated TLVs instead of ambiguous merge. */
    while (at < n) {
        unsigned tag;
        if (n - at < 2)
            goto done;
        tag = sub[at++];
        len = sub[at++];
        if (len > n - at)
            goto done;
        if (tag == PAIR_TLV8_IDENTIFIER && !got_id && len && len <= PAIR_VERIFY_ID_MAX) {
            got_id = sub + at;
            got_n = len;
        } else if (tag == PAIR_TLV8_SIGNATURE && !sig && len == 64)
            sig = sub + at;
        else
            goto done;
        at += len;
    }
    if (!got_id || !sig || got_n != id_n || memcmp(got_id, id, id_n))
        goto done;
    memcpy(msg, s->peer, 32);
    memcpy(msg + 32, id, id_n);
    memcpy(msg + 32 + id_n, s->own, 32);
    if (crypto_ed25519_check(sig, pk, msg, 64 + id_n))
        goto done;
    crypto_hkdf_sha512_32(s->shared, "Control-Salt", "Control-Write-Encryption-Key", s->read);
    crypto_hkdf_sha512_32(s->shared, "Control-Salt", "Control-Read-Encryption-Key", s->write);
    crypto_wipe(s->encryption, sizeof(s->encryption));
    s->state = PAIR_TLV8_M4;
    ok = 1;
done:
    crypto_wipe(sub, sizeof(sub));
    crypto_wipe(msg, sizeof(msg));
    if (!ok)
        pair_verify_clear(s);
    return ok;
}
