#ifndef SI_CHILD_REPLY_H
#define SI_CHILD_REPLY_H
#include "callback_gate.h"
#include "../common/smartphone_app_protocol.h"

struct si_child_reply_vtable {
    void (*state)(void *, uint32_t);
    void (*metadata)(void *, const void *);
    void (*watchdog)(void *, int16_t, uint32_t);
    void (*flush)(void *, int);
    void (*teardown)(void *);
    void (*restart)(void *);
    void (*reserved_six)(void *);
    void (*reserved_seven)(void *);
    void (*destruct)(void *);
    void (*delete_object)(void *);
};
struct si_child_lifecycle_vtable {
    void (*destruct)(void *);
    void (*delete_object)(void *);
    void (*alive)(void *, void *, const void *);
    void (*lost)(void *, void *, const void *);
};
struct si_child_reply_interface {
    const struct si_child_reply_vtable *vtable;
};
struct si_child_lifecycle_interface {
    const struct si_child_lifecycle_vtable *vtable;
};
struct si_child_reply {
    struct si_child_reply_interface reply;
    struct si_child_lifecycle_interface lifecycle;
    pthread_mutex_t mutex;
    struct si_callback_gate *gate;
    struct si_callback_source identity;
    uint64_t registration;
    uintptr_t native_lifecycle, observed_lifecycle;
    unsigned submitting, alive, retired, fault, metadata_seen;
};
/* One object per immutable launch/registration. Never reinitialize/reuse it
 * while native callbacks can still reference either interface. Caller keeps
 * it alive until actual COMM closure AND private queued validators finish. */
int si_child_reply_init(struct si_child_reply *, struct si_callback_gate *,
                        const struct si_callback_source *, uint64_t registration);
/* SI-only: associate the actual ProxyTracked lifecycle from the owned native
 * registration. No current global proxy/PID lookup in callbacks. */
int si_child_reply_bind(struct si_child_reply *, uintptr_t native_lifecycle);
/* SI drain validator. Runtime routes non-TIMER registered commands here. */
int si_child_reply_validate(void *, const struct si_callback_source *, enum si_callback_kind,
                            uint64_t registration);
/* Foreign-safe retirement invalidates queued replies. It does not destroy
 * native registration, drain COMM or permit freeing this object by itself. */
void si_child_reply_retire(struct si_child_reply *);
int si_child_reply_drained(struct si_child_reply *);
#endif
