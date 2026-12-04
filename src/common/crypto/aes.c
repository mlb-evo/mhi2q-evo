#include "aes.h"
#include <string.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonCryptor.h>
static int32_t ctr_init(void *context, const void *key, const void *iv) {
    memset(context, 0, sizeof(cp_aes_context));
    return CCCryptorCreateWithMode(kCCEncrypt, kCCModeCTR, kCCAlgorithmAES, ccNoPadding, iv, key,
                                   CP_AES_KEY_BYTES, NULL, 0, 0, kCCModeOptionCTR_BE,
                                   (CCCryptorRef *)context);
}
static int32_t ctr_update(void *context, const void *in, size_t n, void *out) {
    size_t written = 0;
    return CCCryptorUpdate(*(CCCryptorRef *)context, in, n, out, n, &written) || written != n ? -1
                                                                                              : 0;
}
static void ctr_final(void *context) {
    if (*(CCCryptorRef *)context) {
        CCCryptorRelease(*(CCCryptorRef *)context);
    }
    volatile uint8_t *p = context;
    size_t n = sizeof(cp_aes_context);
    while (n--) {
        *p++ = 0;
    }
}
#else
#include <dlfcn.h>
#include <pthread.h>
static pthread_once_t once = PTHREAD_ONCE_INIT;
static cp_aes_ctr_api loaded;
static void load(void) {
    /* Exported P5092 ABI; no screen/session implementation is invoked. */
    void *library = dlopen("libairplay.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        return;
    }
    void *p = dlsym(library, "AES_CTR_Init");
    memcpy(&loaded.init, &p, sizeof(p));
    p = dlsym(library, "AES_CTR_Update");
    memcpy(&loaded.update, &p, sizeof(p));
    p = dlsym(library, "AES_CTR_Final");
    memcpy(&loaded.final, &p, sizeof(p));
}
#endif
int cp_aes_ctr_load(cp_aes_ctr_api *api) {
    if (!api) {
        return -1;
    }
#ifdef __APPLE__
    api->init = ctr_init;
    api->update = ctr_update;
    api->final = ctr_final;
#else
    pthread_once(&once, load);
    api->init = loaded.init;
    api->update = loaded.update;
    api->final = loaded.final;
#endif
    return api->init && api->update && api->final ? 0 : -1;
}
