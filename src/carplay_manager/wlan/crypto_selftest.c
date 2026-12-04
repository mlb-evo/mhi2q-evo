#include "crypto_selftest.h"
#include "../../common/crypto/crypto_primitives.h"
#include "../airplay/pairing/pair_verify.h"
#include "../../common/iap2/iap2_tunnel_key.h"
#include "iap2_tunnel_rx.h"
#include "../../../third_party/monocypher/monocypher-ed25519.h"
#include "crypto_test_vectors.h"
#include <stdlib.h>
#include <string.h>
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            rc = __LINE__;                                                                         \
            goto done;                                                                             \
        }                                                                                          \
    } while (0)
static const unsigned char aid[] = "MMI-test", cid[] = "phone-test";
struct sink {
    unsigned char key[32];
    unsigned count;
};
static int crypto_selftest_open_frame(void *opaque, const unsigned char nonce[12],
                                      const unsigned char aad[2], const unsigned char *sealed,
                                      size_t n, unsigned char *plain) {
    struct sink *s = opaque;
    return crypto_chacha20poly1305_open(s->key, nonce, aad, 2, sealed, n, plain);
}
static int crypto_selftest_receive_iap(void *opaque, const unsigned char *p, size_t n) {
    struct sink *s = opaque;
    if (n != 3 || memcmp(p, "iap", 3))
        return 0;
    s->count++;
    return 1;
}
static int crypto_selftest_start_verify(struct pair_verify_session *s, const unsigned char sk[64]) {
    unsigned char out[PAIR_VERIFY_SUB_MAX + 16];
    size_t n;
    memset(s, 0, sizeof(*s));
    return pair_verify_start(s, v_peer, v_fresh, sk, aid, 8, out, &n) && n == sizeof(v_m2) &&
           !memcmp(out, v_m2, n);
}
int crypto_selftest(void) {
    unsigned char seed[32], sk[64], pk[32], out[PAIR_VERIFY_SUB_MAX + 16], bad[128], key[32],
        zero[32] = {0};
    struct pair_verify_session s;
    struct iap2_tunnel_rx *rx = NULL;
    struct sink sink;
    size_t n, i, split;
    int rc = 0;
    memcpy(seed, v_identity_seed, 32);
    crypto_ed25519_key_pair(sk, pk, seed);
    CHECK(!memcmp(pk, v_identity_pk, 32));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!memcmp(s.own, v_own, 32));
    CHECK(!memcmp(s.shared, v_shared, 32));
    CHECK(!memcmp(s.read, zero, 32) && !memcmp(s.write, zero, 32));
    CHECK(pair_verify_finish(&s, v_m3, sizeof(v_m3), cid, 10, v_controller_pk));
    CHECK(s.state == 4);
    CHECK(!memcmp(s.read, v_read, 32) && !memcmp(s.write, v_write, 32));
    CHECK(iap2_tunnel_derive_read_key(s.shared, UINT64_MAX, crypto_hmac_sha512, NULL, key));
    CHECK(!memcmp(key, v_data, 32));
    CHECK(!pair_verify_finish(&s, v_m3, sizeof(v_m3), cid, 10, v_controller_pk));
    CHECK(s.state == 255 && !memcmp(s.shared, zero, 32));
    /* Every ciphertext/tag corruption must fail and erase all usable keys. */
    for (i = 0; i < sizeof(v_m3); i++) {
        CHECK(crypto_selftest_start_verify(&s, sk));
        memcpy(bad, v_m3, sizeof(v_m3));
        bad[i] ^= 1;
        CHECK(!pair_verify_finish(&s, bad, sizeof(v_m3), cid, 10, v_controller_pk));
        CHECK(s.state == 255 && !memcmp(s.shared, zero, 32) && !memcmp(s.read, zero, 32));
    }
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_finish(&s, v_m3, sizeof(v_m3), aid, 8, v_controller_pk));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_finish(&s, v_m3, sizeof(v_m3), cid, 10, v_identity_pk));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_finish(&s, v_bad_signature, sizeof(v_bad_signature), cid, 10,
                              v_controller_pk));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_finish(&s, v_duplicate, sizeof(v_duplicate), cid, 10, v_controller_pk));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_finish(&s, v_unknown, sizeof(v_unknown), cid, 10, v_controller_pk));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_finish(&s, v_truncated, sizeof(v_truncated), cid, 10, v_controller_pk));
    memset(&s, 0, sizeof(s));
    CHECK(!pair_verify_finish(&s, v_m3, sizeof(v_m3), cid, 10, v_controller_pk));
    memset(&s, 0, sizeof(s));
    CHECK(!pair_verify_start(&s, zero, v_fresh, sk, aid, 8, out, &n));
    CHECK(crypto_selftest_start_verify(&s, sk));
    CHECK(!pair_verify_start(&s, v_peer, v_fresh, sk, aid, 8, out, &n));
    rx = malloc(sizeof(*rx));
    CHECK(rx);
    for (split = 0; split <= sizeof(v_frame); split++) {
        memcpy(sink.key, v_data, 32);
        sink.count = 0;
        CHECK(iap2_tunnel_init(rx, crypto_selftest_open_frame, crypto_selftest_receive_iap, &sink));
        CHECK(iap2_tunnel_feed(rx, v_frame, split));
        CHECK(iap2_tunnel_feed(rx, v_frame + split, sizeof(v_frame) - split));
        CHECK(iap2_tunnel_finish(rx) && sink.count == 1);
        iap2_tunnel_clear(rx);
    }
    /* Repeated initialization is intentionally independent: API must not
     * accidentally use Monocypher's incremental key ratchet across records. */
    for (i = 0; i < 2; i++) {
        unsigned char nonce[12] = {0};
        CHECK(crypto_chacha20poly1305_open(v_data, nonce, v_frame, 2, v_frame + 2,
                                           sizeof(v_frame) - 2, out));
        CHECK(crypto_chacha20poly1305_seal(v_data, nonce, v_frame, 2, out, 35, bad));
        CHECK(!memcmp(bad, v_frame + 2, 51));
    }
done:
    if (rx) {
        iap2_tunnel_clear(rx);
        free(rx);
    }
    pair_verify_clear(&s);
    crypto_wipe(sk, sizeof(sk));
    crypto_wipe(key, sizeof(key));
    crypto_wipe(&sink, sizeof(sink));
    return rc;
}
#ifdef CRYPTO_SELFTEST_MAIN
#include <stdio.h>
int main(void) {
    int rc = crypto_selftest();
    printf("crypto_selftest=%s line=%d\n", rc ? "FAIL" : "PASS", rc);
    return !!rc;
}
#endif
