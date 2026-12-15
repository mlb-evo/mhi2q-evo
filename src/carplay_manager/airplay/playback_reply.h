#ifndef AIRPLAY_PLAYBACK_REPLY_H
#define AIRPLAY_PLAYBACK_REPLY_H
#include "playback.h"
#include "plist.h"
/* Local bounded retention policy, not AirPlay limits. No request-body pointers
 * survive dispatch. Correlation values retain their original scalar type. */
enum { AP_PLAYBACK_SCALAR_BYTES = 512, AP_PLAYBACK_REPLY_BYTES = 4096 };
struct ap_playback_scalar {
    size_t size;
    unsigned char bytes[AP_PLAYBACK_SCALAR_BYTES];
};
struct ap_playback_reply {
    enum ap_playback_message message;
    unsigned requested;
    struct ap_playback_scalar message_id, property;
};
/* Native state; unknown fields are omitted, never inferred from command targets. */
struct ap_playback_state {
    unsigned ready, playing, position_known, duration_known;
    unsigned position_ms, duration_ms;
};
enum {
    AP_PLAYBACK_NOTIFY_PLAYING = 1,
    AP_PLAYBACK_NOTIFY_PAUSED = 2,
    AP_PLAYBACK_NOTIFY_ERROR = 3
};
int ap_playback_load_encode(const struct ap_playback_scalar *, uint64_t, const char *,
                            unsigned char *, size_t, size_t *);
int ap_playback_event_encode(unsigned event, const struct ap_playback_scalar *, unsigned char *,
                             size_t, size_t *);
int ap_playback_scalar_capture(struct ap_playback_scalar *, const struct bp_view *, unsigned);
int ap_playback_reply_capture(struct ap_playback_reply *, const struct bp_view *,
                              enum ap_playback_message);
/* 1 success (size zero for messages that need no response), 0 encoding failure.
 * Output is the outer /command envelope with the serialized inner player plist. */
int ap_playback_reply_encode(const struct ap_playback_reply *,
                             const struct ap_playback_scalar *uuid,
                             const struct ap_playback_state *, unsigned char *, size_t, size_t *);
#endif
