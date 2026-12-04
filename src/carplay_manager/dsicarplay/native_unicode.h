#ifndef WCP_NATIVE_UNICODE_H
#define WCP_NATIVE_UNICODE_H
#include <stddef.h>
#include <stdint.h>
/* P5092 util::UnicodeString8, independently checked against the factory
 * deserializer and libutil utf8/copy/destructor. Not ipl::basic_string. */
enum {
    WCP_UNICODE_BYTES = 0x28,
    WCP_UNICODE_FLAGS_OFFSET = 6,
    WCP_UNICODE_LENGTH_OFFSET = 8,
    WCP_UNICODE_STORAGE_OFFSET = 12,
    WCP_UNICODE_REFERENCE_FLAG = 1,
    WCP_UNICODE_INLINE_BYTES = 16
};
struct wcp_unicode_api {
    void (*utf8)(void *result, const void *source);
    void (*destroy)(void *string);
};
/* Owned temporary, exact UTF-8 bytes, terminated output. Failure does not
 * modify output. No shallow copy of native mutexes or reference ownership. */
int wcp_unicode_copy(const struct wcp_unicode_api *, const void *source, char *out, size_t capacity,
                     size_t *length);
#endif
