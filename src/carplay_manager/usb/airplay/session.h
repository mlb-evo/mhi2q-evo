#ifndef USB_AIRPLAY_SESSION_H
#define USB_AIRPLAY_SESSION_H
#include "control.h"
#include "settings.h"
#include "../../session/event.h"
#include "../../session/channel.h"
#include "../../profile/commands.h"
#include "audio.h"
#include "../../session/video.h"
#include "../../session/streams.h"
#include "../../session/session.h"
#include "../../session/command.h"
#include "../../profile/audio_feedback.h"
#include "../../profile/hmi_platform.h"
#include "../../session/hmi.h"
#include "../../profile/screen_commands.h"
#include <netinet/in.h>
#define WIRED_COMMAND_PATH WC_PATH
#define WIRED_FEEDBACK_PATH WFB_PATH
enum { WIRED_SCREEN_MAIN, WIRED_SCREEN_CLUSTER, WIRED_SCREEN_COUNT };
#define WIRED_STREAM_COUNT (WIRED_SCREEN_COUNT + WIRED_AUDIO_COUNT)
/* Native adapter remains in the parent manager, outside this protocol module. */
struct usb_airplay_platform {
    struct cp_hmi_platform hmi;
    int (*alive)(void *);
    void (*withdraw)(void *);
    void *context;
    int (*bluetooth_handoff)(void *, const char *address);
    unsigned (*playback)(void *, uint64_t key, uint64_t stream, const struct cp_playback_command *,
                         uint64_t now);
    unsigned (*playback_poll)(void *, uint64_t key, uint64_t now);
    size_t (*playback_event)(void *, const unsigned char **, uint64_t *stream);
    size_t (*playback_reply)(void *, uint64_t key, const unsigned char **, uint64_t *stream);
    int (*playback_allowed)(void *);
    void (*playback_close)(void *, uint64_t stream);
};
/* Screen lane state lives in core.screen; the UUID comes from stream SETUP. */
struct usb_airplay_screen {
    char uuid[CP_SCREEN_UUID_BYTES];
};
struct usb_airplay_session {
    /* Transport-independent session state (session engine step 1). */
    struct cp_session core;
    struct usb_airplay_settings settings;
    struct usb_airplay_screen screen[WIRED_SCREEN_COUNT];
    struct usb_airplay_audio audio;
    const struct airplay_clock *clock;
    struct usb_airplay_platform platform;
    /* The event channel (shared queue model); it borrows the server's
     * event socket and is cleared at session stop. */
    struct cp_channel event;
    unsigned playback_pending, playback_event;
    struct ap_http_request playback_request;
    uint64_t playback_key;
    struct cp_playback_player player;
};
void usb_airplay_session_init(struct usb_airplay_session *);
void usb_airplay_session_stop(struct usb_airplay_session *);
/* One RECORD contract for both transports: native HMI requests are admitted
 * once RECORD is accepted; STARTED waits for its response to be delivered.
 * Stream SETUP needs only the completed session SETUP. */
int usb_airplay_session_ready(const struct usb_airplay_session *,
                              const struct usb_airplay_control *, int event_fd);
int usb_airplay_session_started(const struct usb_airplay_session *,
                                const struct usb_airplay_control *, int event_fd);
/* Owns post-bootstrap request processing and resources; sockets stay with server. */
int usb_airplay_session_request(struct usb_airplay_session *, struct usb_airplay_control *,
                                struct usb_airplay_control_owner, const struct sockaddr_in6 *local,
                                const struct sockaddr_in6 *peer, struct bp_writer *, uint64_t now);
int usb_airplay_session_tick(struct usb_airplay_session *, struct usb_airplay_control *,
                             int event_fd, struct bp_writer *, uint64_t now);
#endif
