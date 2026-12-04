#ifndef BT_SDP_CAPTURE_H
#define BT_SDP_CAPTURE_H
#include <string.h>
#define SDP_CAPTURE_MAX 1024u
/* Caller serializes accesses. Never store the SDK's borrowed pointers. */
struct sdp_capture {
    unsigned count, matched, event, status, error, length, copy_ok;
    unsigned char data[SDP_CAPTURE_MAX];
};
static void sdp_capture_event(struct sdp_capture *c, int matched, unsigned event, unsigned status,
                              unsigned error, const void *data, unsigned length) {
    if (c->count != ~0u)
        ++c->count;
    if (c->count != 1)
        return;
    c->matched = matched != 0;
    c->event = event;
    c->status = status;
    c->error = error;
    if (!matched)
        return;
    if (event != 0x46) {
        c->copy_ok = 1;
        return;
    }
    c->length = length;
    if (length > SDP_CAPTURE_MAX || (length && !data))
        return;
    if (length)
        memcpy(c->data, data, length);
    c->copy_ok = 1;
}
#endif
