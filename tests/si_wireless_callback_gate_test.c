#include "../src/hook_smartphone_integrator/callback_gate.h"
#include <assert.h>
#include <string.h>

static struct si_callback_gate gate;
/* Native handover: a new revision invalidates ordinary queued callbacks. */
static int advance(uint32_t wireless_id) {
    return si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_NATIVE, wireless_id);
}
static unsigned stock_calls, wakes, fail_wake, reenter;
static struct si_callback_command delivered[SI_CALLBACK_QUEUE_CAPACITY + 8];
struct request {
    unsigned count;
    int expected;
};
static void stock(void *context, enum si_callback_kind kind, uint32_t first, uint32_t second) {
    assert(context == &gate && pthread_equal(gate.event_thread, pthread_self()));
    assert(!pthread_mutex_trylock(&gate.mutex));
    pthread_mutex_unlock(&gate.mutex);
    delivered[stock_calls].kind = kind;
    delivered[stock_calls].first = first;
    delivered[stock_calls++].second = second;
    if (reenter) {
        reenter = 0;
        assert(advance(UINT32_MAX)); /* Native handover inside a delivered callback. */
    }
}
static int wake(void *context) {
    assert(context == &gate && !pthread_equal(gate.event_thread, pthread_self()));
    assert(!pthread_mutex_trylock(&gate.mutex));
    pthread_mutex_unlock(&gate.mutex);
    wakes++;
    return !fail_wake;
}
static void *worker(void *opaque) {
    struct request *request = opaque;
    unsigned i;
    assert(!advance(UINT32_MAX)); /* Revision changes are SI-only. */
    assert(!si_callback_gate_drain(&gate));
    for (i = 0; i < request->count; i++)
        assert(si_callback_gate_submit(&gate, SI_CALLBACK_TIMER, i, 0xa5a5) == request->expected);
    return NULL;
}
/* A foreign MMI connect captured at the current revision. */
static void *captured_connect(void *opaque) {
    *(int *)opaque =
        si_callback_gate_submit_captured(&gate, SI_CALLBACK_MMI_CONNECT, 200, 0, gate.revision);
    return NULL;
}
static int run_captured_connect(void) {
    pthread_t thread;
    int result = SI_CALLBACK_FAILED;
    assert(!pthread_create(&thread, NULL, captured_connect, &result));
    assert(!pthread_join(thread, NULL));
    return result;
}
static void run_worker(unsigned count, int expected) {
    struct request request = {count, expected};
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, worker, &request));
    assert(!pthread_join(thread, NULL));
    memset(&request, 0, sizeof(request)); /* No queued pointers into request. */
}
int main(void) {
    struct si_callback_api api = {stock, wake, &gate};
    unsigned before;
    assert(si_callback_gate_init(&gate, &api));
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_APP_STATE, 3, 0) == SI_CALLBACK_EXECUTED);
    assert(stock_calls == 1 && delivered[0].kind == SI_CALLBACK_APP_STATE);
    run_worker(2, SI_CALLBACK_QUEUED);
    assert(stock_calls == 1 && wakes == 2);
    assert(si_callback_gate_drain(&gate) && stock_calls == 3);
    assert(delivered[1].first == 0 && delivered[2].first == 1 && delivered[2].second == 0xa5a5);
    /* A USB/native handover advances the revision: queued callbacks are stale. */
    run_worker(1, SI_CALLBACK_QUEUED);
    assert(advance(UINT32_MAX));
    assert(si_callback_gate_drain(&gate) && stock_calls == 3);
    /* Wake failure retains data; it cannot execute on the producer thread. */
    fail_wake = 1;
    run_worker(1, SI_CALLBACK_FAILED);
    fail_wake = 0;
    assert(si_callback_gate_drain(&gate) && stock_calls == 4);
    run_worker(SI_CALLBACK_QUEUE_CAPACITY, SI_CALLBACK_QUEUED);
    run_worker(1, SI_CALLBACK_FAILED);
    assert(run_captured_connect() == SI_CALLBACK_BUSY);
    assert(gate.count == SI_CALLBACK_QUEUE_CAPACITY && stock_calls == 4);
    before = stock_calls;
    reenter = 1;
    assert(si_callback_gate_drain(&gate) && stock_calls == before + 1 && !gate.count);
    /* Reentrant transition invalidates the rest of the captured batch. */
    /* A wireless-owned row is protected from late USB notifications;
     * unrelated devices remain on their stock SI path. */
    assert(advance(200));
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_DEVICE_CHANGE, 200, 0) ==
           SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_DEVICE_CHANGE, 201, 2) ==
           SI_CALLBACK_EXECUTED);
    assert(delivered[stock_calls - 1].first == 201);
    assert(advance(UINT32_MAX));
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_DEVICE_CHANGE, 200, 0) ==
           SI_CALLBACK_EXECUTED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_COUNT, 0, 0) == SI_CALLBACK_FAILED);
    /* A snapshot taken before handover must not acquire the new revision at
     * submission, even for the same device ID. */
    {
        uint64_t captured = gate.revision;
        assert(advance(UINT32_MAX));
        assert(si_callback_gate_submit_captured(&gate, SI_CALLBACK_MMI_DISCONNECT, 200, 0,
                                                captured) == SI_CALLBACK_CONSUMED);
        before = stock_calls;
        assert(si_callback_gate_submit_captured(&gate, SI_CALLBACK_MMI_DISCONNECT, 200, 0,
                                                gate.revision) == SI_CALLBACK_EXECUTED);
        assert(stock_calls == before + 1);
        assert(si_callback_gate_submit_captured(&gate, SI_CALLBACK_MMI_CONNECT, 200, 0, 0) ==
               SI_CALLBACK_FAILED);
    }
    gate.revision = UINT64_MAX; /* SI-only synthetic rollover boundary. */
    assert(!advance(UINT32_MAX) && gate.mode == SI_CALLBACK_OWNER_NATIVE);
    assert(!si_callback_gate_advance_mode(&gate, (enum si_callback_owner_mode)1, UINT32_MAX));
    assert(!pthread_mutex_destroy(&gate.mutex));
    return 0;
}
