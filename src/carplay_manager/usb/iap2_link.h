#ifndef CM_USB_IAP2_LINK_H
#define CM_USB_IAP2_LINK_H
#include "../../common/iap2/iap2_core.h"
#include "../../common/iap2/iap2_control_codec.h"
/* Diagnostic profile policy, deliberately ACK-enabled for direct USB. These
 * are local choices, not recovered stock SYN parameters or universal limits. */
enum {
    CM_USB_WINDOW = 1,
    CM_USB_RETRANSMIT_MS = 2000,
    CM_USB_ACK_MS = 500,
    CM_USB_RETRY_COUNT = 4,
    CM_USB_ACK_COUNT = 1,
    CM_USB_CONTROL_SYNC_BYTES = IAP2_LINK_SYNC_SESSION_OFFSET + IAP2_LINK_SESSION_BYTES,
    CM_USB_SYNC_BYTES = CM_USB_CONTROL_SYNC_BYTES + IAP2_LINK_SESSION_BYTES,
    CM_USB_ACK_COUNT_OFFSET = 9,
    CM_USB_MARKER_RETRY_MS = 1000,
    CM_USB_SYNC_RETRY_MS = 500,
    CM_USB_TX_CAPACITY = 2 * IAP2_CORE_FRAME,
    CM_USB_PEER_SYNC_CAPACITY = IAP2_CORE_FRAME - IAP2_CORE_DATA_OVERHEAD,
    CM_USB_FRAME_LENGTH_HIGH = 2,
    CM_USB_FRAME_LENGTH_LOW = 3
};
/* Internal adapter failure policy, not iAP2 wire codes. */
enum cm_usb_failure { CM_USB_FAILURE_NONE, CM_USB_FAILURE_RETRY_EXHAUSTED };
struct cm_usb_link {
    struct iap2_core core;
    unsigned char output[CM_USB_TX_CAPACITY];
    unsigned char pending[IAP2_CORE_FRAME];
    unsigned char peer_sync[CM_USB_PEER_SYNC_CAPACITY];
    unsigned peer_sync_size;
    enum cm_usb_failure failure;
    unsigned output_size, ready, session_mode, session_ready;
    unsigned pending_size, data_queued, retries;
    unsigned application_ready, app_token, app_session, app_size, app_submitted, completed_token,
        last_app_token;
    unsigned char app_payload[IAP2_CORE_CSM];
    int (*application_control)(void *, const unsigned char *, unsigned);
    int (*application_file)(void *, unsigned, const unsigned char *, unsigned);
    void *application_context;
    uint64_t next_send, retransmit_at;
};
int cm_usb_application_queue(struct cm_usb_link *, unsigned token, unsigned session,
                             const unsigned char *, unsigned);
void cm_usb_link_init(struct cm_usb_link *);
int cm_usb_session_init(struct cm_usb_link *, const unsigned char *, unsigned);
void cm_usb_link_written(struct cm_usb_link *, uint64_t);
int cm_usb_auth_complete(struct cm_usb_link *, unsigned, const unsigned char *, unsigned);
int cm_usb_link_feed(struct cm_usb_link *, const unsigned char *, unsigned, uint64_t);
int cm_usb_link_tick(struct cm_usb_link *, uint64_t);
#endif
