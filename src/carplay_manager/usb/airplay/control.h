#ifndef USB_AIRPLAY_CONTROL_H
#define USB_AIRPLAY_CONTROL_H
#include "../../session/session.h"
#include "../../session/channel.h"
#include "../../session/parameter.h"
#include "../../session/profile.h"
#include "screen_keys.h"
#include "../../profile/info.h"
#include "../../airplay/http.h"
#include "../../../common/airplay/stream.h"
/* Local controller bounds/timeouts, not recovered Apple requirements. */
enum {
    WIRED_CONTROL_HEADER_BYTES = 512,
    WIRED_CONTROL_BODY_BYTES = AP_HTTP_MAX - WIRED_CONTROL_HEADER_BYTES,
    WIRED_CONTROL_HELPER_PATH_BYTES = 1024,
    WIRED_DIAGNOSTIC_NAME_BYTES = CP_PARAMETER_LOG_NAME_BYTES,
    WIRED_DIAGNOSTIC_DEPTH = 3,
    WIRED_DIAGNOSTIC_NODES = 32
};
#define WIRED_CONTROL_TYPE_XML "text/x-apple-plist+xml"
#define WIRED_CONTROL_AUTH_PATH "/auth-setup"
#define WIRED_CONTROL_TYPE_BYTES "application/octet-stream"
#define WIRED_CONTROL_TYPE_PLIST AP_HTTP_TYPE_BINARY_PLIST
#define WIRED_CONTROL_FIELD_ET "et"
#define WIRED_CONTROL_FIELD_EKEY "ekey"
#define WIRED_CONTROL_FIELD_EIV "eiv"
#define WIRED_CONTROL_FIELD_TIMING_PORT "timingPort"
#define WIRED_CONTROL_LINE_END "\r\n"
#define WIRED_CONTROL_LINE_END_BYTES (sizeof(WIRED_CONTROL_LINE_END) - 1)
/* Replies are queued on the shared channel and pipelined requests are parsed
 * at once (the WLAN rule, user-approved 2026-11-10); only the pending states
 * (helper work, server resources, a request lent to the session layer) hold
 * the input. */
enum usb_airplay_control_state {
    WIRED_CONTROL_DETACHED,
    WIRED_CONTROL_WAIT_AUTH,
    WIRED_CONTROL_AUTH_PENDING,
    WIRED_CONTROL_WAIT_SETUP,
    WIRED_CONTROL_KEY_PENDING,
    WIRED_CONTROL_SETUP_PREPARED,
    WIRED_CONTROL_READY,
    WIRED_CONTROL_SESSION_PENDING,
    WIRED_CONTROL_STOPPING,
    WIRED_CONTROL_FAILED
};
/* The request a reply answers, with the protocol the reply mirrors. */
struct usb_airplay_control_request {
    struct ap_http_request request;
    char protocol[sizeof(AP_HTTP_HTTP_VERSION)];
};
struct usb_airplay_control_owner {
    uint64_t usb_epoch, control_epoch;
    unsigned usb_authenticated;
};
struct usb_airplay_control {
    /* The session state (phase, RECORD milestones, /info profile), owned by
     * the session. The owner sets it after init and before open; clear keeps
     * it. WIRED_CONTROL_* stays the channel I/O state: pending helper results
     * and writes in flight. */
    struct cp_session *session;
    struct usb_airplay_sap security;
    struct usb_airplay_control_owner owner;
    enum usb_airplay_control_state state;
    struct carplay_info_device info;
    struct dm_configuration configuration;
    unsigned profile_unavailable;
    struct bp_writer info_writer;
    /* The request being handled, and a stream SETUP whose reply the session
     * layer deferred (answered later, while other requests proceed). */
    struct usb_airplay_control_request current, deferred;
    unsigned have_deferred;
    uint64_t now_ms, progress_ms;
    int error;
    unsigned alt_screen, view_areas, main_buffered, video_playback, setup_seen;
    uint16_t timing_port;
    const char *stage;
    char helper[WIRED_CONTROL_HELPER_PATH_BYTES];
    /* Socket I/O stays with the server; the channel holds the buffers. */
    struct cp_channel channel;
};
/* Bounded structural diagnostics. Strings/data are summarized, not dumped. */
void usb_airplay_control_log_plist(const char *source, const struct bp_view *, unsigned object);
/* Single event-loop owner. Caller supplies an authenticated USB/control owner,
 * receives socket bytes and writes TX bytes; this module opens no listener.
 * A completed socket write is not evidence of phone acceptance. */
void usb_airplay_control_init(struct usb_airplay_control *);
int usb_airplay_control_clear(struct usb_airplay_control *);
int usb_airplay_control_open(struct usb_airplay_control *, const char *helper,
                             struct usb_airplay_control_owner, uint64_t now_ms);
/* Snapshot live USB identity and validated HMI geometry/input before /info. */
int usb_airplay_control_set_device(struct usb_airplay_control *, struct usb_airplay_control_owner,
                                   const struct carplay_info_device *,
                                   const struct dm_configuration *, uint64_t now_ms);
/* A newer HMI configuration generation: applied until /info or SETUP, then
 * deferred to the next control session. An invalid one before the freeze
 * makes /info answer 503, as on WLAN. */
int usb_airplay_control_configure(struct usb_airplay_control *, struct usb_airplay_control_owner,
                                  const struct dm_configuration *, uint64_t generation,
                                  uint64_t now_ms);
int usb_airplay_control_feed(struct usb_airplay_control *, struct usb_airplay_control_owner,
                             const unsigned char *, size_t, uint64_t now_ms);
int usb_airplay_control_poll(struct usb_airplay_control *, struct usb_airplay_control_owner,
                             uint64_t now_ms);
int usb_airplay_control_tx(struct usb_airplay_control *, struct usb_airplay_control_owner,
                           uint64_t now_ms, const unsigned char **, size_t *);
/* Commit only the byte count actually written to the same owner's socket. */
int usb_airplay_control_sent(struct usb_airplay_control *, struct usb_airplay_control_owner, size_t,
                             uint64_t now_ms);
/* Initial SETUP waits in SETUP_PREPARED. Caller must allocate real session
 * resources and supply its complete response plist; no ports are fabricated. */
int usb_airplay_control_setup_response(struct usb_airplay_control *,
                                       struct usb_airplay_control_owner, const unsigned char *,
                                       size_t, uint64_t now_ms);
/* Borrow a request the control lent to the session layer until a reply
 * consumes it; pipelined requests wait only until that reply is queued. */
int usb_airplay_control_session_request(struct usb_airplay_control *,
                                        struct usb_airplay_control_owner,
                                        const struct ap_http_request **, const unsigned char **,
                                        uint64_t now_ms);
/* Request body diagnostics: kind, size and redacted plist fields. */
void usb_airplay_control_log_request(const char *source, const struct ap_http_request *,
                                     const unsigned char *body);
/* Parks the lent request whose reply the session layer deferred; its reply
 * comes later through session_reply while the input continues. */
int usb_airplay_control_session_defer(struct usb_airplay_control *,
                                      struct usb_airplay_control_owner, uint64_t now_ms);
/* The request the next session reply answers (lent, else deferred). */
const struct ap_http_request *usb_airplay_control_reply_request(const struct usb_airplay_control *);
/* As session_response, with a content type (NULL: binary plist). */
int usb_airplay_control_session_reply(struct usb_airplay_control *,
                                      struct usb_airplay_control_owner, unsigned status,
                                      const char *type, const unsigned char *body, size_t,
                                      uint64_t now_ms);
int usb_airplay_control_session_response(struct usb_airplay_control *,
                                         struct usb_airplay_control_owner, unsigned status,
                                         const unsigned char *, size_t, uint64_t now_ms);
int usb_airplay_control_screen_keys(struct usb_airplay_control *, struct usb_airplay_control_owner,
                                    uint64_t stream_id, unsigned char key[WIRED_SCREEN_KEY_BYTES],
                                    unsigned char iv[WIRED_SCREEN_IV_BYTES], uint64_t now_ms);
void usb_airplay_control_stop(struct usb_airplay_control *, uint64_t now_ms);
#endif
