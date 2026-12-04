/* Uninstalled ARM fixture. Native OS/COMM/string/producer proofs are synthetic;
 * p5092_child.c chooses actual saved SI launch/build/stop/free boundaries. */
#include "../src/hook_smartphone_integrator/p5092_child.h"
#include "../src/hook_smartphone_integrator/p5092_runtime_abi.h"
#include <string.h>
static struct si_p5092_child backend;
static struct si_child_lifecycle child;
static struct si_callback_gate gate;
static struct si_p5092_owner_context owner;
static struct si_p5092_support support;
static struct si_native_record *device_row;
static struct si_callback_source old;
static uint32_t callback[4], process[4], vtable[2];
static unsigned ready, service_ready, drained, assignments, publications[16], publication_count;
enum {
    FIXTURE_SERVICE_BIND_REPLACEMENT = 2,
    FIXTURE_SERVICE_PROXY_OFFSET = 0xccc,
    FIXTURE_APP_STATE_ADDRESS = 0x165d04
};
static unsigned teardowns;
static unsigned finalization_fence_complete;
static int finalization_drained(void *context, const struct si_callback_source *identity) {
    (void)context;
    (void)identity;
    return finalization_fence_complete;
}
void si_child_native_finalization_fence(unsigned complete) {
    finalization_fence_complete = complete;
}
static struct si_native_record *find(void *proxy, uint32_t id) {
    (void)proxy;
    return device_row->id == id ? device_row : NULL;
}
static void set_state(void *controller, unsigned state) {
    memcpy((unsigned char *)controller + 0x11d0, &state, sizeof(state));
}
static void publish(void *publisher, uint32_t id, unsigned app, unsigned report, unsigned teardown,
                    unsigned valid) {
    (void)publisher;
    (void)id;
    (void)app;
    (void)teardown;
    (void)valid;
    publications[publication_count++] = report;
}
static void set_string(void *value, const char *bytes, unsigned encoding, unsigned count,
                       unsigned copy) {
    /* Explicit mock, NOT a real Unicode ownership/destructor implementation. */
    if (*bytes || encoding != 2 || count || copy)
        return;
    memset(value, 0, 0x28);
    assignments++;
}
static int contract_ready(void *context, const struct si_child_selection *s) {
    (void)context;
    (void)s;
    return ready;
}
static int register_service(void *context, const struct si_callback_source *identity) {
    (void)context;
    (void)identity;
    if (service_ready == FIXTURE_SERVICE_BIND_REPLACEMENT) {
        uint32_t cleared = 0;
        memcpy((unsigned char *)owner.controller + FIXTURE_SERVICE_PROXY_OFFSET, &cleared,
               sizeof(cleared));
        return 1;
    }
    return service_ready;
}
static int teardown(void *context, const struct si_callback_source *identity) {
    (void)context;
    (void)identity;
    teardowns++;
    return 1;
}
unsigned si_child_native_teardowns(void) {
    return teardowns;
}
static int barrier(void *context, const struct si_callback_source *identity) {
    (void)context;
    (void)identity;
    return drained;
}
static int wake(void *context) {
    (void)context;
    return 1;
}
static void stock(void *context, enum si_callback_kind kind, uint32_t first, uint32_t second) {
    (void)context;
    (void)kind;
    (void)first;
    (void)second;
}
int si_child_native_initialize(void *controller, struct si_native_record *row) {
    struct si_p5092_child_native native;
    const struct si_callback_api queue = {stock, wake, NULL};
    const struct si_p5092_child_contract contract = {contract_ready, register_service,     teardown,
                                                     barrier,        finalization_drained, NULL};
    owner.controller = controller;
    owner.api.records.find = find;
    owner.api.set_state = set_state;
    owner.api.publish = publish;
    device_row = row;
    support.strings.set = set_string;
    return si_p5092_child_prepare(&native) && si_callback_gate_init(&gate, &queue) &&
           si_p5092_child_bind(&backend, &child, &gate, &owner, &support, &native, &contract);
}
void si_child_native_proofs(unsigned available, unsigned registered, unsigned barrier_ready) {
    ready = available;
    service_ready = registered;
    drained = barrier_ready;
}
int si_child_native_start(unsigned transport, uint32_t id) {
    struct si_child_selection s = {(enum si_child_transport)transport, id, 1, 1};
    return si_child_start(&child, &s);
}
int si_child_native_reserve_usb(uint32_t id) {
    const struct si_child_selection s = {SI_CHILD_USB, id, 1, 1};
    return si_child_reserve(&child, &s);
}
int si_child_native_prepare_reserved(void) {
    return si_child_prepare_reserved(&child);
}
void si_child_native_prepared_event(void *controller) {
    const uint32_t state = SI_RUNTIME_APP_PREPARED;
    backend.usb_prepared_delivery = 1;
    ((void (*)(void *, const uint32_t *))(uintptr_t)FIXTURE_APP_STATE_ADDRESS)(controller, &state);
    backend.usb_prepared_delivery = 0;
}
int si_child_native_prepared_launch(void *running) {
    (void)running;
    return si_child_native_reserve_usb(42) == SI_CHILD_APPLIED &&
           si_child_prepare_reserved(&child) == SI_CHILD_APPLIED;
}
int si_child_native_launch_reserved(void) {
    return si_child_launch_reserved(&child);
}
int si_child_native_admit(unsigned transport, uint32_t id) {
    struct si_child_selection s = {(enum si_child_transport)transport, id, 1, 1};
    return child.api.admit(child.api.context, &s);
}
static void delete_object(void *object) {
    if (object == callback)
        si_callback_gate_retire_source(&gate, (uintptr_t)object);
}
int si_child_native_process_start(unsigned app, uint32_t *info) {
    vtable[1] = (uint32_t)(uintptr_t)delete_object;
    callback[0] = process[0] = (uint32_t)(uintptr_t)vtable;
    info[0] = 4242;
    info[1] = 0;
    info[2] = (uint32_t)(uintptr_t)callback;
    info[3] = (uint32_t)(uintptr_t)process;
    return si_callback_gate_bind_source(&gate, (uintptr_t)callback, app);
}
int si_child_native_report(uint32_t state) {
    int result =
        si_callback_gate_submit_owned(&gate, &child.identity, SI_CALLBACK_APP_STATE, state, 0);
    si_callback_gate_drain(&gate);
    return result;
}
int si_child_native_stop(void) {
    return si_child_stop(&child);
}
int si_child_native_exit(void) {
    int result = si_callback_gate_submit_source(&gate, &child.identity);
    si_callback_gate_drain(&gate);
    return result;
}
int si_child_native_cleanup(void) {
    return si_child_poll_cleanup(&child);
}
void si_child_native_save(void) {
    old = child.identity;
}
unsigned si_child_native_descriptor(unsigned char *out, unsigned capacity) {
    struct cp_session_descriptor d;
    return si_p5092_child_descriptor(&backend, &d) ? cp_session_descriptor_encode(&d, out, capacity)
                                                   : 0;
}
int si_child_native_stale(void) {
    return si_callback_gate_submit_owned(&gate, &old, SI_CALLBACK_APP_STATE, 5, 0);
}
void si_child_native_status(uint32_t *out) {
    out[0] = child.phase;
    out[1] = gate.mode;
    out[2] = assignments;
    out[3] = publication_count;
    out[4] = backend.failed;
    out[5] = publication_count ? publications[publication_count - 1] : 0;
}
/* Synthetic registered-producer boundary; the private timer/reply producers
 * have their own actual worker/ABI tests. This oracle tests backend routing. */
int si_child_native_watchdog(uint32_t cookie, uint32_t state) {
    int result =
        si_callback_gate_submit_owned(&gate, &child.identity, SI_CALLBACK_WATCHDOG, cookie, state);
    si_callback_gate_drain(&gate);
    return result;
}
int si_child_native_watchdog_timer(void) {
    int result = si_callback_gate_submit_owned(&gate, &child.identity, SI_CALLBACK_TIMER, 0, 1);
    si_callback_gate_drain(&gate);
    return result;
}
void si_child_native_watchdog_counter(uint32_t cookie) {
    backend.watchdog_cookie = cookie;
}
int si_child_native_stale_watchdog(void) {
    return si_callback_gate_submit_owned(&gate, &old, SI_CALLBACK_WATCHDOG, 1, 2);
}
static int legacy_job_result;
int si_child_native_legacy_job(uint32_t job) {
    legacy_job_result = si_callback_gate_submit(&gate, SI_CALLBACK_SERVICE_JOB, job, 0);
    return legacy_job_result;
}
int si_child_native_legacy_job_result(void) {
    return legacy_job_result;
}

static unsigned channel_publications, channel_retirements;
static int channel_drained = 1;
static int channel_publish(void *context, const struct si_callback_source *source,
                           const struct cp_session_descriptor *descriptor) {
    (void)context;
    if (descriptor->pid != 4242 || descriptor->launch != source->launch ||
        descriptor->revision != source->revision)
        return 0;
    ++channel_publications;
    return 1;
}
static int channel_retire(void *context, const struct si_callback_source *source) {
    (void)context;
    (void)source;
    ++channel_retirements;
    return 1;
}
static int channel_drain(void *context) {
    (void)context;
    return channel_drained;
}
static int channel_validate(void *context, const struct si_callback_source *source,
                            enum si_callback_kind kind, uint64_t serial) {
    (void)context;
    (void)source;
    return serial == 1 && (kind == SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED ||
                           kind == SI_CALLBACK_CHILD_CHANNEL_LOST);
}
int si_child_native_enable_channel(void) {
    const struct si_p5092_child_channel api = {channel_publish, channel_retire, channel_drain,
                                               NULL};
    return si_callback_gate_set_registration_validator(&gate, channel_validate, NULL) &&
           si_p5092_child_set_channel(&backend, &api);
}
int si_child_native_channel_event(unsigned loss) {
    int result = si_callback_gate_submit_registered(
        &gate, &child.identity,
        loss ? SI_CALLBACK_CHILD_CHANNEL_LOST : SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED, 0, 0, 1);
    si_callback_gate_drain(&gate);
    return result;
}
void si_child_native_channel_drained(unsigned value) {
    channel_drained = value;
}
void si_child_native_channel_status(unsigned *out) {
    out[0] = channel_publications;
    out[1] = channel_retirements;
    out[2] = child.phase;
    out[3] = backend.initialized;
}
