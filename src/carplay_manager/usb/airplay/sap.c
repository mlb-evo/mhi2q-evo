#include "sap.h"
#include "../../../common/async_log.h"
#include <errno.h>
#include <string.h>
static void erase_keys(struct usb_airplay_sap *s) {
    mss_wipe(s->auth_request, sizeof(s->auth_request));
    mss_wipe(s->key, sizeof(s->key));
    mss_wipe(s->iv, sizeof(s->iv));
    mss_wipe(s->encrypted_key, sizeof(s->encrypted_key));
}
void usb_airplay_sap_init(struct usb_airplay_sap *s) {
    mss_wipe(s, sizeof(*s));
    mss_client_init(&s->client);
}
int usb_airplay_sap_clear(struct usb_airplay_sap *s) {
    if (!mss_client_clear(&s->client))
        return 0;
    usb_airplay_sap_init(s);
    return 1;
}
void usb_airplay_sap_stop(struct usb_airplay_sap *s, uint64_t now) {
    erase_keys(s);
    mss_client_cancel(&s->client, now);
    s->state = WIRED_SECURITY_CLOSING;
}
static int current(struct usb_airplay_sap *s, uint64_t epoch, uint64_t now) {
    if (!epoch || epoch != s->epoch) {
        erase_keys(s);
        mss_client_poll(&s->client, epoch, now);
        s->state = WIRED_SECURITY_FAILED;
        errno = ESTALE;
        return 0;
    }
    return 1;
}
int usb_airplay_sap_auth(struct usb_airplay_sap *s, const char *helper, uint64_t epoch,
                         const unsigned char *p, unsigned size, uint64_t now) {
    if (!epoch || !p || size != MFI_SAP_REQUEST_SIZE || p[0] != MFI_SAP_REQUEST_PREFIX) {
        errno = EINVAL;
        return 0;
    }
    if ((s->state == WIRED_SECURITY_AUTH_PENDING || s->state == WIRED_SECURITY_AUTH_READY) &&
        epoch == s->epoch && !s->client.error && !memcmp(p, s->auth_request, size))
        return 1;
    if (s->state != WIRED_SECURITY_IDLE) {
        errno = EBUSY;
        return 0;
    }
    s->epoch = epoch;
    memcpy(s->auth_request, p, size);
    if (!mss_client_start(&s->client, helper, epoch, now) ||
        !mss_client_request(&s->client, epoch, MSS_EXCHANGE, p, size, now)) {
        mss_client_cancel(&s->client, now);
        erase_keys(s);
        s->state = WIRED_SECURITY_FAILED;
        return 0;
    }
    s->state = WIRED_SECURITY_AUTH_PENDING;
    cp_log_puts("wired_sap=exchange_started");
    return 1;
}
int usb_airplay_sap_setup(struct usb_airplay_sap *s, uint64_t epoch, unsigned type,
                          const unsigned char *ekey, unsigned key_size, const unsigned char *iv,
                          unsigned iv_size, uint64_t now) {
    if (!current(s, epoch, now))
        return 0;
    if (type != WIRED_AIRPLAY_ENCRYPTION_MFI_SAP || !ekey || !iv || key_size != MSS_KEY_BYTES ||
        iv_size != MSS_IV_BYTES) {
        errno = EINVAL;
        return 0;
    }
    if (s->state == WIRED_SECURITY_KEY_READY) {
        /* A retransmitted initial SETUP must not advance SAP's CTR again. */
        if (!memcmp(ekey, s->encrypted_key, key_size) && !memcmp(iv, s->iv, iv_size))
            return 1;
        errno = EALREADY;
        return 0;
    }
    if (s->state != WIRED_SECURITY_AUTH_READY) {
        errno = EBUSY;
        return 0;
    }
    if (!mss_client_request(&s->client, epoch, MSS_DECRYPT, ekey, key_size, now))
        return 0;
    mss_wipe(s->auth_request, sizeof(s->auth_request));
    memcpy(s->iv, iv, iv_size);
    memcpy(s->encrypted_key, ekey, key_size);
    s->state = WIRED_SECURITY_KEY_PENDING;
    cp_log_puts("wired_sap=key_decrypt_started");
    return 1;
}
int usb_airplay_sap_poll(struct usb_airplay_sap *s, uint64_t epoch, uint64_t now) {
    if (s->state == WIRED_SECURITY_IDLE)
        return 0;
    int result = mss_client_poll(&s->client, epoch, now);
    if (s->state == WIRED_SECURITY_CLOSING) {
        if (!s->client.pid) {
            usb_airplay_sap_clear(s);
            return 0;
        }
        return 0;
    }
    if (s->client.error) {
        erase_keys(s);
        if (s->state != WIRED_SECURITY_FAILED)
            cp_log_printf("wired_sap=failed stage=%s errno=%d\n", s->client.stage, s->client.error);
        s->state = WIRED_SECURITY_FAILED;
        return result;
    }
    if (result == 1 && s->state == WIRED_SECURITY_AUTH_PENDING) {
        s->state = WIRED_SECURITY_AUTH_READY;
        cp_log_puts("wired_sap=exchange_complete context_retained=1");
    } else if (result == 1 && s->state == WIRED_SECURITY_KEY_PENDING) {
        const unsigned char *p;
        unsigned size;
        if (!mss_client_result(&s->client, &p, &size) || size != sizeof(s->key)) {
            mss_client_cancel(&s->client, now);
            erase_keys(s);
            s->state = WIRED_SECURITY_FAILED;
            return 0;
        }
        memcpy(s->key, p, size);
        mss_client_discard_result(&s->client);
        s->state = WIRED_SECURITY_KEY_READY;
        cp_log_puts("wired_sap=key_ready media_ready=0");
    }
    return result;
}
int usb_airplay_sap_auth_response(const struct usb_airplay_sap *s, uint64_t epoch,
                                  unsigned char *out, unsigned capacity, unsigned *size) {
    const unsigned char *p;
    unsigned n;
    if (epoch != s->epoch || s->state != WIRED_SECURITY_AUTH_READY || !out || !size ||
        !mss_client_result(&s->client, &p, &n) || n > capacity)
        return 0;
    memcpy(out, p, n);
    *size = n;
    return 1;
}
int usb_airplay_sap_keys(const struct usb_airplay_sap *s, uint64_t epoch,
                         unsigned char key[MSS_KEY_BYTES], unsigned char iv[MSS_IV_BYTES]) {
    if (!epoch || epoch != s->epoch || s->state != WIRED_SECURITY_KEY_READY || s->client.error ||
        !key || !iv)
        return 0;
    memcpy(key, s->key, sizeof(s->key));
    memcpy(iv, s->iv, sizeof(s->iv));
    return 1;
}
