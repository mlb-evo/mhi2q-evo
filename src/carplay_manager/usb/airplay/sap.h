#ifndef USB_AIRPLAY_SAP_H
#define USB_AIRPLAY_SAP_H
#include "mfi_sap_session_client.h"
/* et=16 and 16-byte ekey/eiv are the captured P5092 wired profile. */
enum { WIRED_AIRPLAY_ENCRYPTION_MFI_SAP = 16 };
enum usb_airplay_sap_state {
    WIRED_SECURITY_IDLE,
    WIRED_SECURITY_AUTH_PENDING,
    WIRED_SECURITY_AUTH_READY,
    WIRED_SECURITY_KEY_PENDING,
    WIRED_SECURITY_KEY_READY,
    WIRED_SECURITY_CLOSING,
    WIRED_SECURITY_FAILED
};
struct usb_airplay_sap {
    struct mss_client client;
    enum usb_airplay_sap_state state;
    uint64_t epoch;
    unsigned char auth_request[MFI_SAP_REQUEST_SIZE];
    unsigned char key[MSS_KEY_BYTES], iv[MSS_IV_BYTES], encrypted_key[MSS_KEY_BYTES];
};
/* Single event-loop owner. No listener or media start is performed here. */
void usb_airplay_sap_init(struct usb_airplay_sap *);
int usb_airplay_sap_clear(struct usb_airplay_sap *);
int usb_airplay_sap_auth(struct usb_airplay_sap *, const char *helper, uint64_t epoch,
                         const unsigned char *, unsigned size, uint64_t now_ms);
int usb_airplay_sap_setup(struct usb_airplay_sap *, uint64_t epoch, unsigned encryption_type,
                          const unsigned char *ekey, unsigned key_size, const unsigned char *iv,
                          unsigned iv_size, uint64_t now_ms);
/* 0 pending/idle, 1 completed phase, -1 fully reaped failure. */
int usb_airplay_sap_poll(struct usb_airplay_sap *, uint64_t epoch, uint64_t now_ms);
int usb_airplay_sap_auth_response(const struct usb_airplay_sap *, uint64_t epoch, unsigned char *,
                                  unsigned capacity, unsigned *size);
int usb_airplay_sap_keys(const struct usb_airplay_sap *, uint64_t epoch,
                         unsigned char key[MSS_KEY_BYTES], unsigned char iv[MSS_IV_BYTES]);
void usb_airplay_sap_stop(struct usb_airplay_sap *, uint64_t now_ms);
#endif
