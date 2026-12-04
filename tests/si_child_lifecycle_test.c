#include "../src/hook_smartphone_integrator/child_lifecycle.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/common/async_log.h"

static struct si_child_lifecycle child;
static struct si_callback_gate gate;
static unsigned supported, prepared, launched, setup_calls, stopped, dead, restored;
static unsigned live, barrier_ready, fail_prepare, fail_launch, fail_setup, fail_stop, fail_restore;
static const uintptr_t callback = 0x100;
static const struct si_child_selection selection = {SI_CHILD_WLAN, 42, 1, 1};
static int admit(void *context, const struct si_child_selection *s) {
    assert(context == &child && s->device == 42);
    return supported && !live;
}
static int prepare(void *context, const struct si_child_selection *s) {
    assert(context == &child && s->device == 42 && gate.mode == SI_CALLBACK_OWNER_SI_CHILD);
    prepared++;
    return !fail_prepare;
}
static int launch(void *context, struct si_callback_source *identity) {
    assert(context == &child && child.phase == SI_CHILD_STARTING);
    assert(si_child_start(&child, &selection) == SI_CHILD_FAILED); /* Reentrant backend. */
    assert(si_callback_gate_bind_source(&gate, callback, 0));
    assert(si_callback_gate_capture_source(&gate, callback, identity));
    live = 1;
    launched++;
    return !fail_launch;
}
static int init_setup(void *context, const struct si_callback_source *identity) {
    assert(context == &child && identity->launch == child.identity.launch && live);
    setup_calls++;
    return !fail_setup;
}
static int stop(void *context) {
    assert(context == &child && child.phase == SI_CHILD_STOPPING);
    stopped++;
    return !fail_stop;
}
static void process_dead(void *context) {
    assert(context == &child);
    dead++;
    live = 0;
    si_callback_gate_retire_source(&gate, callback);
}
static int quiescent(void *context) {
    assert(context == &child);
    return !live;
}
static int barrier(void *context) {
    assert(context == &child);
    return barrier_ready;
}
static int restore(void *context) {
    assert(context == &child && !live && barrier_ready);
    if (fail_restore)
        return 0;
    restored++;
    return 1;
}
static void owned(void *context, const struct si_callback_source *identity,
                  enum si_callback_kind kind, uint32_t first, uint32_t second) {
    assert(context == &child && pthread_equal(child.event_thread, pthread_self()) && !second);
    assert(!pthread_mutex_trylock(&gate.mutex));
    pthread_mutex_unlock(&gate.mutex);
    if (kind == SI_CALLBACK_PROCESS_DEAD)
        assert(si_child_notify(&child, identity, SI_CHILD_PROCESS_EXIT) == SI_CHILD_APPLIED);
    else if (kind == SI_CALLBACK_APP_STATE) {
        /* Independent native literals: process proxy STARTED=2, setup=5,
         * media SERVICE_STARTED=3. The controller core does not parse wire enums. */
        enum si_child_event event = first == 2   ? SI_CHILD_PROXY_READY
                                    : first == 5 ? SI_CHILD_SETUP_COMPLETE
                                                 : SI_CHILD_MEDIA_STARTED;
        assert(si_child_notify(&child, identity, event) != SI_CHILD_FAILED);
    } else {
        assert(kind == SI_CALLBACK_TIMER);
        assert(si_child_notify(&child, identity, SI_CHILD_FAILURE) != SI_CHILD_IGNORED);
    }
}
static void stock(void *context, enum si_callback_kind kind, uint32_t first, uint32_t second) {
    (void)context;
    (void)kind;
    (void)first;
    (void)second;
    assert(0); /* SI_CHILD must never send an unscoped callback to stock. */
}
static int wake(void *context) {
    (void)context;
    return 1;
}
static void report(unsigned native_state) {
    assert(si_callback_gate_submit_owned(&gate, &child.identity, SI_CALLBACK_APP_STATE,
                                         native_state, 0) == SI_CALLBACK_QUEUED);
    assert(si_callback_gate_drain(&gate));
}
static void exit_child(void) {
    assert(si_callback_gate_submit_source(&gate, &child.identity) == SI_CALLBACK_QUEUED);
    assert(si_callback_gate_drain(&gate));
}
static void *foreign(void *unused) {
    (void)unused;
    assert(si_child_start(&child, &selection) == SI_CHILD_FAILED);
    assert(si_child_stop(&child) == SI_CHILD_FAILED);
    assert(si_child_prepare_reserved(&child) == SI_CHILD_FAILED);
    assert(si_child_poll_cleanup(&child) == SI_CHILD_FAILED);
    return NULL;
}
static void *proxy_producer(void *opaque) {
    const struct si_callback_source *identity = opaque;
    assert(si_callback_gate_submit_owned(&gate, identity, SI_CALLBACK_APP_STATE, 2, 0) ==
           SI_CALLBACK_QUEUED);
    return NULL;
}
int main(void) {
    char log_path[] = "/tmp/si-child-stop-log.XXXXXX";
    int log_fd = mkstemp(log_path);
    assert(log_fd >= 0 && !unlink(log_path));
    assert(!cp_log_start(log_fd, "child-stop-test"));
    const struct si_callback_api queue = {stock, wake, NULL};
    const struct si_child_api api = {admit,     prepare, launch,  init_setup, stop,  process_dead,
                                     quiescent, barrier, restore, owned,      &child};
    struct si_callback_source old;
    struct si_child_selection usb = {SI_CHILD_USB, 42, 2, 1};
    pthread_t thread;
    assert(si_callback_gate_init(&gate, &queue));
    assert(!si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, UINT32_MAX));
    assert(si_child_init(&child, &gate, &api) == SI_CHILD_APPLIED);
    assert(!pthread_create(&thread, NULL, foreign, NULL));
    assert(!pthread_join(thread, NULL));
    assert(si_child_start(&child, &selection) == SI_CHILD_FAILED); /* No WLAN descriptor. */
    assert(!prepared && !launched && gate.mode == SI_CALLBACK_OWNER_NATIVE);
    supported = 1;
    fail_prepare = 1;
    assert(si_child_start(&child, &selection) == SI_CHILD_FAILED &&
           child.phase == SI_CHILD_STOPPING);
    assert(!launched && gate.mode == SI_CALLBACK_OWNER_SI_CHILD);
    barrier_ready = 1;
    assert(si_child_poll_cleanup(&child) == SI_CHILD_APPLIED);
    barrier_ready = 0;
    fail_prepare = 0;
    assert(si_child_start(&child, &selection) == SI_CHILD_APPLIED);
    old = child.identity;
    assert(si_child_start(&child, &usb) == SI_CHILD_FAILED && launched == 1);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_APP_STATE, 2, 0) == SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_TIMER, 0, 2) == SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_DEVICE_CHANGE, 42, 0) ==
           SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_MMI_DISCONNECT, 42, 0) ==
           SI_CALLBACK_CONSUMED);
    assert(si_callback_gate_submit_owned(&gate, &child.identity, SI_CALLBACK_TIMER, 1, 2) ==
           SI_CALLBACK_FAILED);
    assert(!si_callback_gate_advance_mode(&gate, (enum si_callback_owner_mode)1, UINT32_MAX));
    report(3); /* Media before proxy/setup cannot become RUNNING. */
    assert(child.phase == SI_CHILD_STARTING && !setup_calls);
    assert(!pthread_create(&thread, NULL, proxy_producer, &old));
    assert(!pthread_join(thread, NULL));
    assert(child.phase == SI_CHILD_STARTING && !setup_calls);
    assert(si_callback_gate_drain(&gate));
    report(2); /* Duplicate proxy availability does not repeat init/setup. */
    assert(child.phase == SI_CHILD_INITIALIZING && setup_calls == 1);
    report(5);
    assert(child.phase == SI_CHILD_INITIALIZED);
    report(3);
    assert(child.phase == SI_CHILD_RUNNING);
    assert(si_child_stop(&child) == SI_CHILD_APPLIED && stopped == 2);
    assert(si_child_stop(&child) == SI_CHILD_APPLIED && stopped == 2);
    assert(si_child_poll_cleanup(&child) == SI_CHILD_IGNORED);
    exit_child();
    assert(dead == 1 && child.phase == SI_CHILD_CLEANUP);
    assert(si_child_poll_cleanup(&child) == SI_CHILD_IGNORED && restored == 1);
    assert(si_child_start(&child, &usb) == SI_CHILD_FAILED);
    barrier_ready = 1;
    fail_restore = 1;
    assert(si_child_poll_cleanup(&child) == SI_CHILD_IGNORED &&
           gate.mode == SI_CALLBACK_OWNER_SI_CHILD);
    fail_restore = 0;
    assert(si_child_poll_cleanup(&child) == SI_CHILD_APPLIED && restored == 2);
    assert(si_child_start(&child, &usb) == SI_CHILD_APPLIED);
    assert(child.selection.transport == SI_CHILD_USB && child.identity.launch != old.launch);
    assert(si_child_notify(&child, &old, SI_CHILD_PROCESS_EXIT) == SI_CHILD_IGNORED);
    assert(si_callback_gate_submit_owned(&gate, &old, SI_CALLBACK_TIMER, 0, 2) ==
           SI_CALLBACK_CONSUMED);
    assert(live && dead == 1 && child.phase == SI_CHILD_STARTING);
    fail_setup = 1;
    assert(si_child_notify(&child, &child.identity, SI_CHILD_PROXY_READY) == SI_CHILD_FAILED);
    assert(child.phase == SI_CHILD_STOPPING && stopped == 3);
    exit_child();
    assert(si_child_poll_cleanup(&child) == SI_CHILD_APPLIED);
    fail_setup = 0;
    fail_launch = fail_stop = 1;
    assert(si_child_start(&child, &selection) == SI_CHILD_FAILED);
    assert(child.phase == SI_CHILD_STOPPING && live && stopped == 4);
    assert(si_child_poll_cleanup(&child) == SI_CHILD_IGNORED);
    assert(si_child_start(&child, &usb) == SI_CHILD_FAILED);
    exit_child();
    assert(si_child_poll_cleanup(&child) == SI_CHILD_APPLIED);
    fail_launch = fail_stop = 0;
    barrier_ready = 0;
    unsigned prior_prepared = prepared, prior_launched = launched;
    assert(si_child_reserve(&child, &selection) == SI_CHILD_APPLIED);
    assert(child.phase == SI_CHILD_PREPARING && gate.mode == SI_CALLBACK_OWNER_SI_CHILD);
    assert(!gate.source && prepared == prior_prepared && launched == prior_launched);
    assert(si_child_reserve(&child, &usb) == SI_CHILD_FAILED);
    assert(si_callback_gate_submit(&gate, SI_CALLBACK_APP_STATE, 2, 0) == SI_CALLBACK_CONSUMED);
    assert(si_child_stop(&child) == SI_CHILD_APPLIED);
    assert(si_child_launch_reserved(&child) == SI_CHILD_FAILED);
    assert(si_child_poll_cleanup(&child) == SI_CHILD_IGNORED);
    barrier_ready = 1;
    assert(si_child_poll_cleanup(&child) == SI_CHILD_APPLIED);
    assert(gate.mode == SI_CALLBACK_OWNER_NATIVE && !live && launched == prior_launched);
    assert(si_child_reserve(&child, &usb) == SI_CHILD_APPLIED);
    assert(si_child_prepare_reserved(&child) == SI_CHILD_APPLIED);
    assert(si_child_prepare_reserved(&child) == SI_CHILD_APPLIED);
    assert(prepared == prior_prepared + 1 && launched == prior_launched && !gate.source);
    supported = 0; /* Launch must not re-admit/re-prepare the retained native context. */
    assert(si_child_launch_reserved(&child) == SI_CHILD_APPLIED);
    assert(prepared == prior_prepared + 1 && launched == prior_launched + 1);
    assert(gate.mode == SI_CALLBACK_OWNER_SI_CHILD && live);
    assert(si_child_launch_reserved(&child) == SI_CHILD_FAILED);
    assert(si_child_stop(&child) == SI_CHILD_APPLIED);
    exit_child();
    assert(si_child_poll_cleanup(&child) == SI_CHILD_APPLIED);
    assert(!pthread_mutex_destroy(&gate.mutex));
    cp_log_stop();
    char diagnostics[16384];
    assert(lseek(log_fd, 0, SEEK_SET) == 0);
    ssize_t size = read(log_fd, diagnostics, sizeof(diagnostics) - 1);
    assert(size > 0 && size < (ssize_t)sizeof(diagnostics) - 1);
    diagnostics[size] = 0;
    assert(strstr(diagnostics, "stop transition reason=prepare_failed"));
    assert(strstr(diagnostics, "stop transition reason=launch_failed"));
    assert(strstr(diagnostics, "stop transition reason=init_setup_failed"));
    assert(strstr(diagnostics, "stop transition reason=explicit_request"));
    unsigned transitions = 0;
    const char *at = diagnostics;
    while ((at = strstr(at, "stop transition reason="))) {
        ++transitions;
        ++at;
    }
    assert(transitions == stopped); /* Repeated requests log/stop only once. */
    assert(!close(log_fd));
    return 0;
}
