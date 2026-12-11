#include "video_settings.h"
#include "../../common/crypto/crypto_primitives.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <string.h>
void ap_video_settings_clear(struct ap_video_settings *s) {
    crypto_wipe(s, sizeof(*s));
    s->failed = 1;
}
void ap_video_settings_init(struct ap_video_settings *s, const unsigned char *read,
                            const unsigned char *write) {
    memset(s, 0, sizeof(*s));
    ap_record_init(&s->cipher, read, write);
    s->frame_need = AP_RECORD_LENGTH_BYTES;
}
static int package_done(struct ap_video_settings *s, ap_settings_output_fn output, void *owner) {
    static const unsigned char sync[AP_SETTINGS_TYPE_BYTES] = AP_SETTINGS_SYNC;
    s->packages++;
    if (!memcmp(s->header + AP_SETTINGS_TYPE_OFFSET, sync, sizeof(sync))) {
        unsigned char header[AP_SETTINGS_HEADER_BYTES] = {0}, wire[AP_SETTINGS_REPLY_BYTES];
        size_t used;
        header[AP_SETTINGS_SIZE_BYTES - 1] = AP_SETTINGS_HEADER_BYTES;
        memcpy(header + AP_SETTINGS_TYPE_OFFSET, AP_SETTINGS_REPLY, sizeof(AP_SETTINGS_REPLY) - 1);
        memcpy(header + AP_SETTINGS_SEQUENCE_OFFSET, s->header + AP_SETTINGS_SEQUENCE_OFFSET,
               AP_SETTINGS_SEQUENCE_BYTES);
        if (!ap_record_seal(&s->cipher, header, sizeof(header), wire, sizeof(wire), &used) ||
            !output(owner, wire, used)) {
            return 0;
        }
        s->replies++;
    }
    crypto_wipe(s->header, sizeof(s->header));
    s->header_used = 0;
    return 1;
}
static int packages(struct ap_video_settings *s, const unsigned char *p, size_t n,
                    ap_settings_output_fn output, void *owner) {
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
                    return 0;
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
            return 0;
        }
    }
    return 1;
}
int ap_video_settings_feed(struct ap_video_settings *s, const unsigned char *p, size_t n,
                           ap_settings_output_fn output, void *owner) {
    if (s->failed) {
        return 0;
    }
    if (!output || (n && !p)) {
        goto failed;
    }
    while (n) {
        size_t take = s->frame_need - s->frame_used, used, plain;
        if (take > n) {
            take = n;
        }
        memcpy(s->frame + s->frame_used, p, take);
        s->frame_used += take;
        p += take;
        n -= take;
        if (s->frame_used != s->frame_need) {
            continue;
        }
        if (s->frame_need == AP_RECORD_LENGTH_BYTES) {
            s->frame_need = AP_RECORD_OVERHEAD_BYTES + s->frame[0] + ((size_t)s->frame[1] << 8);
            continue;
        }
        if (ap_record_open(&s->cipher, s->frame, s->frame_used, s->plain, sizeof(s->plain), &used,
                           &plain) != 1 ||
            !packages(s, s->plain, plain, output, owner)) {
            goto failed;
        }
        crypto_wipe(s->plain, plain);
        crypto_wipe(s->frame, s->frame_used);
        s->frame_used = 0;
        s->frame_need = AP_RECORD_LENGTH_BYTES;
    }
    return 1;
failed:
    ap_video_settings_clear(s);
    return 0;
}
int ap_video_settings_complete(const struct ap_video_settings *s) {
    return !s->failed && !s->frame_used && !s->header_used && !s->body_left;
}
