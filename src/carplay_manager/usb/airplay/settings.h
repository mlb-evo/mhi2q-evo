#ifndef USB_AIRPLAY_SETTINGS_H
#define USB_AIRPLAY_SETTINGS_H
#include "../../airplay/settings_packages.h"
#include "../../airplay/setup.h"
#include "../../session/streams.h"
#include <netinet/in.h>
/* Internal per-tick work and queue limits, not wire format values. */
enum {
    USB_SETTINGS_LISTEN_BACKLOG = 1,
    USB_SETTINGS_IO_BYTES = 4096,
    USB_SETTINGS_TX_BYTES = 2 * USB_SETTINGS_IO_BYTES
};
struct usb_airplay_settings {
    struct ap_settings_packages packages;
    struct sockaddr_in6 local, peer;
    uint64_t usb_epoch, control_epoch;
    int listener, fd;
    unsigned port, configured, active;
    size_t tx_used, tx_sent;
    unsigned char tx[USB_SETTINGS_TX_BYTES];
};
void usb_airplay_settings_init(struct usb_airplay_settings *);
/* Called only after this control owner's MFi SAP and initial SETUP complete. */
int usb_airplay_settings_configure(struct usb_airplay_settings *, const struct sockaddr_in6 *,
                                   const struct sockaddr_in6 *, uint64_t usb_epoch,
                                   uint64_t control_epoch);
unsigned usb_airplay_settings_open(struct usb_airplay_settings *,
                                   const struct ap_setup_descriptor *, struct setup_stream *);
/* A stream close retains its authenticated binding; stop revokes it. */
void usb_airplay_settings_close(struct usb_airplay_settings *);
void usb_airplay_settings_stop(struct usb_airplay_settings *);
/* One bounded nonblocking pass; a channel failure never closes other media. */
void usb_airplay_settings_tick(struct usb_airplay_settings *, uint64_t usb_epoch,
                               uint64_t control_epoch);
#endif
