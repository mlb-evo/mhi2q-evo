#ifndef CM_USB_IAP2_IDENTITY_H
#define CM_USB_IAP2_IDENTITY_H
#include <sys/types.h>
#include <signal.h>
#include "../../common/iap2/iap2_identity.h"
enum cm_usb_identity_field {
    CM_USB_ID_TRANSPORT_ID = 0,
    CM_USB_ID_NAME = 1,
    CM_USB_ID_SUPPORTS_IAP2 = 2,
    /* Literal stock child 3. Reference calls it an interface number, while
     * the P5092 builder produces it from a boolean; semantics not established. */
    CM_USB_ID_STOCK_CHILD3 = 3,
    CM_USB_ID_SUPPORTS_CARPLAY = 4
};
enum {
    CM_USB_ID_TRANSPORT = 1,
    CM_USB_ID_STOCK_CHILD3_VALUE = 1,
    CM_USB_ID_POWER_SOURCE = 2,
    CM_USB_ID_CURRENT_MA = 0,
    CM_USB_ID_PROFILE_BYTES = 512,
    CM_IDENTITY_PATH_BYTES = 128,
    CM_IDENTITY_TIMEOUT_MS = 25000
};
#define CM_IDENTITY_TEMP_FORMAT "/tmp/carplay-manager-id-%ld"
/* Identity-only source from the independent live helper. No historical values. */
unsigned cm_usb_identity(const unsigned char *, unsigned, unsigned char *, unsigned);
/* Same list used for Identification and authenticated parent forwarding. */
int cm_usb_message_received(unsigned);
int cm_usb_identity_child(const char *, unsigned char *, unsigned, volatile sig_atomic_t *);
#endif
