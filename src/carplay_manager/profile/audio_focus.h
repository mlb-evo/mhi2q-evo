#ifndef CARPLAY_AUDIO_FOCUS_H
#define CARPLAY_AUDIO_FOCUS_H
#include <stddef.h>
#include <stdint.h>
/* Internal provider result contract, not AirPlay wire values. */
enum cp_audio_focus_status {
    CP_AUDIO_FOCUS_LOST = -2,
    CP_AUDIO_FOCUS_FAILED = -1,
    CP_AUDIO_FOCUS_PENDING = 0,
    CP_AUDIO_FOCUS_GRANTED = 1
};
/* Roles are wai_pcm_role values. begin registers a stream and preparation deadline;
 * prepared publishes successful backend preparation; poll returns cp_audio_focus_status.
 * Speech uses microphone focus; announcement/telephony use main-output focus.
 * capture_enabled controls speech capture only. IDs identify the current stream.
 * Both transports use the DSI-backed implementation in dsicarplay_port.h: cancel
 * releases only the given media stream; capture requires the session modes to
 * report Siri recognizing. WLAN retains completed grants on ordinary teardown by
 * omitting cancel at its call site. */
struct cp_audio_focus {
    int (*begin)(void *, unsigned, uint64_t, uint64_t);
    int (*prepared)(void *, unsigned, uint64_t);
    int (*poll)(void *, unsigned, uint64_t, uint64_t);
    void (*cancel)(void *, unsigned, uint64_t);
    void *context;
    int (*capture_enabled)(void *, uint64_t);
};
#endif
