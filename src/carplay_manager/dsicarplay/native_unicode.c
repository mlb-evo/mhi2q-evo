#include "native_unicode.h"
#include "../../common/utf8.h"
#include <string.h>

int wcp_unicode_copy(const struct wcp_unicode_api *api, const void *source, char *out,
                     size_t capacity, size_t *length) {
    union {
        uint64_t alignment;
        unsigned char bytes[WCP_UNICODE_BYTES];
    } temporary;
    uint32_t n;
    const unsigned char *raw;
    const void *reference;
    int ok = 0;
    if (!api || !api->utf8 || !api->destroy || !source || !out || !capacity || !length)
        return 0;
    api->utf8(&temporary, source);
    memcpy(&n, temporary.bytes + WCP_UNICODE_LENGTH_OFFSET, sizeof(n));
    raw = temporary.bytes + WCP_UNICODE_STORAGE_OFFSET;
    if (temporary.bytes[WCP_UNICODE_FLAGS_OFFSET] & WCP_UNICODE_REFERENCE_FLAG) {
        memcpy(&reference, raw, sizeof(reference));
        raw = NULL;
        if (reference)
            memcpy(&raw, reference, sizeof(raw));
    }
    if (n < capacity &&
        ((temporary.bytes[WCP_UNICODE_FLAGS_OFFSET] & WCP_UNICODE_REFERENCE_FLAG) ||
         n < WCP_UNICODE_INLINE_BYTES) &&
        (raw || !n) && wcp_utf8_valid(raw, n)) {
        if (n)
            memcpy(out, raw, n);
        out[n] = 0;
        *length = n;
        ok = 1;
    }
    api->destroy(&temporary);
    return ok;
}
