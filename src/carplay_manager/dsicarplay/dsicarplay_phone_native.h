/* Private implementation shared with the mock-COMM ownership tests. */
#ifndef DSICARPLAY_PHONE_NATIVE_H
#define DSICARPLAY_PHONE_NATIVE_H
#include "../airplay/clock.h"
/* Verified factory serializers: Telephony 0x2f3c, Calls 0x38d8. Every
 * nested string/element is an owned SharedPtr; the COMM proxy may retain it. */
struct wd_telephony_wire {
    int signal, registration;
    unsigned char airplane;
    struct wd_shared carrier;
};
struct wd_call_wire {
    struct wd_shared remote, name;
    int status, direction;
    struct wd_shared uuid;
};
#ifdef __QNXNTO__
typedef char wd_telephony_offsets[(sizeof(struct wd_telephony_wire) == 0x18 &&
                                   offsetof(struct wd_telephony_wire, carrier) == 0x0c)
                                      ? 1
                                      : -1];
typedef char wd_call_offsets[(sizeof(struct wd_call_wire) == 0x2c &&
                              offsetof(struct wd_call_wire, status) == 0x18 &&
                              offsetof(struct wd_call_wire, uuid) == 0x20)
                                 ? 1
                                 : -1];
#endif
static void release_telephony(void *p, void *owner) {
    struct wd_native *n = owner;
    struct wd_telephony_wire *w = p;
    n->shared_destroy(&w->carrier);
    free(w);
}
static void release_call(void *p, void *owner) {
    struct wd_native *n = owner;
    struct wd_call_wire *w = p;
    n->shared_destroy(&w->remote);
    n->shared_destroy(&w->name);
    n->shared_destroy(&w->uuid);
    free(w);
}
static int telephony_create(struct wd_native *n, struct wd_shared *out,
                            const struct iap2_phone_communications *phone) {
    struct wd_telephony_wire *w = calloc(1, sizeof(*w));
    if (!w)
        return 0;
    /* Signal and registration enums are independently identical in the stock
     * converter, not assumed from their TLV IDs. */
    w->signal = (int)phone->signal;
    w->registration = (int)phone->registration;
    w->airplane = (unsigned char)phone->airplane;
    n->string_create(&w->carrier, phone->carrier, WD_SHARED_TEXT_ENCODING);
    if (!w->carrier.pointer) {
        release_telephony(w, n);
        return 0;
    }
    n->shared_init(out, w, release_telephony, n);
    return 1;
}
static int calls_create(struct wd_native *n, struct wd_shared *out,
                        const struct iap2_phone_calls *calls) {
    struct wd_array *a = calloc(1, sizeof(*a));
    if (!a)
        return 0;
    if (calls->count) {
        a->items = calloc(calls->count, sizeof(*a->items));
        if (!a->items) {
            free(a);
            return 0;
        }
    }
    for (unsigned i = 0; i < calls->count; ++i) {
        const struct iap2_phone_call *in = &calls->items[i];
        struct wd_call_wire *w = calloc(1, sizeof(*w));
        if (!w) {
            release_array(a, n);
            return 0;
        }
        w->status = dsicarplay_call_status(in->status);
        w->direction = dsicarplay_call_direction(in->direction);
        n->string_create(&w->remote, in->remote, WD_SHARED_TEXT_ENCODING);
        n->string_create(&w->name, in->name, WD_SHARED_TEXT_ENCODING);
        n->string_create(&w->uuid, in->uuid, WD_SHARED_TEXT_ENCODING);
        if (!w->remote.pointer || !w->name.pointer || !w->uuid.pointer) {
            release_call(w, n);
            release_array(a, n);
            return 0;
        }
        n->shared_init(&a->items[i], w, release_call, n);
        ++a->count;
    }
    n->shared_init(out, a, release_array, n);
    return 1;
}
static void publish_phone_locked(struct dsicarplay_provider *d, struct wd_client *c, void *iface) {
    struct wd_native *n = d->native;
    if (airplay_clock_now_ms() < c->phone_retry_after)
        return;
    const unsigned attributes[] = {DM_ATTRIBUTE_TELEPHONY, DM_ATTRIBUTE_CALLS};
    for (unsigned i = 0; i < sizeof(attributes) / sizeof(attributes[0]); ++i) {
        unsigned attribute = attributes[i], bit = 1u << attribute;
        if (!(c->notifications & bit))
            continue;
        uint64_t revision = attribute == DM_ATTRIBUTE_TELEPHONY
                                ? d->phone.revisions[IAP2_PHONE_COMMUNICATIONS]
                                : (c->call_count ? c->call_queue[c->call_head].revision : 0);
        if (attribute == DM_ATTRIBUTE_TELEPHONY
                ? (!(c->confirm & bit) && c->phone_revision == revision)
                : !c->call_count)
            continue;
        struct wd_shared value = {0};
        int valid, created;
        if (attribute == DM_ATTRIBUTE_TELEPHONY) {
            valid = iap2_phone_communications_valid(&d->phone.communications);
            created = telephony_create(n, &value, &d->phone.communications);
        } else {
            const struct iap2_phone_calls *calls = &c->call_queue[c->call_head].calls;
            valid = calls->valid;
            created = calls_create(n, &value, calls);
        }
        if (!created) {
            cp_log_printf("dsicarplay=phone_reply_failed attribute=%u reason=allocation\n",
                          attribute);
            c->phone_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
            return;
        }
        int validity = (valid ? DM_VALID : DM_INVALID) | ((c->confirm & bit) ? DM_CONFIRM : 0);
        struct wd_proxy retained;
        unsigned client = c->id, subscription = c->phone_subscription;
        uint64_t epoch = d->phone_epoch;
        int (*call)(void *, const void *, int) =
            (*(void ***)iface)[attribute == DM_ATTRIBUTE_TELEPHONY ? WD_REPLY_TELEPHONY_SLOT
                                                                   : WD_REPLY_CALLS_SLOT];
        n->proxy_copy(&retained, &c->proxy);
        pthread_mutex_unlock(&d->mutex);
        int result = call(iface, &value, validity);
        n->shared_destroy(&value);
        pthread_mutex_lock(&d->mutex);
        n->proxy_destroy(&retained);
        cp_log_printf("dsicarplay=phone_reply client=%u attribute=%u epoch=%llu revision=%llu "
                      "validity=%d result=%d hmi_acceptance=unconfirmed\n",
                      client, attribute, (unsigned long long)epoch, (unsigned long long)revision,
                      validity, result);
        if (c->id != client || d->stopping)
            return;
        if (result && epoch == d->phone_epoch && subscription == c->phone_subscription) {
            c->phone_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
            return;
        }
        if (result || epoch != d->phone_epoch || subscription != c->phone_subscription ||
            !(c->notifications & bit))
            continue;
        c->confirm &= ~bit;
        c->phone_retry_after = 0;
        if (attribute == DM_ATTRIBUTE_TELEPHONY)
            c->phone_revision = revision;
        else if (c->call_count && c->call_queue[c->call_head].revision == revision) {
            memset(&c->call_queue[c->call_head], 0, sizeof(c->call_queue[c->call_head]));
            c->call_head = (c->call_head + 1) % WD_PHONE_QUEUE_CAPACITY;
            --c->call_count;
        }
        pthread_cond_broadcast(&d->condition);
    }
}
#endif
