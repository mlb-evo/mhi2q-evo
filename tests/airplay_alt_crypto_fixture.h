/* Host oracle, not linked into firmware. CommonCrypto supplies actual AES-CTR
 * and SHA-512 while the target uses its verified libairplay exports. */
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonDigest.h>
static int32_t test_ctr_init(void *ctx, const void *key, const void *iv) {
    CCCryptorRef c = NULL;
    int32_t err = CCCryptorCreateWithMode(kCCEncrypt, kCCModeCTR, kCCAlgorithmAES, ccNoPadding, iv,
                                          key, 16, NULL, 0, 0, kCCModeOptionCTR_BE, &c);
    memcpy(ctx, &c, sizeof(c));
    return err;
}
static int32_t test_ctr_update(void *ctx, const void *in, size_t n, void *out) {
    CCCryptorRef c;
    size_t used = 0;
    memcpy(&c, ctx, sizeof(c));
    int32_t err = CCCryptorUpdate(c, in, n, out, n, &used);
    return err ? err : used == n ? 0 : -1;
}
static void test_ctr_final(void *ctx) {
    CCCryptorRef c;
    memcpy(&c, ctx, sizeof(c));
    CCCryptorRelease(c);
    vs_secure_wipe(ctx, sizeof(cp_aes_context));
}
static void test_derive(const void *master, size_t mn, const void *ks, size_t kn, const void *ivs,
                        size_t ivn, void *key, void *iv) {
    uint8_t digest[64];
    CC_SHA512_CTX c;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA512_Init(&c);
    CC_SHA512_Update(&c, ks, (CC_LONG)kn);
    CC_SHA512_Update(&c, master, (CC_LONG)mn);
    CC_SHA512_Final(digest, &c);
    memcpy(key, digest, 16);
    CC_SHA512_Init(&c);
    CC_SHA512_Update(&c, ivs, (CC_LONG)ivn);
    CC_SHA512_Update(&c, master, (CC_LONG)mn);
    CC_SHA512_Final(digest, &c);
    memcpy(iv, digest, 16);
#pragma clang diagnostic pop
    vs_secure_wipe(digest, sizeof(digest));
    vs_secure_wipe(&c, sizeof(c));
}
