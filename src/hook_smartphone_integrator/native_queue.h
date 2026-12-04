#ifndef SI_WIRELESS_NATIVE_QUEUE_H
#define SI_WIRELESS_NATIVE_QUEUE_H
#include <pthread.h>
#include <stdint.h>

/* Proven for the hash-pinned P5092 image, not a general exported SI API. */
enum {
    SI_CONTROLLER_QUEUE_ID = 1,
    SI_EVENT_EXECUTE_SLOT_BYTES = 8,
    SI_EVENT_FORCE_QUEUE_OFFSET = 0x18,
    SI_EVENT_PREFIX_BYTES = 0x1c
};
typedef int (*si_native_enqueue)(unsigned object_id, void *owned_event, unsigned out_of_band,
                                 unsigned internal);
typedef void (*si_native_drain)(void *context);
/* Private event ABI: use the same callback types in the host oracle and
 * implementation. The firmware calls these slots through its ARM ABI. */
struct si_native_event_vtable {
    void (*destruct)(void *);
    void (*delete_object)(void *);
    int (*execute)(void *);
    int (*matches)(void *, const void *);
    const char *(*name)(void *);
};
struct si_native_scheduler {
    pthread_t event_thread;
    pthread_mutex_t mutex;
    si_native_enqueue enqueue;
    si_native_drain drain;
    void *context;
    unsigned pending, outstanding, stopped;
    uint64_t fence_counter, fence_completed;
    unsigned fence_fault;
};
/* Initialize after the firmware ABI/hash gate on SI's registered thread.
 * The scheduler/context must remain alive until COMM deletes its last event. */
int si_native_scheduler_init(struct si_native_scheduler *scheduler, si_native_enqueue enqueue,
                             si_native_drain drain, void *context);
/* Coalesces a pending drain into one event.
 * Mediator consumes the allocation even when enqueue returns false. */
int si_native_scheduler_wake(void *scheduler);
enum si_native_fence_status {
    SI_NATIVE_FENCE_FAILED,
    SI_NATIVE_FENCE_PENDING,
    SI_NATIVE_FENCE_COMPLETE
};
/* Queue an independent force-queued marker on the verified SI controller
 * queue, without coalescing with wake/drain events. Caller first retires native
 * producers and proves they cannot enqueue later. This marker does not close
 * broker/RPC workers, native references, timers or any different AO queue.
 * Tickets never repeat. The owner captures its ticket per retired launch. */
int si_native_scheduler_fence(struct si_native_scheduler *, uint64_t *ticket);
enum si_native_fence_status si_native_scheduler_fence_status(struct si_native_scheduler *,
                                                             uint64_t ticket);
/* Stop only after IPC worker joins. Returns true when no owned event remains;
 * a false result requires waiting for SI dispatch/deletion before disposal. */
int si_native_scheduler_stop(struct si_native_scheduler *scheduler);
#endif
