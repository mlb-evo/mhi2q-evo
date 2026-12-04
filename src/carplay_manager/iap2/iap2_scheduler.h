#ifndef CM_IAP2_SCHEDULER_H
#define CM_IAP2_SCHEDULER_H
#include "iap2_subscriptions.h"
#include <stddef.h>

/* Application policy only. Link/auth replies and transport ACKs precede this
 * scheduler. One owner, one message in flight, no allocation or transport I/O. */
enum iap2_schedule_kind {
    IAP2_SCHEDULE_NONE,
    IAP2_SCHEDULE_SUBSCRIBE,
    IAP2_SCHEDULE_ARTWORK,
    IAP2_SCHEDULE_CONTROL,
    IAP2_SCHEDULE_PHONE,
    IAP2_SCHEDULE_VEHICLE,
    IAP2_SCHEDULE_STOP
};
struct iap2_scheduler {
    unsigned subscriptions, finishing, stop_done;
    enum iap2_schedule_kind pending;
};
struct iap2_schedule_message {
    unsigned char *data;
    size_t capacity, size;
    unsigned session;
};
/* Return 1 with a complete message, 0 for no work, -1 on failure. Sources
 * transfer ownership on success; adapters must retain bytes until completion. */
typedef int (*iap2_schedule_source)(void *, struct iap2_schedule_message *);
struct iap2_schedule_sources {
    void *context;
    iap2_schedule_source artwork, control, phone, vehicle;
};
int iap2_scheduler_next(struct iap2_scheduler *, const struct iap2_schedule_sources *,
                        struct iap2_schedule_message *);
/* Completion means all bytes written and any negotiated link ACK received.
 * Failed sends abort the owning session; they never advance subscriptions. */
void iap2_scheduler_complete(struct iap2_scheduler *);
void iap2_scheduler_finish(struct iap2_scheduler *);
/* Only an unsubmitted vehicle reply may be replaced by a newer request. */
void iap2_scheduler_cancel_vehicle(struct iap2_scheduler *);
int iap2_scheduler_ready(const struct iap2_scheduler *);
int iap2_schedule_copy(void *, const unsigned char *, size_t);
#endif
