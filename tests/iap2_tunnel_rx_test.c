/* Host OpenSSL oracle. Synthetic key/data only; never linked into HU probe. */
#include "../src/carplay_manager/wlan/iap2_tunnel_rx.h"
#include "../src/common/iap2/iap2_tunnel_key.h"
#include "iap2_tunnel_key_vectors.h"
#include <assert.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdlib.h>
#include <string.h>
static struct iap2_tunnel_rx rx;
static unsigned char key[32], wire[140000], plain[IAP2_TUNNEL_PACKAGE_MAX],
    received[IAP2_TUNNEL_PACKAGE_MAX];
static size_t used, calls;
static int reject;
static unsigned hmac_calls, fail_hmac;
static int hmac512(void *opaque, const unsigned char *k, size_t kn, const unsigned char *p,
                   size_t pn, unsigned char digest[64]) {
    unsigned n = 0;
    (void)opaque;
    hmac_calls++;
    if (hmac_calls == fail_hmac) {
        memset(digest, 0xa5, 64);
        return 0;
    }
    return HMAC(EVP_sha512(), k, (int)kn, p, pn, digest, &n) != NULL && n == 64;
}
static int open_frame(void *opaque, const unsigned char nonce[12], const unsigned char aad[2],
                      const unsigned char *sealed, size_t n, unsigned char *out) {
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int size = 0, last = 0, ok;
    (void)opaque;
    assert(c && n >= 16);
    calls++;
    assert(EVP_DecryptInit_ex(c, EVP_chacha20_poly1305(), NULL, key, nonce) == 1);
    assert(EVP_DecryptUpdate(c, NULL, &size, aad, 2) == 1);
    assert(EVP_DecryptUpdate(c, out, &size, sealed, (int)n - 16) == 1);
    assert(size == (int)n - 16);
    assert(EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, (void *)(sealed + n - 16)) == 1);
    ok = EVP_DecryptFinal_ex(c, out + size, &last);
    EVP_CIPHER_CTX_free(c);
    return ok == 1;
}
static int sink(void *opaque, const unsigned char *p, size_t n) {
    (void)opaque;
    if (reject)
        return 0;
    assert(n <= sizeof(received) - used);
    memcpy(received + used, p, n);
    used += n;
    return 1;
}
static size_t seal(unsigned char *out, const unsigned char *in, size_t n, uint64_t counter) {
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    unsigned char nonce[12] = {0};
    unsigned i;
    int size, last;
    assert(c && n <= 65535);
    out[0] = (unsigned char)n;
    out[1] = (unsigned char)(n >> 8);
    for (i = 0; i < 8; i++)
        nonce[4 + i] = (unsigned char)(counter >> (i * 8));
    assert(EVP_EncryptInit_ex(c, EVP_chacha20_poly1305(), NULL, key, nonce) == 1);
    assert(EVP_EncryptUpdate(c, NULL, &size, out, 2) == 1);
    assert(EVP_EncryptUpdate(c, out + 2, &size, in, (int)n) == 1);
    assert(size == (int)n);
    assert(EVP_EncryptFinal_ex(c, out + 2 + size, &last) == 1 && !last);
    assert(EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, out + 2 + n) == 1);
    EVP_CIPHER_CTX_free(c);
    return n + 18;
}
static void put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}
static size_t package(unsigned char *p, const void *body, size_t n, int comm) {
    memset(p, 0, 32);
    put32(p, (uint32_t)n + 32);
    put32(p + 16, comm ? 0x636f6d6d : 0x70696e67);
    if (n)
        memcpy(p + 32, body, n);
    return n + 32;
}
static void reset(void) {
    used = calls = 0;
    reject = 0;
    assert(iap2_tunnel_init(&rx, open_frame, sink, NULL));
}
int main(void) {
    size_t n, a, i, j;
    unsigned char byte = 1;
    for (i = 0; i < 32; i++)
        key[i] = (unsigned char)i;
    for (i = 0; i < sizeof(key_vectors) / sizeof(key_vectors[0]); i++) {
        unsigned char derived[32];
        hmac_calls = fail_hmac = 0;
        assert(iap2_tunnel_derive_read_key(key, key_vectors[i].seed, hmac512, NULL, derived));
        assert(hmac_calls == 2 && !memcmp(derived, key_vectors[i].key, 32));
    }
    for (i = 1; i <= 2; i++) {
        unsigned char derived[32];
        hmac_calls = 0;
        fail_hmac = (unsigned)i;
        assert(!iap2_tunnel_derive_read_key(key, 0, hmac512, NULL, derived));
        for (j = 0; j < 32; j++)
            assert(!derived[j]);
    }
    /* A package split between AEAD records; every possible TCP split. */
    n = package(plain, "hello", 5, 1);
    a = seal(wire, plain, 3, 0);
    n = a + seal(wire + a, plain + 3, n - 3, 1);
    for (i = 0; i <= n; i++) {
        reset();
        assert(iap2_tunnel_feed(&rx, wire, i));
        assert(iap2_tunnel_feed(&rx, wire + i, n - i));
        assert(used == 5 && !memcmp(received, "hello", 5) && calls == 2);
        assert(iap2_tunnel_finish(&rx));
        assert(!iap2_tunnel_feed(&rx, &byte, 1));
    }
    reset();
    for (i = 0; i < n; i++)
        assert(iap2_tunnel_feed(&rx, wire + i, 1));
    assert(used == 5 && iap2_tunnel_finish(&rx));
    /* Coalesced known/unknown packages inside one authenticated frame. */
    n = package(plain, "one", 3, 1);
    n += package(plain + n, "ignore", 6, 0);
    n += package(plain + n, "two", 3, 1);
    n = seal(wire, plain, n, 0);
    reset();
    assert(iap2_tunnel_feed(&rx, wire, n));
    assert(used == 6 && !memcmp(received, "onetwo", 6));
    assert(iap2_tunnel_finish(&rx));
    /* Every ciphertext/tag byte tampered: zero unauthenticated iAP delivery. */
    for (i = 2; i < n; i++) {
        reset();
        wire[i] ^= 1;
        assert(!iap2_tunnel_feed(&rx, wire, n));
        wire[i] ^= 1;
        assert(rx.error == IAP2_TUNNEL_AUTH && !used && !iap2_tunnel_feed(&rx, wire, n));
        for (j = 0; j < sizeof(rx.plain); j++)
            assert(rx.plain[j] == 0);
    }
    reset();
    reject = 1;
    assert(!iap2_tunnel_feed(&rx, wire, n));
    assert(rx.error == IAP2_TUNNEL_SINK && !used);
    for (i = 1; i < n; i++) {
        reset();
        assert(iap2_tunnel_feed(&rx, wire, i));
        assert(!iap2_tunnel_finish(&rx));
        assert(rx.error == IAP2_TUNNEL_TRUNCATED);
    }
    /* An authenticated frame may still carry an incomplete/invalid package. */
    n = package(plain, "hi", 2, 1);
    n = seal(wire, plain, n - 1, 0);
    reset();
    assert(iap2_tunnel_feed(&rx, wire, n));
    assert(!used && !iap2_tunnel_finish(&rx));
    put32(plain, 31);
    n = seal(wire, plain, 4, 0);
    reset();
    assert(!iap2_tunnel_feed(&rx, wire, n));
    assert(rx.error == IAP2_TUNNEL_PACKAGE);
    put32(plain, IAP2_TUNNEL_PACKAGE_MAX + 1);
    n = seal(wire, plain, 4, 0);
    reset();
    assert(!iap2_tunnel_feed(&rx, wire, n));
    /* Replay with the wrong counter cannot authenticate. */
    n = seal(wire, plain, 0, 1);
    reset();
    assert(!iap2_tunnel_feed(&rx, wire, n));
    assert(rx.error == IAP2_TUNNEL_AUTH);
    n = seal(wire, plain, 0, UINT64_MAX);
    a = seal(wire + n, plain, 0, 0);
    reset();
    rx.counter = UINT64_MAX;
    assert(iap2_tunnel_feed(&rx, wire, n));
    assert(rx.exhausted && calls == 1);
    assert(!iap2_tunnel_feed(&rx, wire + n, a));
    assert(rx.error == IAP2_TUNNEL_COUNTER && calls == 1);
    /* Implementation maximum package spanning two maximum-sized TCP records. */
    memset(plain, 0x5a, sizeof(plain));
    memset(plain, 0, 32);
    put32(plain, IAP2_TUNNEL_PACKAGE_MAX);
    put32(plain + 16, 0x636f6d6d);
    n = seal(wire, plain, 65535, 0);
    n += seal(wire + n, plain + 65535, sizeof(plain) - 65535, 1);
    reset();
    assert(iap2_tunnel_feed(&rx, wire, n));
    assert(used == IAP2_TUNNEL_PACKAGE_MAX - 32 && iap2_tunnel_finish(&rx));
    for (i = 0; i < used; i++)
        assert(received[i] == 0x5a);
    iap2_tunnel_clear(&rx);
    assert(rx.closed && !rx.open && !rx.iap);
    assert(!iap2_tunnel_init(&rx, NULL, sink, NULL));
    assert(rx.error == IAP2_TUNNEL_STATE);
    return 0;
}
