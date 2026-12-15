#include "settings_packages.h"
#include <string.h>
void ap_settings_packages_init(struct ap_settings_packages *s) {
    memset(s, 0, sizeof(*s));
}
void ap_settings_packages_clear(struct ap_settings_packages *s) {
    volatile unsigned char *p = (volatile unsigned char *)s;
    for (size_t n = sizeof(*s); n; --n) {
        *p++ = 0;
    }
    s->failed = 1;
}
static int package_done(struct ap_settings_packages *s, ap_settings_output_fn output, void *owner) {
    static const unsigned char sync[AP_SETTINGS_TYPE_BYTES] = AP_SETTINGS_SYNC;
    s->packages++;
    if (!memcmp(s->header + AP_SETTINGS_TYPE_OFFSET, sync, sizeof(sync))) {
        unsigned char header[AP_SETTINGS_HEADER_BYTES] = {0};
        header[AP_SETTINGS_SIZE_BYTES - 1] = AP_SETTINGS_HEADER_BYTES;
        memcpy(header + AP_SETTINGS_TYPE_OFFSET, AP_SETTINGS_REPLY, sizeof(AP_SETTINGS_REPLY) - 1);
        memcpy(header + AP_SETTINGS_SEQUENCE_OFFSET, s->header + AP_SETTINGS_SEQUENCE_OFFSET,
               AP_SETTINGS_SEQUENCE_BYTES);
        if (!output(owner, header, sizeof(header))) {
            return 0;
        }
        s->replies++;
    }
    memset(s->header, 0, sizeof(s->header));
    s->header_used = 0;
    return 1;
}
int ap_settings_packages_feed(struct ap_settings_packages *s, const unsigned char *p, size_t n,
                              ap_settings_output_fn output, void *owner) {
    if (s->failed) {
        return 0;
    }
    if (!output || (n && !p)) {
        goto failed;
    }
    while (n) {
        size_t take;
        if (s->header_used < AP_SETTINGS_HEADER_BYTES) {
            size_t need = s->header_used < AP_SETTINGS_SIZE_BYTES ? AP_SETTINGS_SIZE_BYTES
                                                                  : AP_SETTINGS_HEADER_BYTES;
            take = need - s->header_used;
            if (take > n) {
                take = n;
            }
            memcpy(s->header + s->header_used, p, take);
            s->header_used += take;
            if (s->header_used == AP_SETTINGS_SIZE_BYTES) {
                uint32_t size = 0;
                for (unsigned i = 0; i < AP_SETTINGS_SIZE_BYTES; ++i) {
                    size = (size << 8) | s->header[i];
                }
                if (size < AP_SETTINGS_HEADER_BYTES || size > AP_SETTINGS_PACKAGE_MAX_BYTES) {
                    goto failed;
                }
                s->body_left = size - AP_SETTINGS_HEADER_BYTES;
            }
        } else {
            take = s->body_left < n ? s->body_left : n;
            s->body_left -= take;
        }
        p += take;
        n -= take;
        if (s->header_used == AP_SETTINGS_HEADER_BYTES && !s->body_left &&
            !package_done(s, output, owner)) {
            goto failed;
        }
    }
    return 1;
failed:
    ap_settings_packages_clear(s);
    return 0;
}
int ap_settings_packages_complete(const struct ap_settings_packages *s) {
    return !s->failed && !s->header_used && !s->body_left;
}
