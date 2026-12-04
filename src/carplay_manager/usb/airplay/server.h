#ifndef USB_AIRPLAY_SERVER_H
#define USB_AIRPLAY_SERVER_H
#include "control.h"
#include "session.h"
#include "mdns.h"
#include "../../airplay/plist.h"
#include "../../airplay/clock.h"
#include <netinet/in.h>
#define WIRED_USB_INTERFACE "carplay0"
/* Observed stock control port; auxiliary ports are allocated by the kernel. */
enum {
    WIRED_USB_CONTROL_PORT = 5000,
    WIRED_SERVER_BACKLOG = 1,
    WIRED_SERVER_IO_BYTES = 4096,
    WIRED_INTERFACE_TIMEOUT_MS = 10000,
    WIRED_INTERFACE_RETRY_MS = 100,
    WIRED_SETUP_RESPONSE_FIELDS = 3
};
#define WIRED_SETUP_EVENT_PORT "eventPort"
#define WIRED_SETUP_ENABLED_FEATURES "enabledFeatures"
struct usb_airplay_server {
    struct usb_airplay_control control;
    struct usb_airplay_session session;
    struct carplay_info_device info;
    /* Newest HMI configuration; each control session freezes its own copy. */
    struct dm_configuration configuration;
    uint64_t configuration_generation;
    struct usb_airplay_mdns mdns;
    unsigned usb_bound;
    struct bp_writer writer;
    struct sockaddr_in6 local, peer;
    uint64_t usb_epoch, next_control_epoch;
    struct airplay_clock clock;
    int listener, connection, event_listener, event_connection, timing, error;
    unsigned port, event_port, timing_port, active, resources, ready_logged, ended;
    /* Diagnostics: answered and dropped timing requests. */
    unsigned timing_replies, timing_dropped;
    /* Receiver-side NTP client toward the phone's SETUP timingPort. */
    uint64_t timing_request_at;
    unsigned timing_requests, timing_responses, timing_send_errors, timing_synced_logged;
    const char *helper;
};
void usb_airplay_server_init(struct usb_airplay_server *);
/* Explicit address permits real loopback tests; production selects only the
 * UP carplay0 link-local IPv6 address and its live interface index. */
int usb_airplay_server_open(struct usb_airplay_server *, const struct sockaddr_in6 *, unsigned port,
                            uint64_t usb_epoch, unsigned usb_authenticated, const char *helper);
int usb_airplay_server_open_carplay0(struct usb_airplay_server *, uint64_t usb_epoch,
                                     const char *helper);
int usb_airplay_server_tick(struct usb_airplay_server *, uint64_t usb_epoch,
                            unsigned usb_authenticated, uint64_t now_ms);
/* Records a newer generation and offers it to the open control session. */
int usb_airplay_server_configure(struct usb_airplay_server *, const struct dm_configuration *,
                                 uint64_t generation, uint64_t now_ms);
void usb_airplay_server_stop(struct usb_airplay_server *, uint64_t now_ms);
/* Continue after stop/failure until the retained SAP child is reaped. */
int usb_airplay_server_reap(struct usb_airplay_server *, uint64_t now_ms);
#endif
