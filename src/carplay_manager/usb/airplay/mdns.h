#ifndef USB_AIRPLAY_MDNS_H
#define USB_AIRPLAY_MDNS_H
#include "../../profile/info.h"
#include "../../dnssd/runtime.h"
#include <netinet/in.h>
#define WIRED_MDNS_LIBRARY CP_DNSSD_LIBRARY
#ifndef WIRED_MDNS_DAEMON
#define WIRED_MDNS_DAEMON CP_DNSSD_DAEMON
#endif
#ifndef WIRED_MDNS_RUNTIME
#define WIRED_MDNS_RUNTIME CP_DNSSD_RUNTIME
#endif
#ifndef WIRED_MDNS_PIDFILE
#define WIRED_MDNS_PIDFILE WIRED_MDNS_RUNTIME "/mdnsd.pid"
#endif
#ifndef WIRED_MDNS_SOCKET
#define WIRED_MDNS_SOCKET CP_DNSSD_SOCKET
#endif
#define WIRED_MDNS_SERVICE "_airplay._tcp"
#define WIRED_MDNS_DOMAIN "local."
#define WIRED_MDNS_TXT_DEVICE "deviceid"
#define WIRED_MDNS_TXT_FEATURES "features"
#define WIRED_MDNS_TXT_FLAGS "flags"
#define WIRED_MDNS_FLAGS_TEXT "0x4"
#define WIRED_MDNS_TXT_MODEL "model"
#define WIRED_MDNS_TXT_VERSION "srcvers"
enum {
    WIRED_MDNS_NAME_BYTES = 64,
    WIRED_MDNS_TXT_BYTES = 256,
    WIRED_MDNS_ADDRESS_TTL_SECONDS = 120,
    WIRED_MDNS_RETRY_MS = 2000,
    WIRED_MDNS_START_TIMEOUT_MS = 10000,
    WIRED_MDNS_STOP_TIMEOUT_MS = 1000
};
struct usb_airplay_mdns {
    struct cp_dnssd_client dns;
    struct cp_dnssd_daemon daemon;
    struct sockaddr_in6 local;
    uint64_t started_ms, retry_ms;
    unsigned port, started;
    char host[WIRED_MDNS_NAME_BYTES], instance[WIRED_MDNS_NAME_BYTES];
    unsigned char txt[WIRED_MDNS_TXT_BYTES];
    uint16_t txt_size;
};
/* A test fixture can supply a library path; production always uses the stock
 * library. It may start a foreground child in the USB worker process group;
 * shutdown signals only that owned child, never a pre-existing daemon. */
int usb_airplay_mdns_open(struct usb_airplay_mdns *, const char *library,
                          const struct sockaddr_in6 *, unsigned port,
                          const struct carplay_info_device *);
int usb_airplay_mdns_tick(struct usb_airplay_mdns *, uint64_t now_ms);
void usb_airplay_mdns_stop(struct usb_airplay_mdns *, uint64_t now_ms);
int usb_airplay_mdns_reap(struct usb_airplay_mdns *, uint64_t now_ms);
#endif
