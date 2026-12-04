#ifndef CARPLAY_SESSION_COMMAND_H
#define CARPLAY_SESSION_COMMAND_H
#include "../airplay/plist.h"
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
#endif
