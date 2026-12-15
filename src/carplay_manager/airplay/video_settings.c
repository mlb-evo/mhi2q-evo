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
struct encrypted_output {
    struct ap_video_settings *settings;
    ap_settings_output_fn output;
    void *owner;
};
static int encrypted_reply(void *owner, const unsigned char *p, size_t n) {
    struct encrypted_output *out = owner;
    unsigned char wire[AP_SETTINGS_REPLY_BYTES];
    size_t used;
    return ap_record_seal(&out->settings->cipher, p, n, wire, sizeof(wire), &used) &&
           out->output(out->owner, wire, used);
}
int ap_video_settings_feed(struct ap_video_settings *s, const unsigned char *p, size_t n,
                           ap_settings_output_fn output, void *owner) {
    if (s->failed) {
        return 0;
    }
    if (!output || (n && !p)) {
        goto failed;
    }
    struct encrypted_output out = {s, output, owner};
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
            !ap_settings_packages_feed(&s->packages, s->plain, plain, encrypted_reply, &out)) {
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
    return !s->failed && !s->frame_used && ap_settings_packages_complete(&s->packages);
}
