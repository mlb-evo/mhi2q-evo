#include "native_strings.h"
#include "p5092_md5.h"
#include <stdint.h>
#include <string.h>

union native_string_temporary {
    uint64_t alignment;
    unsigned char bytes[SI_NATIVE_STRING_BYTES];
};
int si_native_string_utf8_copy(const struct si_native_string_api *api, const void *source,
                               unsigned char *bytes, size_t capacity, size_t *size) {
    union native_string_temporary temporary;
    const unsigned char *raw;
    uint32_t count;
    int ok = 0;
    if (!api || !api->utf8 || !api->bytes || !api->destroy || !source || !bytes || !size)
        return 0;
    /* utf8 constructs a real object with a mutex/ref-count; do not zero-copy it
     * to another native object or invoke a destructor on unconstructed storage. */
    api->utf8(&temporary, source);
    memcpy(&count, temporary.bytes + SI_NATIVE_STRING_BYTE_COUNT_OFFSET, sizeof(count));
    if (count <= capacity) {
        raw = api->bytes(&temporary, 0);
        if (raw || !count) {
            if (count)
                memcpy(bytes, raw, count);
            *size = count;
            ok = 1;
        }
    }
    api->destroy(&temporary);
    return ok;
}
int si_native_string_address(const struct si_native_string_api *api, void *string,
                             const char *address) {
    size_t i;
    if (!api || !api->set || !string || !address)
        return 0;
    for (i = 0; i < SI_MD5_ADDRESS_BYTES; i++) {
        if (!((address[i] >= '0' && address[i] <= '9') || (address[i] >= 'a' && address[i] <= 'f')))
            return 0;
    }
    if (address[SI_MD5_ADDRESS_BYTES])
        return 0;
    api->set(string, address, SI_NATIVE_DIGEST_STRING_ENCODING, SI_NATIVE_DIGEST_STRING_INFER_COUNT,
             SI_NATIVE_DIGEST_STRING_COPY_FLAG);
    return 1;
}
