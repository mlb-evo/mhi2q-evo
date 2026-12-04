#include "pair_setup.h"
#include "../../../common/crypto/crypto_primitives.h"
#include "../../../../third_party/monocypher/monocypher-ed25519.h"
#include <string.h>
static void pair_setup_derive_key(const unsigned char k[64], const char *salt, const char *info,
                                  unsigned char out[32]) {
    crypto_sha512_hkdf(out, 32, k, 64, (const unsigned char *)salt, strlen(salt),
                       (const unsigned char *)info, strlen(info));
}
void pair_setup_clear(struct pair_setup_session *s) {
    crypto_wipe(s, sizeof(*s));
    s->state = PAIR_TLV8_SESSION_CLEARED;
}
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            goto done;                                                                             \
    } while (0)
int pair_setup_handle(struct pair_setup_session *s, const unsigned char *in, size_t n,
                      const unsigned char rnd[48], const unsigned char sk[64],
                      const unsigned char *id, size_t id_n, unsigned char out[PAIR_TLV8_MAX],
                      size_t *out_n) {
    struct pair_tlv8_map m, sub;
    const unsigned char *p, *a, *proof, *peer, *pub, *sig;
    size_t len, an, pn, peer_n, pub_n, sig_n;
    unsigned char state = PAIR_TLV8_SESSION_INITIAL, reply = PAIR_TLV8_SESSION_INITIAL, enc[32],
                  sign[32], plain[PAIR_TLV8_MAX], wire[PAIR_TLV8_MAX],
                  msg[32 + PAIR_SETUP_ID_MAX + 32], signature[64], nonce[12] = {0};
    size_t used = 0, wire_n = 0;
    int ok = 0;
    *out_n = 0;
    CHECK(id_n && id_n <= PAIR_SETUP_ID_MAX && pair_tlv8_parse(&m, in, n));
    p = pair_tlv8_get(&m, PAIR_TLV8_STATE, &len);
    CHECK(p && len == 1);
    state = p[0];
    if (state == PAIR_TLV8_M1 && s->state == PAIR_TLV8_SESSION_INITIAL) {
        p = pair_tlv8_get(&m, PAIR_TLV8_METHOD, &len);
        CHECK(!p || (len == 1 && p[0] == 0));
        CHECK(rnd && pair_srp_start(&s->srp, rnd));
        reply = PAIR_TLV8_M2;
        CHECK(pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_STATE, &reply, 1));
        CHECK(
            pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_PUBLIC_KEY, s->srp.public_key, 384));
        CHECK(pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_SALT, s->srp.salt, 16));
        s->state = PAIR_TLV8_M2;
    } else if (state == PAIR_TLV8_M3 && s->state == PAIR_TLV8_M2) {
        a = pair_tlv8_get(&m, PAIR_TLV8_PUBLIC_KEY, &an);
        proof = pair_tlv8_get(&m, PAIR_TLV8_PROOF, &pn);
        CHECK(a && an == 384 && proof && pn == 64);
        CHECK(pair_srp_verify(&s->srp, a, proof, s->key, signature));
        reply = PAIR_TLV8_M4;
        CHECK(pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_STATE, &reply, 1));
        CHECK(pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_PROOF, signature, 64));
        s->state = PAIR_TLV8_M4;
    } else if (state == PAIR_TLV8_M5 && s->state == PAIR_TLV8_M4) {
        p = pair_tlv8_get(&m, PAIR_TLV8_ENCRYPTED_DATA, &len);
        CHECK(p && len >= 16 && len <= sizeof(plain));
        pair_setup_derive_key(s->key, "Pair-Setup-Encrypt-Salt", "Pair-Setup-Encrypt-Info", enc);
        memcpy(nonce + 4, "PS-Msg05", 8);
        CHECK(crypto_chacha20poly1305_open(enc, nonce, NULL, 0, p, len, plain));
        CHECK(pair_tlv8_parse(&sub, plain, len - 16));
        peer = pair_tlv8_get(&sub, PAIR_TLV8_IDENTIFIER, &peer_n);
        pub = pair_tlv8_get(&sub, PAIR_TLV8_PUBLIC_KEY, &pub_n);
        sig = pair_tlv8_get(&sub, PAIR_TLV8_SIGNATURE, &sig_n);
        CHECK(peer && peer_n && peer_n <= PAIR_SETUP_ID_MAX && pub && pub_n == 32 && sig &&
              sig_n == 64);
        pair_setup_derive_key(s->key, "Pair-Setup-Controller-Sign-Salt",
                              "Pair-Setup-Controller-Sign-Info", sign);
        memcpy(msg, sign, 32);
        memcpy(msg + 32, peer, peer_n);
        memcpy(msg + 32 + peer_n, pub, 32);
        CHECK(!crypto_ed25519_check(sig, pub, msg, 64 + peer_n));
        memcpy(s->peer_id, peer, peer_n);
        s->peer_id_n = peer_n;
        memcpy(s->peer_key, pub, 32);
        pair_setup_derive_key(s->key, "Pair-Setup-Accessory-Sign-Salt",
                              "Pair-Setup-Accessory-Sign-Info", sign);
        memcpy(msg, sign, 32);
        memcpy(msg + 32, id, id_n);
        memcpy(msg + 32 + id_n, sk + 32, 32);
        crypto_ed25519_sign(signature, sk, msg, 64 + id_n);
        CHECK(pair_tlv8_put(wire, sizeof(wire), &wire_n, PAIR_TLV8_IDENTIFIER, id, id_n));
        CHECK(pair_tlv8_put(wire, sizeof(wire), &wire_n, PAIR_TLV8_PUBLIC_KEY, sk + 32, 32));
        CHECK(pair_tlv8_put(wire, sizeof(wire), &wire_n, PAIR_TLV8_SIGNATURE, signature, 64));
        memcpy(nonce + 4, "PS-Msg06", 8);
        CHECK(crypto_chacha20poly1305_seal(enc, nonce, NULL, 0, wire, wire_n, plain));
        reply = PAIR_TLV8_M6;
        CHECK(pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_STATE, &reply, 1));
        CHECK(
            pair_tlv8_put(out, PAIR_TLV8_MAX, &used, PAIR_TLV8_ENCRYPTED_DATA, plain, wire_n + 16));
        crypto_wipe(s->key, sizeof(s->key));
        s->state = PAIR_TLV8_M6;
    } else
        goto done;
    *out_n = used;
    ok = 1;
done:
    crypto_wipe(&m, sizeof(m));
    crypto_wipe(&sub, sizeof(sub));
    crypto_wipe(plain, sizeof(plain));
    crypto_wipe(wire, sizeof(wire));
    crypto_wipe(enc, sizeof(enc));
    crypto_wipe(sign, sizeof(sign));
    crypto_wipe(msg, sizeof(msg));
    crypto_wipe(signature, sizeof(signature));
    if (!ok) {
        pair_setup_clear(s);
        crypto_wipe(out, PAIR_TLV8_MAX);
        *out_n = 0;
    }
    return ok;
}
