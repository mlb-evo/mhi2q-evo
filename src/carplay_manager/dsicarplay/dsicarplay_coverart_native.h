/* P5092 ResourceLocator reply: proxy vtable 0x12488 slot9 -> 0x1052c,
 * packet21. Serializer 0x3810 reads int32 id+0 and SharedPtr url+4.
 * Independently matched to the saved Java reply/ResourceLocator serializers. */
#ifndef DSICARPLAY_COVERART_NATIVE_H
#define DSICARPLAY_COVERART_NATIVE_H
struct wd_coverart_wire {
    int id;
    struct wd_shared url;
};
#ifdef __QNXNTO__
typedef char wd_coverart_layout[(sizeof(struct wd_coverart_wire) == 0x10 &&
                                 offsetof(struct wd_coverart_wire, url) == 0x4)
                                    ? 1
                                    : -1];
#endif
static void release_coverart(void *pointer, void *owner) {
    struct wd_native *n = owner;
    struct wd_coverart_wire *w = pointer;
    n->shared_destroy(&w->url);
    free(w);
}
static void publish_coverart_locked(struct dsicarplay_provider *d, struct wd_client *c,
                                    void *iface) {
    if (!dsicarplay_coverart_pending_locked(d, c)) {
        return;
    }
    struct wd_native *n = d->native;
    unsigned bit = 1u << DM_ATTRIBUTE_COVERART;
    uint64_t revision = d->coverart.revision, epoch = d->phone_epoch;
    int validity =
        (d->coverart.valid ? DM_VALID : DM_INVALID) | ((c->confirm & bit) ? DM_CONFIRM : 0);
    struct wd_shared value = {0};
    if (d->coverart.valid) {
        struct wd_coverart_wire *w = calloc(1, sizeof(*w));
        if (!w)
            goto allocation_failed;
        /* Preserve every CRC bit in the native/Java signed int32 picture ID. */
        memcpy(&w->id, &d->coverart.id, sizeof(w->id));
        n->string_create(&w->url, d->coverart.path, WD_SHARED_TEXT_ENCODING);
        if (!w->url.pointer) {
            release_coverart(w, n);
            goto allocation_failed;
        }
        n->shared_init(&value, w, release_coverart, n);
    }
    struct wd_proxy retained;
    unsigned client = c->id, subscription = c->phone_subscription;
    int (*call)(void *, const void *, int) = (*(void ***)iface)[WD_REPLY_COVERART_SLOT];
    n->proxy_copy(&retained, &c->proxy);
    pthread_mutex_unlock(&d->mutex);
    int result = call(iface, &value, validity);
    n->shared_destroy(&value);
    pthread_mutex_lock(&d->mutex);
    n->proxy_destroy(&retained);
    cp_log_printf(
        "dsicarplay=coverart_reply client=%u epoch=%llu revision=%llu validity=%d result=%d\n",
        client, (unsigned long long)epoch, (unsigned long long)revision, validity, result);
    if (c->id != client || d->stopping || epoch != d->phone_epoch ||
        subscription != c->phone_subscription || !(c->notifications & bit))
        return;
    if (result) {
        c->coverart_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
        return;
    }
    c->confirm &= ~bit;
    c->coverart_revision = revision;
    c->coverart_retry_after = 0;
    pthread_cond_broadcast(&d->condition);
    return;
allocation_failed:
    cp_log_puts("dsicarplay=coverart_reply_failed reason=allocation");
    c->coverart_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
}
#endif
