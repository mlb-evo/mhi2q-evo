#ifndef DSICARPLAY_TEXT_INPUT_NATIVE_H
#define DSICARPLAY_TEXT_INPUT_NATIVE_H
/* P5092 typed reply slot 10 -> COMM method 29, int32 state/validity. */
static void publish_text_input_locked(struct dsicarplay_provider *d, struct wd_client *c,
                                      void *iface) {
    if (!dsicarplay_text_input_pending_locked(d, c)) {
        return;
    }
    struct wd_native *n = d->native;
    unsigned bit = 1u << DM_ATTRIBUTE_TEXT_INPUT;
    uint64_t revision = d->text_input.revision, generation = d->generation;
    unsigned client = c->id, subscription = c->phone_subscription;
    int state = d->text_input.state;
    int validity =
        (d->text_input.valid ? DM_VALID : DM_INVALID) | ((c->confirm & bit) ? DM_CONFIRM : 0);
    int (*call)(void *, int, int) = (*(void ***)iface)[WD_REPLY_TEXT_INPUT_SLOT];
    struct wd_proxy retained;
    n->proxy_copy(&retained, &c->proxy);
    pthread_mutex_unlock(&d->mutex);
    int result = call(iface, state, validity);
    pthread_mutex_lock(&d->mutex);
    n->proxy_destroy(&retained);
    cp_log_printf("dsicarplay=text_input_reply client=%u state=%d validity=%d result=%d\n", client,
                  state, validity, result);
    if (c->id != client || d->stopping || generation != d->generation ||
        subscription != c->phone_subscription || !(c->notifications & bit)) {
        return;
    }
    if (result) {
        c->text_input_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
        return;
    }
    c->confirm &= ~bit;
    c->text_input_revision = revision;
    c->text_input_retry_after = 0;
}
#endif
