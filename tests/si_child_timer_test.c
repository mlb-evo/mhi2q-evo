#define _POSIX_C_SOURCE 200809L
#include "../src/hook_smartphone_integrator/child_timer.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <time.h>
#include <unistd.h>

static struct si_callback_gate gate;
static struct si_child_timer timer;
static struct si_callback_source identity;
static pthread_mutex_t wake_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned wakes, delivered, refuse_wake;
enum { TEST_WAIT_POLLS = 2000, TEST_LONG_TIMEOUT_MS = 60000 };
static void stock(void *opaque, enum si_callback_kind kind, uint32_t first, uint32_t second) {
    (void)opaque;
    (void)kind;
    (void)first;
    (void)second;
    assert(0);
}
static int wake(void *opaque) {
    (void)opaque;
    pthread_mutex_lock(&wake_mutex);
    wakes++;
    unsigned result = !refuse_wake;
    pthread_mutex_unlock(&wake_mutex);
    return result;
}
static void owned(void *opaque, const struct si_callback_source *source, enum si_callback_kind kind,
                  uint32_t first, uint32_t second) {
    (void)opaque;
    assert(pthread_equal(gate.event_thread, pthread_self()));
    assert(source->launch == identity.launch && source->revision == identity.revision);
    assert(kind == SI_CALLBACK_TIMER && first == 0 && second == 2);
    delivered++;
}
static void wait_wake(unsigned minimum) {
    unsigned i;
    const struct timespec pause = {0, SI_CHILD_TIMER_NS_PER_MS};
    for (i = 0; i < TEST_WAIT_POLLS; i++) {
        pthread_mutex_lock(&wake_mutex);
        unsigned ready = wakes >= minimum;
        pthread_mutex_unlock(&wake_mutex);
        if (ready)
            return;
        nanosleep(&pause, NULL);
    }
    assert(0);
}
static void *foreign(void *opaque) {
    (void)opaque;
    assert(!si_child_timer_arm(&timer, &identity, 2, 0));
    assert(!si_child_timer_cancel(&timer));
    assert(!si_child_timer_stop(&timer));
    return NULL;
}
static void *foreign_retire(void *opaque) {
    assert(si_child_timer_retire_source(&timer, opaque));
    return NULL;
}
static void *shutdown_producer(void *opaque) {
    (void)opaque;
    assert(si_child_timer_shutdown(&timer));
    return NULL;
}
int main(void) {
    const struct si_callback_api api = {stock, wake, NULL};
    pthread_t other;
    assert(!cp_log_start(STDERR_FILENO, "timer-test"));
    assert(si_callback_gate_init(&gate, &api));
    assert(si_callback_gate_set_owned(&gate, owned, NULL));
    assert(si_child_timer_init(&timer, &gate));
    assert(si_callback_gate_set_registration_validator(&gate, si_child_timer_validate, &timer));
    assert(si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 42));
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_capture_source(&gate, 100, &identity));
    assert(!pthread_create(&other, NULL, foreign, NULL));
    assert(!pthread_join(other, NULL));
    /* Old timeout already queued, same process, then cancel/rearm another timer. */
    assert(si_child_timer_arm(&timer, &identity, 2, 0));
    wait_wake(1);
    assert(si_child_timer_cancel(&timer));
    assert(si_child_timer_arm(&timer, &identity, 3, TEST_LONG_TIMEOUT_MS));
    assert(si_callback_gate_drain(&gate) && !delivered);
    assert(si_child_timer_cancel(&timer));
    assert(si_child_timer_arm(&timer, &identity, 2, 0));
    wait_wake(2);
    assert(si_callback_gate_drain(&gate) && delivered == 1);
    assert(si_callback_gate_drain(&gate) && delivered == 1);
    /* A timeout from the old process does not belong to a reused callback address. */
    assert(si_child_timer_arm(&timer, &identity, 2, 0));
    wait_wake(3);
    struct si_callback_source old = identity;
    si_callback_gate_retire_source(&gate, 100);
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_capture_source(&gate, 100, &identity));
    assert(identity.launch != old.launch);
    assert(si_callback_gate_drain(&gate) && delivered == 1);
    assert(si_child_timer_cancel(&timer));
    assert(!si_child_timer_arm(&timer, &old, 2, 0));
    assert(si_child_timer_arm(&timer, &identity, 3, TEST_LONG_TIMEOUT_MS));
    assert(!si_child_timer_retire_source(&timer, &old));
    assert(!pthread_create(&other, NULL, foreign_retire, &identity));
    assert(!pthread_join(other, NULL));
    assert(si_child_timer_drained(&timer));
    /* Failed wake leaves the immutable event queued; source fault prohibits rearm. */
    pthread_mutex_lock(&wake_mutex);
    refuse_wake = 1;
    pthread_mutex_unlock(&wake_mutex);
    assert(si_child_timer_arm(&timer, &identity, 2, 0));
    wait_wake(4);
    pthread_t shutdown_peer;
    assert(!pthread_create(&other, NULL, shutdown_producer, NULL));
    assert(!pthread_create(&shutdown_peer, NULL, shutdown_producer, NULL));
    assert(!pthread_join(other, NULL));
    assert(!pthread_join(shutdown_peer, NULL));
    assert(si_callback_gate_drain(&gate) && delivered == 1);
    assert(si_child_timer_drained(&timer));
    assert(!si_child_timer_arm(&timer, &identity, 2, 0));
    assert(si_child_timer_stop(&timer));
    si_callback_gate_retire_source(&gate, 100);
    assert(si_callback_gate_child_drained(&gate));
    assert(!pthread_cond_destroy(&timer.condition));
    assert(!pthread_mutex_destroy(&timer.mutex));
    assert(!pthread_mutex_destroy(&gate.mutex));
    cp_log_stop();
    return 0;
}
