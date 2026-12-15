/* host-tests image only: a Linux stand-in for the AES-CTR exports of the
 * P5092 libairplay.so that src/common/crypto/aes.c loads on non-Apple hosts
 * (macOS uses CommonCrypto). The context is the caller's cp_aes_context;
 * this stand-in keeps an OpenSSL cipher context pointer at its start.
 * Counter: 128-bit big-endian, as CommonCrypto kCCModeOptionCTR_BE. */
#include <openssl/evp.h>
#include <stdint.h>
#include <string.h>

int32_t AES_CTR_Init(void *context, const void *key, const void *iv) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    memset(context, 0, sizeof(ctx));
    if (!ctx || EVP_EncryptInit_ex(ctx, EVP_aes_128_ctr(), NULL, key, iv) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }
    memcpy(context, &ctx, sizeof(ctx));
    return 0;
}

int32_t AES_CTR_Update(void *context, const void *in, size_t n, void *out) {
    EVP_CIPHER_CTX *ctx;
    int written = 0;
    memcpy(&ctx, context, sizeof(ctx));
    if (!ctx || n > INT32_MAX || EVP_EncryptUpdate(ctx, out, &written, in, (int)n) != 1 ||
        (size_t)written != n) {
        return -1;
    }
    return 0;
}

void AES_CTR_Final(void *context) {
    EVP_CIPHER_CTX *ctx;
    memcpy(&ctx, context, sizeof(ctx));
    EVP_CIPHER_CTX_free(ctx);
    memset(context, 0, sizeof(ctx));
}
