#ifndef SI_CHILD_TIMER_H
#define SI_CHILD_TIMER_H
#include "callback_gate.h"

/* Private source policy, separate from firmware timer types/timeouts. */
enum { SI_CHILD_TIMER_POLL_MS = 20, SI_CHILD_TIMER_NS_PER_MS = 1000000 };
struct si_child_timer {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t worker, owner;
    struct si_callback_gate *gate;
    struct si_callback_source identity;
    uint64_t counter, registration, deadline_ms;
    uint32_t type;
    unsigned active, submitting, stopped, joining, joined, fault;
};
/* Initialize on SI with a gate whose scheduler/context outlives the worker and
 * queued commands. The runtime validator must route tagged TIMER events here. */
int si_child_timer_init(struct si_child_timer *, struct si_callback_gate *);
/* SI-only. Timeout zero here means immediate; the native adapter decides which
 * zero-timeout types mean disabled instead. Never derive token at expiry. */
int si_child_timer_arm(struct si_child_timer *, const struct si_callback_source *, uint32_t type,
                       uint32_t timeout_ms);
int si_child_timer_cancel(struct si_child_timer *);
/* A process producer/destructor may retire off SI. Invalidate only the saved
 * immutable source; never cancel the replacement launch's timer. */
int si_child_timer_retire_source(struct si_child_timer *, const struct si_callback_source *);
/* SI-only drain validator. Consumes one matching registration exactly once. */
int si_child_timer_validate(void *, const struct si_callback_source *, enum si_callback_kind,
                            uint64_t registration);
int si_child_timer_drained(struct si_child_timer *);
/* SI-only: cancel and join producer. Keep this object/mutex alive while any
 * queued command could still invoke the validator. Stop does not drain AO. */
int si_child_timer_stop(struct si_child_timer *);
/* Process shutdown may run off SI: joins only this private producer, without
 * native mutation. Concurrent callers coordinate a single join. */
int si_child_timer_shutdown(struct si_child_timer *);
#endif
