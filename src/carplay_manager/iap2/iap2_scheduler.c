#include "iap2_scheduler.h"
#include "../../common/iap2/iap2_core.h"
#include <string.h>

int iap2_schedule_copy(void *context, const unsigned char *p, size_t n) {
    struct iap2_schedule_message *m = context;
    if (!n || n > m->capacity || m->size) {
        return -1;
    }
    memcpy(m->data, p, n);
    m->size = n;
    return 1;
}
static int source(struct iap2_scheduler *s, iap2_schedule_source emit, void *context,
                  enum iap2_schedule_kind kind, struct iap2_schedule_message *m) {
    if (!emit) {
        return 0;
    }
    int rc = emit(context, m);
    if (rc < 0 || (rc > 0 && (!m->size || m->size > m->capacity)) || (!rc && m->size)) {
        return -1;
    }
    if (rc > 0) {
        s->pending = kind;
    } else {
        m->session = IAP2_LINK_CONTROL_SESSION;
    }
    return rc;
}
int iap2_scheduler_next(struct iap2_scheduler *s, const struct iap2_schedule_sources *sources,
                        struct iap2_schedule_message *m) {
    m->size = 0;
    m->session = IAP2_LINK_CONTROL_SESSION;
    if (s->pending || s->stop_done) {
        return 0;
    }
    if (s->finishing) {
        if (!s->subscriptions) {
            s->stop_done = 1;
            return 0;
        }
        m->size = iap2_carplay_subscription_stops(s->subscriptions, m->data, m->capacity);
        if (!m->size) {
            return -1;
        }
        s->pending = IAP2_SCHEDULE_STOP;
        return 1;
    }
    int rc = source(s, sources->artwork, sources->context, IAP2_SCHEDULE_ARTWORK, m);
    if (rc) {
        return rc;
    }
    if (s->subscriptions < IAP2_CARPLAY_SUBSCRIPTION_COUNT) {
        m->size = iap2_carplay_subscription(s->subscriptions, m->data, m->capacity);
        if (!m->size) {
            return -1;
        }
        s->pending = IAP2_SCHEDULE_SUBSCRIBE;
        return 1;
    }
    rc = source(s, sources->control, sources->context, IAP2_SCHEDULE_CONTROL, m);
    if (!rc) {
        rc = source(s, sources->phone, sources->context, IAP2_SCHEDULE_PHONE, m);
    }
    if (!rc) {
        rc = source(s, sources->vehicle, sources->context, IAP2_SCHEDULE_VEHICLE, m);
    }
    return rc;
}
void iap2_scheduler_complete(struct iap2_scheduler *s) {
    if (s->pending == IAP2_SCHEDULE_SUBSCRIBE) {
        ++s->subscriptions;
    } else if (s->pending == IAP2_SCHEDULE_STOP) {
        s->stop_done = 1;
    }
    s->pending = IAP2_SCHEDULE_NONE;
    if (s->finishing && !s->subscriptions) {
        s->stop_done = 1;
    }
}
void iap2_scheduler_finish(struct iap2_scheduler *s) {
    s->finishing = 1;
    if (!s->pending && !s->subscriptions) {
        s->stop_done = 1;
    }
}
void iap2_scheduler_cancel_vehicle(struct iap2_scheduler *s) {
    if (s->pending == IAP2_SCHEDULE_VEHICLE) {
        s->pending = IAP2_SCHEDULE_NONE;
    }
}
int iap2_scheduler_ready(const struct iap2_scheduler *s) {
    return !s->finishing && !s->pending && s->subscriptions == IAP2_CARPLAY_SUBSCRIPTION_COUNT;
}
