#include "native_queue.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

enum native_event_kind { NATIVE_EVENT_DRAIN, NATIVE_EVENT_FENCE };

struct native_event {
    const struct si_native_event_vtable *vtable;
    uint32_t reserved[3], routing[2];
    unsigned char force_queue, padding[3];
    struct si_native_scheduler *scheduler;
    unsigned executed;
    enum native_event_kind kind;
    uint64_t ticket;
};
#if UINTPTR_MAX == UINT32_MAX
typedef char execute_slot_must_match
    [offsetof(struct si_native_event_vtable, execute) == SI_EVENT_EXECUTE_SLOT_BYTES ? 1 : -1];
typedef char force_queue_must_match
    [offsetof(struct native_event, force_queue) == SI_EVENT_FORCE_QUEUE_OFFSET ? 1 : -1];
typedef char
    event_prefix_must_match[offsetof(struct native_event, scheduler) == SI_EVENT_PREFIX_BYTES ? 1
                                                                                              : -1];
#endif

static void event_destruct(void *opaque) {
    struct native_event *e = opaque;
    struct si_native_scheduler *s = e->scheduler;
    if (!s)
        return;
    e->scheduler = NULL;
    pthread_mutex_lock(&s->mutex);
    if (!e->executed) {
        if (e->kind == NATIVE_EVENT_FENCE)
            s->fence_fault = 1;
        else
            s->pending = 0;
    }
    s->outstanding--;
    pthread_mutex_unlock(&s->mutex);
}
static void event_delete(void *opaque) {
    event_destruct(opaque);
    free(opaque);
}
static int event_execute(void *opaque) {
    struct native_event *e = opaque;
    struct si_native_scheduler *s = e->scheduler;
    unsigned stopped;
    pthread_mutex_lock(&s->mutex);
    if (e->executed) {
        pthread_mutex_unlock(&s->mutex);
        return 1;
    }
    e->executed = 1;
    if (!pthread_equal(s->event_thread, pthread_self()))
        s->fence_fault = 1;
    /* COMM owns the SharedPtr beyond Creator's complete dispatch. Clear only
     * the queued-wake marker now: a reentrant command during after/prepare
     * must enqueue another event even before this allocation is destroyed. */
    if (e->kind == NATIVE_EVENT_DRAIN)
        s->pending = 0;
    else if (!s->stopped && !s->fence_fault && e->ticket > s->fence_completed)
        s->fence_completed = e->ticket;
    stopped = s->stopped || s->fence_fault;
    pthread_mutex_unlock(&s->mutex);
    if (!stopped)
        s->drain(s->context);
    return 1;
}
static int event_matches(void *e, const void *query) {
    (void)e;
    (void)query;
    return 0; /* Private event is never a stock cancellation target. */
}
static const char *event_name(void *e) {
    return ((struct native_event *)e)->kind == NATIVE_EVENT_FENCE ? "CarPlayChildFence"
                                                                  : "CarPlayWirelessDrain";
}
static const struct si_native_event_vtable vtable = {event_destruct, event_delete, event_execute,
                                                     event_matches, event_name};

int si_native_scheduler_init(struct si_native_scheduler *s, si_native_enqueue enqueue,
                             si_native_drain drain, void *context) {
    if (!s || !enqueue || !drain)
        return 0;
    memset(s, 0, sizeof(*s));
    if (pthread_mutex_init(&s->mutex, NULL))
        return 0;
    s->event_thread = pthread_self();
    s->enqueue = enqueue;
    s->drain = drain;
    s->context = context;
    return 1;
}
int si_native_scheduler_wake(void *opaque) {
    struct si_native_scheduler *s = opaque;
    struct native_event *e;
    pthread_mutex_lock(&s->mutex);
    if (s->stopped || s->fence_fault || s->pending || s->outstanding == UINT_MAX) {
        int ok = !s->stopped && !s->fence_fault && s->outstanding != UINT_MAX;
        pthread_mutex_unlock(&s->mutex);
        return ok;
    }
    e = calloc(1, sizeof(*e));
    if (!e) {
        pthread_mutex_unlock(&s->mutex);
        return 0;
    }
    e->vtable = &vtable;
    e->force_queue = 1;
    e->scheduler = s;
    s->pending = 1;
    s->outstanding++;
    pthread_mutex_unlock(&s->mutex);
    /* The stock helper can delete synchronously on failure. Do not hold the
     * scheduler lock over enqueue and never access/free e after this call. */
    return s->enqueue(SI_CONTROLLER_QUEUE_ID, e, 0, 0);
}
int si_native_scheduler_fence(struct si_native_scheduler *s, uint64_t *ticket) {
    struct native_event *e;
    uint64_t captured;
    if (!s || !ticket || !pthread_equal(s->event_thread, pthread_self()))
        return 0;
    pthread_mutex_lock(&s->mutex);
    if (s->stopped || s->fence_fault || s->fence_counter == UINT64_MAX ||
        s->outstanding == UINT_MAX) {
        pthread_mutex_unlock(&s->mutex);
        return 0;
    }
    e = calloc(1, sizeof(*e));
    if (!e) {
        pthread_mutex_unlock(&s->mutex);
        return 0;
    }
    captured = ++s->fence_counter;
    e->vtable = &vtable;
    e->force_queue = 1;
    e->scheduler = s;
    e->kind = NATIVE_EVENT_FENCE;
    e->ticket = captured;
    s->outstanding++;
    pthread_mutex_unlock(&s->mutex);
    /* Enqueue failure can synchronously destroy the event. No later e access. */
    if (!s->enqueue(SI_CONTROLLER_QUEUE_ID, e, 0, 0)) {
        pthread_mutex_lock(&s->mutex);
        s->fence_fault = 1;
        pthread_mutex_unlock(&s->mutex);
        return 0;
    }
    *ticket = captured;
    return 1;
}
enum si_native_fence_status si_native_scheduler_fence_status(struct si_native_scheduler *s,
                                                             uint64_t ticket) {
    if (!s || !ticket)
        return SI_NATIVE_FENCE_FAILED;
    pthread_mutex_lock(&s->mutex);
    enum si_native_fence_status result = s->stopped || s->fence_fault || ticket > s->fence_counter
                                             ? SI_NATIVE_FENCE_FAILED
                                         : s->fence_completed >= ticket ? SI_NATIVE_FENCE_COMPLETE
                                                                        : SI_NATIVE_FENCE_PENDING;
    pthread_mutex_unlock(&s->mutex);
    return result;
}
int si_native_scheduler_stop(struct si_native_scheduler *s) {
    unsigned idle;
    pthread_mutex_lock(&s->mutex);
    s->stopped = 1;
    idle = !s->outstanding;
    pthread_mutex_unlock(&s->mutex);
    return idle;
}
