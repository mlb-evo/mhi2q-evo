#ifndef DSICARPLAY_UI_NATIVE_H
#define DSICARPLAY_UI_NATIVE_H
/* P5092 COMM method 47, adapter slot 12: optional UnicodeString SharedPtr,
 * then caller proxy. Copy the URL before the native callback returns. */
static void request_ui_url(void *self, const struct wd_shared *url, const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct dm_request q = {0};
    q.kind = DM_COMMAND_UI_URL;
    q.client = caller_id(d, proxy);
    q.url_present = url && url->pointer;
    enum wd_error error = !q.client                                  ? WD_ERR_CLIENT_UNKNOWN
                          : !copy_text(d, url, q.url, sizeof(q.url)) ? WD_ERR_INVALID_ARGUMENTS
                                                                     : dsicarplay_admit(d, &q);
    /* URLs can contain phone numbers or other private application data. */
    cp_log_printf("dsicarplay=rpc name=requestUI2 client=%u url_present=%u accepted=%d reason=%s\n",
                  q.client, q.url_present, error == WD_OK, dsicarplay_error_name(error));
    if (error != WD_OK) {
        dsicarplay_complete_request(d, q.client, q.kind, error, 0, 0);
    }
}
#endif
