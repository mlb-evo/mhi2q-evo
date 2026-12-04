#include "p5092_md5.h"
#include <string.h>

union md5_storage {
    uint64_t alignment;
    uint32_t words[SI_MD5_ENGINE_WORDS];
};
#if UINTPTR_MAX == UINT32_MAX
typedef char md5_storage_must_match[sizeof(union md5_storage) == 104 ? 1 : -1];
typedef char digest_storage_must_match[sizeof(struct si_md5_digest) == 12 ? 1 : -1];
#endif

int si_md5_address(const struct si_md5_api *api, const unsigned char *serial, size_t size,
                   char address[SI_MD5_ADDRESS_BYTES + 1]) {
    static const char hex[] = "0123456789abcdef";
    union md5_storage engine;
    const struct si_md5_digest *digest;
    char result[SI_MD5_ADDRESS_BYTES + 1];
    size_t i;
    int ok;
    if (!api || !api->construct || !api->destroy || !api->update || !api->digest || !serial ||
        !address || !size || size > SI_MD5_SERIAL_MAX_BYTES || memchr(serial, 0, size)) {
        return 0;
    }
    memset(&engine, 0, sizeof(engine));
    api->construct(&engine);
    api->update(&engine, serial, (unsigned)size);
    digest = api->digest(&engine);
    ok = digest && digest->data && digest->size == SI_MD5_DIGEST_BYTES;
    if (ok) {
        for (i = 0; i < SI_MD5_DIGEST_BYTES; i++) {
            result[i * SI_MD5_HEX_PER_BYTE] = hex[digest->data[i] >> 4];
            result[i * SI_MD5_HEX_PER_BYTE + 1] = hex[digest->data[i] & 15];
        }
        result[SI_MD5_ADDRESS_BYTES] = 0;
    }
    api->destroy(&engine);
    if (ok)
        memcpy(address, result, sizeof(result));
    return ok;
}
