/* Real actor/lifecycle sequencing. Native registration, transport and producer
 * boundaries are mocks; their actual ARM/socket implementations have own tests. */
#include "../src/hook_smartphone_integrator/child_session.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <string.h>
#include <unistd.h>
static struct si_child_session session;
static struct si_child_lifecycle child;
static struct si_callback_gate gate;
static struct si_native_scheduler scheduler;
static struct si_p5092_child_contract contract;
static struct si_p5092_child_channel channel;
static uint32_t original_slot = 77, borrowed_slot = 77;
static unsigned original_closed_flag, current_closed_flag, transport_drained_flag,
    producers_drained_flag;
static unsigned prepares, fail_prepare, restores, launches, cancels, published, release_calls, live,
    allow_restore;
static unsigned wlan;
static unsigned fence_done;
static uint64_t fence_serial;
/* Force-queued AO delivery is mocked here; native_queue has separate real
 * enqueue/execute/delete tests. The actor must retain ownership while pending. */
int si_native_scheduler_fence(struct si_native_scheduler *s, uint64_t *ticket) {
    assert(s == &scheduler && session.phase == SI_CHILD_SESSION_CLEANUP);
    *ticket = ++fence_serial;
    return 1;
}
enum si_native_fence_status si_native_scheduler_fence_status(struct si_native_scheduler *s,
                                                             uint64_t ticket) {
    assert(s == &scheduler && ticket == fence_serial);
    return fence_done ? SI_NATIVE_FENCE_COMPLETE : SI_NATIVE_FENCE_PENDING;
}
static void *transport = &transport;
static int wake(void *p) {
    (void)p;
    return 1;
}
static void stock(void *p, enum si_callback_kind k, uint32_t a, uint32_t b) {
    (void)p;
    (void)k;
    (void)a;
    (void)b;
    assert(0);
}
static void owned(void *p, const struct si_callback_source *s, enum si_callback_kind k, uint32_t a,
                  uint32_t b) {
    (void)p;
    (void)s;
    (void)k;
    (void)a;
    (void)b;
}
static int admit(void *p, const struct si_child_selection *s) {
    (void)p;
    return s->device == 9 && (!live || (wlan && child.phase == SI_CHILD_STARTING));
}
int si_child_registration_restore_original(struct si_child_registration *r,
                                           const struct si_child_registration_api *api,
                                           const void *factory, void *listener, void *reply) {
    (void)api;
    (void)factory;
    (void)listener;
    (void)reply;
    void *wrapper = r->original_wrapper;
    assert(wrapper == (void *)(uintptr_t)77 && !live && !borrowed_slot);
    assert(original_closed_flag && transport_drained_flag && producers_drained_flag);
    if (published)
        assert(current_closed_flag);
    if (!allow_restore)
        return 0;
    ++restores;
    borrowed_slot = 0; /* Original proxy may be disconnected, no manager alive. */
    return 1;
}
static int cancel(void *p, const struct si_callback_source *s) {
    (void)p;
    (void)s;
    ++cancels;
    return 1;
}
static int producers(void *p) {
    (void)p;
    return producers_drained_flag;
}
static void construct(void *p, uint32_t id, void *reply, const void *factory, void *listener) {
    (void)p;
    (void)id;
    (void)reply;
    (void)factory;
    (void)listener;
}
static void native_operation(void *p) {
    (void)p;
}
static void generic_release(void *p) {
    (void)p;
    ++release_calls;
}
static void copy_proxy(void *a, const void *b) {
    (void)a;
    (void)b;
}
static enum si_child_transport_ready readiness = SI_CHILD_TRANSPORT_READY;
enum si_child_transport_ready si_child_transport_ready(struct si_child_channel *t) {
    assert(t == transport);
    return readiness;
}
int si_child_transport_publish(struct si_child_channel *t, const struct si_callback_source *s,
                               const struct cp_session_descriptor *d, uid_t uid) {
    assert(t == transport && s->launch && d->launch == s->launch && uid == geteuid());
    assert(session.current.phase == SI_REGISTRATION_OPEN && !restores);
    ++published;
    return 1;
}
int si_child_transport_publish_bootstrap(struct si_child_channel *t,
                                         const struct si_callback_source *s,
                                         const struct cp_session_descriptor *d, uid_t uid,
                                         const struct cp_session_bootstrap *b) {
    assert(wlan && b->owner_pid == 123 && b->bootstrap.serial[0] == 'S');
    return si_child_transport_publish(t, s, d, uid);
}
int si_child_transport_retire(struct si_child_channel *t, const struct si_callback_source *s) {
    (void)s;
    assert(t == transport);
    return 1;
}
int si_child_transport_drained(struct si_child_channel *t) {
    assert(t == transport);
    return transport_drained_flag;
}
int si_child_transport_validate(void *t, const struct si_callback_source *s,
                                enum si_callback_kind k, uint64_t serial) {
    (void)s;
    (void)k;
    (void)serial;
    assert(t == transport);
    return 0;
}
int si_child_registration_adopt_original(struct si_child_registration *r,
                                         struct si_callback_gate *g, struct si_native_scheduler *q,
                                         uint32_t *original, uint32_t *slot,
                                         const struct si_child_registration_api *api,
                                         const struct si_original_registration_api *copy,
                                         const void *listener, const void *reply) {
    (void)listener;
    (void)reply;
    assert(g == &gate && q == &scheduler && !live);
    assert(child.phase == SI_CHILD_PREPARING && gate.mode == SI_CALLBACK_OWNER_SI_CHILD &&
           !gate.source);
    assert(api->release == generic_release && copy->destroy_proxy == generic_release);
    assert(*original == 77 && *slot == 77);
    r->original_wrapper = (void *)(uintptr_t)*original;
    *slot = 0;
    r->phase = SI_REGISTRATION_OPEN;
    return 1;
}
int si_child_registration_open(struct si_child_registration *r, struct si_callback_gate *g,
                               struct si_native_scheduler *q, const struct si_callback_source *s,
                               uint64_t serial, const struct si_child_registration_api *api,
                               const void *factory, uint32_t *slot) {
    (void)g;
    (void)q;
    (void)api;
    (void)factory;
    assert(session.original.phase == SI_REGISTRATION_DISPOSED && serial && !*slot);
    r->reply.identity = *s;
    r->phase = SI_REGISTRATION_OPEN;
    *slot = (uint32_t)(uintptr_t)r->wrapper;
    return 1;
}
int si_child_registration_retire(struct si_child_registration *r) {
    r->phase = SI_REGISTRATION_RETIRING;
    borrowed_slot = 0;
    return 1;
}
int si_child_registration_poll(struct si_child_registration *r) {
    return r == &session.original ? original_closed_flag : current_closed_flag;
}
int si_child_registration_dispose(struct si_child_registration *r) {
    assert(si_callback_gate_child_drained(&gate));
    r->phase = SI_REGISTRATION_DISPOSED;
    return 1;
}
int si_child_reply_validate(void *p, const struct si_callback_source *s, enum si_callback_kind k,
                            uint64_t serial) {
    (void)p;
    (void)s;
    (void)k;
    (void)serial;
    return 0;
}
static int native_admit(void *p, const struct si_child_selection *s) {
    (void)p;
    return contract.ready(contract.context, s);
}
static int prepare(void *p, const struct si_child_selection *s) {
    (void)p;
    assert(session.original.phase == (wlan ? SI_REGISTRATION_DISPOSED : SI_REGISTRATION_EMPTY) &&
           child.phase == SI_CHILD_PREPARING);
    ++prepares;
    return !fail_prepare && native_admit(p, s);
}
static int launch(void *p, struct si_callback_source *s) {
    (void)p;
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_capture_source(&gate, 100, s));
    ++launches;
    live = 1;
    struct cp_session_descriptor d = {wlan ? CP_SESSION_WLAN : CP_SESSION_USB,
                                      4242,
                                      9,
                                      CP_SESSION_CONNECTOR_NEW,
                                      wlan ? CP_SESSION_NO_USB_SLOT : 1,
                                      s->launch,
                                      s->revision,
                                      1,
                                      1};
    return channel.publish(channel.context, s, &d);
}
static int setup(void *p, const struct si_callback_source *s) {
    (void)p;
    return contract.register_service(contract.context, s);
}
static int stop(void *p) {
    (void)p;
    return channel.retire(channel.context, &child.identity);
}
static void dead(void *p) {
    (void)p;
    live = 0;
    si_callback_gate_retire_source(&gate, 100);
}
static int quiet(void *p) {
    (void)p;
    return !live;
}
static int barrier(void *p) {
    (void)p;
    return channel.drained(channel.context) &&
           contract.drained(contract.context, &child.identity) &&
           (wlan || !child.prepared ||
            contract.finalization_drained(contract.context, &child.identity));
}
static int restore(void *p) {
    (void)p;
    assert((restores && !borrowed_slot) || (fail_prepare && borrowed_slot == original_slot));
    return 1;
}
static void child_owned(void *p, const struct si_callback_source *s, enum si_callback_kind k,
                        uint32_t a, uint32_t b) {
    (void)p;
    (void)s;
    (void)k;
    (void)a;
    (void)b;
}
static int connect_proxy(void *context) {
    (void)context;
    return SI_REGISTRATION_CONNECT_OK;
}
static void run(unsigned abort_before_launch) {
    fence_done = 0;
    const struct si_callback_api queue = {stock, wake, NULL};
    assert(si_callback_gate_init(&gate, &queue) && si_callback_gate_set_owned(&gate, owned, NULL));
    scheduler.event_thread = pthread_self();
    const struct si_child_session_api api = {
        admit,
        cancel,
        producers,
        NULL,
        &session,
        &session,
        &session,
        &original_slot,
        &borrowed_slot,
        {construct, native_operation, native_operation, native_operation, &session, &session,
         connect_proxy},
        {copy_proxy, native_operation, copy_proxy, generic_release}};
    assert(si_child_session_init(&session, &child, &gate, &scheduler, transport, &api));
    contract = si_child_session_contract(&session);
    channel = si_child_session_channel(&session);
    const struct si_child_api native = {native_admit, prepare, launch,  setup,       stop, dead,
                                        quiet,        barrier, restore, child_owned, NULL};
    assert(si_child_init(&child, &gate, &native) == SI_CHILD_APPLIED);
    const struct si_child_selection selection = {wlan ? SI_CHILD_WLAN : SI_CHILD_USB, 9, 1, 1};
    if (fail_prepare) {
        assert(!si_child_session_start(&session, &selection));
        assert(prepares == 1 && !launches && !restores && borrowed_slot == original_slot);
        assert(child.phase == SI_CHILD_STOPPING && session.phase == SI_CHILD_SESSION_CLEANUP);
        assert(si_child_session_poll(&session) && gate.mode == SI_CALLBACK_OWNER_SI_CHILD);
        transport_drained_flag = producers_drained_flag = 1;
        assert(si_child_session_poll(&session) && session.phase == SI_CHILD_SESSION_IDLE);
        assert(!restores && borrowed_slot == original_slot &&
               gate.mode == SI_CALLBACK_OWNER_NATIVE);
        pthread_mutex_destroy(&gate.mutex);
        return;
    }
    if (wlan) {
        struct cp_session_bootstrap b = {0};
        b.owner_pid = 123;
        b.owner_birth = 456;
        memset(b.bootstrap.token, 'a', sizeof(b.bootstrap.token));
        b.bootstrap.ip[0] = 192;
        b.bootstrap.ip[3] = 1;
        b.bootstrap.device[0] = 2;
        b.bootstrap.address[0] = 4;
        b.bootstrap.serial[0] = 'S';
        b.bootstrap.serial_size = 1;
        assert(si_child_session_start_bootstrap(&session, &selection, &b));
        b.bootstrap.serial[0] = 'X'; /* Actor must own the original snapshot. */
        assert(!prepares && !child.prepared);
    } else {
        assert(si_child_session_start(&session, &selection));
        assert(prepares == 1 && child.prepared);
    }
    assert(session.phase == SI_CHILD_SESSION_ORIGINAL_RETIRING && !launches);
    assert(si_child_session_poll(&session) && !launches && !restores);
    if (abort_before_launch)
        assert(si_child_session_stop(&session));
    original_closed_flag = 1;
    assert(si_child_session_poll(&session) && prepares == 1);
    if (!abort_before_launch) {
        assert(launches == 1 && published == 1 && session.phase == SI_CHILD_SESSION_ACTIVE);
        assert(si_child_notify(&child, &child.identity, SI_CHILD_PROXY_READY) == SI_CHILD_APPLIED);
        assert(si_child_session_stop(&session) && live);
        assert(si_child_session_poll(&session) && !restores);
        assert(si_child_notify(&child, &child.identity, SI_CHILD_PROCESS_EXIT) == SI_CHILD_APPLIED);
    }
    assert(si_child_session_poll(&session) && !restores);
    transport_drained_flag = producers_drained_flag = 1;
    assert(si_child_session_poll(&session));
    if (!abort_before_launch) {
        assert(!restores);
        current_closed_flag = 1;
    }
    assert(si_child_session_poll(&session));
    assert(!restores && gate.mode == SI_CALLBACK_OWNER_SI_CHILD && !borrowed_slot);
    allow_restore = 1;
    assert(si_child_session_poll(&session));
    if (!wlan) {
        assert(session.phase == SI_CHILD_SESSION_CLEANUP && session.finalization_fence &&
               gate.mode == SI_CALLBACK_OWNER_SI_CHILD);
        uint64_t ticket = fence_serial;
        struct si_callback_source stale = child.identity;
        ++stale.launch;
        assert(!contract.finalization_drained(contract.context, &stale));
        assert(si_child_session_poll(&session) && fence_serial == ticket);
        fence_done = 1;
        assert(si_child_session_poll(&session));
        assert(!session.finalization_fence);
    }
    assert(restores == 1 && !release_calls && cancels && session.phase == SI_CHILD_SESSION_IDLE);
    assert(gate.mode == SI_CALLBACK_OWNER_NATIVE && !borrowed_slot);
    pthread_mutex_destroy(&gate.mutex);
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "child-session-test"));
    run(0);
    original_closed_flag = current_closed_flag = transport_drained_flag = producers_drained_flag =
        0;
    restores = launches = cancels = published = release_calls = live = allow_restore = 0;
    borrowed_slot = original_slot;
    prepares = 0;
    run(1);
    prepares = restores = launches = cancels = published = release_calls = live = allow_restore = 0;
    original_closed_flag = current_closed_flag = transport_drained_flag = producers_drained_flag =
        0;
    borrowed_slot = original_slot;
    fail_prepare = 1;
    run(0);
    prepares = restores = launches = cancels = published = release_calls = live = allow_restore = 0;
    original_closed_flag = current_closed_flag = transport_drained_flag = producers_drained_flag =
        0;
    borrowed_slot = original_slot;
    fail_prepare = 0;
    wlan = 1;
    run(0);
    assert(!session.has_bootstrap && !session.bootstrap.owner_pid);
    cp_log_stop();
    return 0;
}
