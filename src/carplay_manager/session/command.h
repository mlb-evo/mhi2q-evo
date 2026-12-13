#ifndef CARPLAY_SESSION_COMMAND_H
#define CARPLAY_SESSION_COMMAND_H
#include "../airplay/plist.h"
#include "../airplay/playback.h"
#include "../profile/hmi_platform.h"
/* An incoming /command, one rule for USB and WLAN: text input and phone
 * modes go to the native HMI platform; the transport handles diagnostics
 * and a Bluetooth handoff to a validated device address. */
struct cp_command_policy {
    /* A well-formed command (optional diagnostics). */
    void (*received)(void *, const struct bp_view *, const unsigned char *type, size_t);
    void (*bluetooth)(void *, const char *address);
};
/* The reply status; hmi may be NULL (text input then answers 503). */
unsigned cp_command_dispatch(const unsigned char *, size_t, const struct cp_command_policy *,
                             const struct cp_hmi_platform *, const char *channel, void *);

/* A Playback V2 /command bound by X-Apple-StreamID: outer {params: {data}}
 * whose data is a serialized inner player plist with a string type. The
 * inner view borrows the request body. */
struct cp_playback_command {
    struct bp_view inner;
    enum ap_playback_message message;
    const unsigned char *type;
    size_t type_size;
    unsigned message_id_present;
    uint64_t message_id;
};
void cp_playback_log_parameters(const struct bp_view *, unsigned params);
/* Recognized top-level playback control, outside the nested stream envelope. */
int cp_playback_control_parse(const unsigned char *, size_t, struct cp_playback_command *);
int cp_playback_command_parse(const unsigned char *, size_t, struct cp_playback_command *);
/* The receiver-side player. A NULL player answers 503; internal status zero
 * means deferred work whose transport must poll before replying. */
struct cp_playback_player {
    void *context;
    unsigned (*message)(void *, uint64_t stream_id, const struct cp_playback_command *);
};
/* The reply status of one bound message: 400 malformed, 503 without a
 * player, else the player's status. */
unsigned cp_playback_command_dispatch(const unsigned char *, size_t, uint64_t stream_id,
                                      const struct cp_playback_player *, const char *channel);
#endif
