/* Host-only independent OpenSSL 3 oracle. Emits synthetic public test vectors. */
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void emit(const char *name, const unsigned char *p, size_t n) {
    size_t i;
    printf("static const unsigned char %s[%lu]={", name, (unsigned long)n);
    for (i = 0; i < n; i++)
        printf("%s%u", i ? "," : "", p[i]);
    puts("};");
}
static EVP_PKEY *key(int type, const unsigned char seed[32], unsigned char pub[32]) {
    size_t n = 32;
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(type, NULL, seed, 32);
    assert(k && EVP_PKEY_get_raw_public_key(k, pub, &n) == 1 && n == 32);
    return k;
}
static void hkdf(const unsigned char *secret, const char *salt, const char *info,
                 unsigned char out[32]) {
    unsigned n = 64;
    unsigned char prk[64], hash[64], msg[128];
    size_t len = strlen(info);
    assert(HMAC(EVP_sha512(), salt, (int)strlen(salt), secret, 32, prk, &n) && n == 64);
    memcpy(msg, info, len);
    msg[len] = 1;
    assert(HMAC(EVP_sha512(), prk, 64, msg, len + 1, hash, &n) && n == 64);
    memcpy(out, hash, 32);
}
static void sign_data(EVP_PKEY *key, const unsigned char *msg, size_t n, unsigned char sig[64]) {
    size_t size = 64;
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    assert(ctx);
    assert(EVP_DigestSignInit(ctx, NULL, NULL, NULL, key) == 1);
    assert(EVP_DigestSign(ctx, sig, &size, msg, n) == 1 && size == 64);
    EVP_MD_CTX_free(ctx);
}
static void seal(const unsigned char key[32], const unsigned char nonce[12],
                 const unsigned char *ad, int ad_n, const unsigned char *msg, int n,
                 unsigned char *out) {
    int len = 0, tail = 0;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    assert(ctx);
    assert(EVP_EncryptInit_ex(ctx, EVP_chacha20_poly1305(), NULL, key, nonce) == 1);
    if (ad_n)
        assert(EVP_EncryptUpdate(ctx, NULL, &len, ad, ad_n) == 1);
    assert(EVP_EncryptUpdate(ctx, out, &len, msg, n) == 1 && len == n);
    assert(EVP_EncryptFinal_ex(ctx, out + len, &tail) == 1 && tail == 0);
    assert(EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, out + n) == 1);
    EVP_CIPHER_CTX_free(ctx);
}
int main(void) {
    unsigned char a[32], b[32], c[32], d[32], ap[32], bp[32], cp[32], dp[32];
    unsigned char shared[32], enc[32], read[32], write[32], data[32], msg[128], sub[128],
        sealed[160];
    unsigned char nonce[12] = {0}, frame[53] = {0}, aad[2] = {35, 0};
    const unsigned char aid[] = "MMI-test", cid[] = "phone-test";
    EVP_PKEY *ak, *bk, *ck, *dk;
    EVP_PKEY_CTX *ctx;
    size_t i, n = 32;
    for (i = 0; i < 32; i++) {
        a[i] = (unsigned char)i;
        b[i] = (unsigned char)(i + 32);
        c[i] = (unsigned char)(i + 64);
        d[i] = (unsigned char)(i + 96);
    }
    ak = key(EVP_PKEY_X25519, a, ap);
    bk = key(EVP_PKEY_X25519, b, bp);
    ck = key(EVP_PKEY_ED25519, c, cp);
    dk = key(EVP_PKEY_ED25519, d, dp);
    ctx = EVP_PKEY_CTX_new(ak, NULL);
    assert(ctx);
    assert(EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, bk) == 1);
    assert(EVP_PKEY_derive(ctx, shared, &n) == 1 && n == 32);
    EVP_PKEY_CTX_free(ctx);
    hkdf(shared, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info", enc);
    hkdf(shared, "Control-Salt", "Control-Write-Encryption-Key", read);
    hkdf(shared, "Control-Salt", "Control-Read-Encryption-Key", write);
    hkdf(shared, "DataStream-Salt18446744073709551615", "DataStream-Output-Encryption-Key", data);
    emit("v_fresh", a, 32);
    emit("v_peer", bp, 32);
    emit("v_own", ap, 32);
    emit("v_identity_seed", c, 32);
    emit("v_identity_pk", cp, 32);
    emit("v_controller_pk", dp, 32);
    emit("v_shared", shared, 32);
    emit("v_read", read, 32);
    emit("v_write", write, 32);
    emit("v_data", data, 32);
    memcpy(msg, ap, 32);
    memcpy(msg + 32, aid, 8);
    memcpy(msg + 40, bp, 32);
    sub[0] = 1;
    sub[1] = 8;
    memcpy(sub + 2, aid, 8);
    sub[10] = 10;
    sub[11] = 64;
    sign_data(ck, msg, 72, sub + 12);
    memcpy(nonce + 4, "PV-Msg02", 8);
    seal(enc, nonce, NULL, 0, sub, 76, sealed);
    emit("v_m2", sealed, 92);
    memcpy(msg, bp, 32);
    memcpy(msg + 32, cid, 10);
    memcpy(msg + 42, ap, 32);
    sub[0] = 1;
    sub[1] = 10;
    memcpy(sub + 2, cid, 10);
    sub[12] = 10;
    sub[13] = 64;
    sign_data(dk, msg, 74, sub + 14);
    memcpy(nonce + 4, "PV-Msg03", 8);
    seal(enc, nonce, NULL, 0, sub, 78, sealed);
    emit("v_m3", sealed, 94);
    /* Authentic AEAD but malformed/repeated TLV and bad signature fixtures. */
    sub[14] ^= 1;
    seal(enc, nonce, NULL, 0, sub, 78, sealed);
    emit("v_bad_signature", sealed, 94);
    sub[14] ^= 1;
    sub[78] = 1;
    sub[79] = 1;
    sub[80] = 'x';
    seal(enc, nonce, NULL, 0, sub, 81, sealed);
    emit("v_duplicate", sealed, 97);
    sub[78] = 42;
    seal(enc, nonce, NULL, 0, sub, 81, sealed);
    emit("v_unknown", sealed, 97);
    sub[79] = 10;
    seal(enc, nonce, NULL, 0, sub, 81, sealed);
    emit("v_truncated", sealed, 97);
    memset(sub, 0, 35);
    sub[3] = 35;
    memcpy(sub + 16, "comm", 4);
    memcpy(sub + 32, "iap", 3);
    memset(nonce, 0, 12);
    frame[0] = 35;
    seal(data, nonce, aad, 2, sub, 35, frame + 2);
    emit("v_frame", frame, 53);
    EVP_PKEY_free(ak);
    EVP_PKEY_free(bk);
    EVP_PKEY_free(ck);
    EVP_PKEY_free(dk);
    return 0;
}
