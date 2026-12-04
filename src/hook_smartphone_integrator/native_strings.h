#ifndef SI_NATIVE_STRINGS_H
#define SI_NATIVE_STRINGS_H
#include "records.h"
#include <stddef.h>

enum {
    SI_NATIVE_STRING_BYTE_COUNT_OFFSET = 8,
    /* Same setString encoding/count/copy arguments as stock MD5's assignment
     * at 0x16d02c; no unconfirmed encoding name is inferred from the number. */
    SI_NATIVE_DIGEST_STRING_ENCODING = 2,
    SI_NATIVE_DIGEST_STRING_INFER_COUNT = 0,
    SI_NATIVE_DIGEST_STRING_COPY_FLAG = 0
};
struct si_native_string_api {
    /* ARM return-by-value: r0 is owned result, r1 is original string. */
    void (*utf8)(void *result, const void *source);
    const unsigned char *(*bytes)(const void *string, unsigned offset);
    void (*destroy)(void *string);
    void (*set)(void *string, const char *bytes, unsigned encoding, unsigned count, unsigned copy);
};
/* Copy from an owned UTF-8 temporary; never borrow the mutable native row's
 * storage beyond the call. Failed/truncated conversion leaves outputs intact.
 * Caller supplies fingerprint-verified native functions on the SI thread. */
int si_native_string_utf8_copy(const struct si_native_string_api *api, const void *source,
                               unsigned char *bytes, size_t capacity, size_t *size);
/* Prepared digest is a complete 32-byte lowercase ASCII string. */
int si_native_string_address(const struct si_native_string_api *api, void *string,
                             const char *address);
#endif
