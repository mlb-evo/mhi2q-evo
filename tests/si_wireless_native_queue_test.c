#include "../src/hook_smartphone_integrator/native_queue.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

/* Host mock of only the virtual calls executed by the saved ARM oracle.
 * QNX/ARM compilation separately asserts the exact 32-bit field offsets. */
enum { TEST_QUEUE_CAPACITY = 8 };
static void *queue[TEST_QUEUE_CAPACITY];
static unsigned queue_count;
static void *take(void) {
    assert(queue_count);
    void *event = queue[0];
    queue_count--;
    memmove(queue, queue + 1, queue_count * sizeof(queue[0]));
    return event;
}
static const struct si_native_event_vtable *event_table(void *event) {
    const struct si_native_event_vtable *table;
    memcpy(&table, event, sizeof(table));
    return table;
}
static unsigned enqueues, drained, reject;
static int enqueue(unsigned object_id, void *owned, unsigned oob, unsigned internal) {
    void *e = owned;
    assert(object_id == SI_CONTROLLER_QUEUE_ID && !oob && !internal);
    enqueues++;
    if (reject) {
        event_table(e)->delete_object(e);
        return 0;
    }
    assert(queue_count < TEST_QUEUE_CAPACITY);
    queue[queue_count++] = e;
    return 1;
}
static void drain(void *opaque) {
    unsigned *count = opaque;
    (*count)++;
}
static void dispatch(void) {
    void *e = take();
    assert(e);
    assert(event_table(e)->execute(e));
    event_table(e)->delete_object(e);
}
static void *foreign_fence(void *opaque) {
    uint64_t ticket = 99;
    assert(!si_native_scheduler_fence(opaque, &ticket));
    assert(ticket == 99);
    return NULL;
}
static void *foreign_execute(void *event) {
    assert(event_table(event)->execute(event));
    event_table(event)->delete_object(event);
    return NULL;
}
int main(void) {
    struct si_native_scheduler s;
    void *first;
    assert(si_native_scheduler_init(&s, enqueue, drain, &drained));
    assert(si_native_scheduler_wake(&s));
    assert(!drained && enqueues == 1);
    assert(si_native_scheduler_wake(&s) && enqueues == 1);
    dispatch();
    assert(drained == 1 && !s.pending);
    /* SharedPtr destruction happens outside Creator: a command captured
     * after execute but before delete must receive its own wake event. */
    assert(si_native_scheduler_wake(&s));
    first = take();
    assert(event_table(first)->execute(first) && !s.pending && s.outstanding == 1);
    assert(si_native_scheduler_wake(&s) && s.pending && s.outstanding == 2);
    event_table(first)->delete_object(first);
    assert(s.pending && s.outstanding == 1);
    dispatch();
    assert(drained == 3 && !s.outstanding);
    reject = 1;
    assert(!si_native_scheduler_wake(&s) && !s.pending);
    reject = 0;
    assert(si_native_scheduler_wake(&s));
    assert(!si_native_scheduler_stop(&s));
    assert(!si_native_scheduler_wake(&s));
    dispatch();
    assert(drained == 3); /* Stopped scheduler never runs a queued callback. */
    assert(si_native_scheduler_stop(&s));
    pthread_mutex_destroy(&s.mutex);
    assert(si_native_scheduler_init(&s, enqueue, drain, &drained));
    uint64_t a = 99, b = 99;
    assert(si_native_scheduler_wake(&s));
    assert(si_native_scheduler_fence(&s, &a) && a == 1);
    assert(si_native_scheduler_wake(&s)); /* Normal wake is coalesced, fence is not. */
    assert(si_native_scheduler_fence(&s, &b) && b == 2);
    assert(queue_count == 3 && s.outstanding == 3 && s.pending);
    assert(si_native_scheduler_fence_status(&s, a) == SI_NATIVE_FENCE_PENDING);
    assert(si_native_scheduler_fence_status(&s, b) == SI_NATIVE_FENCE_PENDING);
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, foreign_fence, &s));
    pthread_join(thread, NULL);
    assert(queue_count == 3);
    dispatch();
    assert(!s.pending && si_native_scheduler_fence_status(&s, a) == SI_NATIVE_FENCE_PENDING);
    dispatch();
    assert(si_native_scheduler_fence_status(&s, a) == SI_NATIVE_FENCE_COMPLETE);
    assert(si_native_scheduler_fence_status(&s, b) == SI_NATIVE_FENCE_PENDING);
    dispatch();
    assert(si_native_scheduler_fence_status(&s, b) == SI_NATIVE_FENCE_COMPLETE);
    assert(si_native_scheduler_fence_status(&s, b + 1) == SI_NATIVE_FENCE_FAILED);
    reject = 1;
    uint64_t refused = 99;
    assert(!si_native_scheduler_fence(&s, &refused) && refused == 99);
    assert(si_native_scheduler_fence_status(&s, a) == SI_NATIVE_FENCE_FAILED);
    assert(!si_native_scheduler_wake(&s));
    reject = 0;
    assert(si_native_scheduler_stop(&s));
    pthread_mutex_destroy(&s.mutex);

    assert(si_native_scheduler_init(&s, enqueue, drain, &drained));
    unsigned before = drained;
    assert(si_native_scheduler_wake(&s));
    assert(si_native_scheduler_fence(&s, &a));
    first = take(); /* Retain ordinary wake while dropping the independent marker. */
    event_table(queue[0])->delete_object(queue[0]);
    queue_count = 0;
    assert(s.pending && s.outstanding == 1);
    assert(si_native_scheduler_fence_status(&s, a) == SI_NATIVE_FENCE_FAILED);
    assert(event_table(first)->execute(first));
    event_table(first)->delete_object(first);
    assert(drained == before && si_native_scheduler_stop(&s));
    pthread_mutex_destroy(&s.mutex);

    assert(si_native_scheduler_init(&s, enqueue, drain, &drained));
    assert(si_native_scheduler_wake(&s));
    assert(!pthread_create(&thread, NULL, foreign_execute, take()));
    pthread_join(thread, NULL);
    assert(drained == before && s.fence_fault && !s.outstanding);
    assert(!si_native_scheduler_wake(&s));
    assert(si_native_scheduler_stop(&s));
    pthread_mutex_destroy(&s.mutex);

    assert(si_native_scheduler_init(&s, enqueue, drain, &drained));
    s.fence_counter = UINT64_MAX;
    assert(!si_native_scheduler_fence(&s, &refused) && refused == 99);
    assert(!queue_count && !s.outstanding);
    assert(si_native_scheduler_stop(&s));
    pthread_mutex_destroy(&s.mutex);
    return 0;
}
