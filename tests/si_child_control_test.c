#include "../src/hook_smartphone_integrator/callback_gate.h"
#include <assert.h>
static struct si_callback_gate gate;
static unsigned controls, stock_calls;
static int wake(void *p) {
    (void)p;
    return 1;
}
static void stock(void *p, enum si_callback_kind k, uint32_t a, uint32_t b) {
    (void)p;
    (void)k;
    (void)a;
    (void)b;
    ++stock_calls;
}
static void owned(void *p, const struct si_callback_source *s, enum si_callback_kind k, uint32_t a,
                  uint32_t b) {
    (void)p;
    (void)s;
    (void)k;
    (void)a;
    (void)b;
    assert(0);
}
static void control(void *p, enum si_callback_kind k, uint32_t a, uint32_t b) {
    (void)p;
    assert(pthread_equal(gate.event_thread, pthread_self()));
    assert(!pthread_mutex_trylock(&gate.mutex));
    pthread_mutex_unlock(&gate.mutex);
    assert(a == 9 && b == 0 && (k == SI_CALLBACK_MMI_DISCONNECT || k == SI_CALLBACK_DEVICE_CHANGE));
    ++controls;
}
static void *producer(void *p) {
    (void)p;
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_DEVICE_CHANGE, 9, 0) == SI_CALLBACK_QUEUED);
    return NULL;
}
int main(void) {
    const struct si_callback_api api = {stock, wake, NULL};
    pthread_t thread;
    assert(si_callback_gate_init(&gate, &api));
    assert(si_callback_gate_set_owned(&gate, owned, NULL));
    assert(si_callback_gate_set_control(&gate, control, NULL));
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_MMI_DISCONNECT, 9, 0) ==
           SI_CALLBACK_EXECUTED);
    assert(stock_calls == 1 && !controls);
    assert(si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 9));
    /* Cancellation must work before callback/PID allocation. */
    assert(!gate.source);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_MMI_DISCONNECT, 9, 0) ==
           SI_CALLBACK_EXECUTED);
    assert(controls == 1 && stock_calls == 1);
    assert(!pthread_create(&thread, NULL, producer, NULL));
    assert(!pthread_join(thread, NULL));
    assert(controls == 1 && si_callback_gate_drain(&gate) && controls == 2);
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_APP_STATE, 2, 0) == SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_MMI_DISCONNECT, 9, 0) ==
           SI_CALLBACK_EXECUTED);
    assert(controls == 3 && stock_calls == 1);
    si_callback_gate_retire_source(&gate, 100);
    assert(!pthread_create(&thread, NULL, producer, NULL));
    assert(!pthread_join(thread, NULL));
    assert(si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_NATIVE, UINT32_MAX));
    assert(si_callback_gate_drain(&gate) && controls == 3 && stock_calls == 1);
    assert(!pthread_mutex_destroy(&gate.mutex));
    return 0;
}
