/* BT auth adapter: rejection trace, application dispatch and SDK slot storage.
 * Transitions and reply construction are shared with network iAP2. */
static inline void iap2_bt_auth_handle_message(struct iap2_bt_link *p, const unsigned char *m,
                                               unsigned n) {
    unsigned id = iap2_core_read_u16(m + 4);
    if (id == IAP2_MSG_IDENTIFICATION_REJECTED) {
        unsigned at = 6;
        p->reject_count = 0;
        p->reject_invalid = 0;
        while (at < n) {
            unsigned length;
            if (n - at < 4 || (length = iap2_core_read_u16(m + at)) < 4 || length > n - at ||
                p->reject_count == 32) {
                p->reject_invalid = 1;
                break;
            }
            p->reject_tags[p->reject_count++] = iap2_core_read_u16(m + at + 2);
            at += length;
        }
    }
    if (p->application_message && id != IAP2_MSG_IDENTIFICATION_REJECTED &&
        id != IAP2_MSG_AUTHENTICATION_FAILED) {
        p->application_message(p, id, m + 6, n - 6);
    }
    if (!iap2_bt_link_auth_stop_code(p)) {
        (void)iap2_core_handle_control_message(&p->core, m, n);
    }
}
static inline void iap2_bt_auth_backend_result(struct iap2_bt_link *p, int okay,
                                               const unsigned char *data, unsigned n) {
    unsigned kind = p->core.backend_request;
    if (iap2_bt_link_error_code(p) || iap2_bt_link_auth_stop_code(p)) {
        return;
    }
    p->core.backend_request = 0;
    (void)iap2_core_complete_auth_backend(&p->core, kind, okay, data, n);
}
static inline void iap2_bt_auth_tick(struct iap2_bt_link *p) {
    unsigned slot, n;
    if (iap2_bt_link_auth_stop_code(p) || iap2_bt_link_error_code(p) || p->core.auth_failure ||
        p->core.waiting || !p->core.reply_size) {
        return;
    }
    if (p->next_slot == IAP2_BT_LINK_TX) {
        iap2_bt_link_stop_auth(p, IAP2_BT_ERROR_TX_SLOT_LIMIT);
        return;
    }
    slot = p->next_slot;
    n = iap2_core_prepare_reply(&p->core, p->tx[slot], IAP2_BT_LINK_TX_BYTES);
    if (!n) {
        return;
    }
    p->next_slot++;
    p->tx_size[slot] = n;
    if (p->core.reply_offset == p->core.reply_size) {
        p->core.reply_size = 0;
    }
}
