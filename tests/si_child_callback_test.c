#include "../src/hook_smartphone_integrator/callback_gate.h"
#include <assert.h>

static struct si_callback_gate gate;
static unsigned calls, foreign_calls, wakes, refuse_wake;
static struct si_callback_source source;
static void stock(void *context, enum si_callback_kind kind, uint32_t app, uint32_t unused) {
    assert(context == &gate && pthread_equal(gate.event_thread, pthread_self()));
    assert(kind == SI_CALLBACK_PROCESS_DEAD && !unused);
    if (app == 1) {
        foreign_calls++;
        return;
    }
    assert(app == 0);
    calls++;
    /* Native freeProcess destroys the callback while dispatching this event. */
    si_callback_gate_retire_source(&gate, gate.source);
}
static int wake(void *context) {
    assert(context == &gate);
    wakes++;
    return !refuse_wake;
}
static void *producer(void *unused) {
    (void)unused;
    assert(!si_callback_gate_bind_source(&gate, 200, 0));
    assert(!si_callback_gate_drain(&gate));
    assert(si_callback_gate_submit_source(&gate, &source) == SI_CALLBACK_QUEUED);
    return NULL;
}
int main(void) {
    const struct si_callback_api api = {stock, wake, &gate};
    struct si_callback_source old, current;
    pthread_t worker;
    unsigned i;
    assert(si_callback_gate_init(&gate, &api));
    assert(!si_callback_gate_bind_source(&gate, 0, 0));
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_PROCESS_DEAD, 0, 0) == SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_PROCESS_DEAD, 1, 0) == SI_CALLBACK_EXECUTED);
    assert(foreign_calls == 1 && gate.source == 100);
    assert(!si_callback_gate_bind_source(&gate, 200, 0));
    assert(si_callback_gate_capture_source(&gate, 100, &old));
    assert(!si_callback_gate_capture_source(&gate, 200, &current));
    assert(si_callback_gate_submit_source(&gate, &old) == SI_CALLBACK_QUEUED);
    assert(!calls); /* Even a synchronous SI-thread exit waits for a drain. */
    si_callback_gate_retire_source(&gate, 200);
    assert(gate.source == 100);
    si_callback_gate_retire_source(&gate, 100);
    /* Same callback address and app ID reused by a different launch. */
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_capture_source(&gate, 100, &current));
    assert(current.launch != old.launch && current.revision == old.revision);
    assert(si_callback_gate_submit_source(&gate, &old) == SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_drain(&gate) && !calls); /* Previously queued old exit. */
    source = current;
    assert(!pthread_create(&worker, NULL, producer, NULL));
    assert(!pthread_join(worker, NULL));
    /* A discovery-list revision preserves the native child and its exit. */
    assert(si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_NATIVE, 900));
    assert(!calls && si_callback_gate_drain(&gate) && calls == 1);
    assert(!gate.source && !gate.source_launch);
    assert(si_callback_gate_submit_source(&gate, &current) == SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_bind_source(&gate, 400, 0));
    assert(si_callback_gate_capture_source(&gate, 400, &current));
    refuse_wake = 1;
    assert(si_callback_gate_submit_source(&gate, &current) == SI_CALLBACK_FAILED);
    assert(gate.count == 1 && calls == 1);
    refuse_wake = 0;
    assert(si_callback_gate_drain(&gate) && calls == 2);
    assert(si_callback_gate_bind_source(&gate, 500, 0));
    assert(si_callback_gate_capture_source(&gate, 500, &current));
    for (i = 0; i < SI_CALLBACK_QUEUE_CAPACITY; i++)
        assert(si_callback_gate_submit_source(&gate, &current) == SI_CALLBACK_QUEUED);
    assert(si_callback_gate_submit_source(&gate, &current) == SI_CALLBACK_FAILED);
    assert(si_callback_gate_drain(&gate) && calls == 3 && !gate.count);
    /* First exit retires the source; duplicate exits never reach native again. */
    gate.launch_counter = UINT64_MAX;
    assert(!si_callback_gate_bind_source(&gate, 600, 0));
    assert(wakes && !pthread_mutex_destroy(&gate.mutex));
    return 0;
}
