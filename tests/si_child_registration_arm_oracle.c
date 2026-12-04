/* Uninstalled ARM fixture: real registration/reply/lifetime/fence components.
 * Native function bodies and explicit OS/broker boundaries supplied by oracle. */
#include "../src/hook_smartphone_integrator/child_registration.h"
static struct si_child_registration source;
static struct si_callback_gate gate;
static struct si_native_scheduler scheduler;
static void *events[8];
static unsigned count, head, reports;
static int enqueue(unsigned id, void *event, unsigned out_of_band, unsigned internal) {
    if (id != SI_CONTROLLER_QUEUE_ID || out_of_band || internal || count == 8)
        return 0;
    events[count++] = event;
    return 1;
}
static int wake(void *context) {
    return si_native_scheduler_wake(context);
}
static void drain(void *context) {
    (void)context;
    si_callback_gate_drain(&gate);
}
static void stock(void *context, enum si_callback_kind kind, uint32_t a, uint32_t b) {
    (void)context;
    (void)kind;
    (void)a;
    (void)b;
}
static void owned(void *context, const struct si_callback_source *identity,
                  enum si_callback_kind kind, uint32_t a, uint32_t b) {
    (void)context;
    (void)identity;
    (void)kind;
    (void)a;
    (void)b;
    reports++;
}
static int validate(void *context, const struct si_callback_source *identity,
                    enum si_callback_kind kind, uint64_t serial) {
    (void)context;
    if (!source.private_reply || source.phase == SI_REGISTRATION_DISPOSED)
        return 0;
    return si_child_reply_validate(&source.reply, identity, kind, serial);
}
int si_registration_arm_open(const void *factory, uint32_t *slot, const void *proxy_vtable,
                             const void *service_vtable) {
    const struct si_callback_api callbacks = {stock, wake, &scheduler};
    const struct si_child_registration_api native = {
        (void (*)(void *, uint32_t, void *, const void *, void *))0x1679cc,
        (void (*)(void *))0x40a4a68,
        (void (*)(void *))0x409d4e8,
        (void (*)(void *))0x167fbc,
        proxy_vtable,
        service_vtable,
        (int (*)(void *))0x409e4f4};
    struct si_callback_source identity;
    return si_native_scheduler_init(&scheduler, enqueue, drain, NULL) &&
           si_callback_gate_init(&gate, &callbacks) &&
           si_callback_gate_set_owned(&gate, owned, NULL) &&
           si_callback_gate_set_registration_validator(&gate, validate, NULL) &&
           si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 42) &&
           si_callback_gate_bind_source(&gate, 100, 0) &&
           si_callback_gate_capture_source(&gate, 100, &identity) &&
           si_child_registration_open(&source, &gate, &scheduler, &identity, 1, &native, factory,
                                      slot);
}
void *si_registration_arm_wrapper(void) {
    return source.wrapper;
}
void *si_registration_arm_reply(void) {
    return &source.reply.reply;
}
void *si_registration_arm_listener(void) {
    return &source.reply.lifecycle;
}
int si_registration_arm_native_closed(void) {
    return si_child_native_lifetime_closed(&source.lifetime);
}
int si_registration_arm_retire(void) {
    return si_child_registration_retire(&source);
}
int si_registration_arm_poll(void) {
    return si_child_registration_poll(&source);
}
int si_registration_arm_dispose(void) {
    return si_child_registration_dispose(&source);
}
void si_registration_arm_quiesce(void) {
    si_callback_gate_retire_source(&gate, 100);
    si_callback_gate_drain(&gate);
}
int si_registration_arm_dispatch(unsigned execute) {
    if (head == count)
        return 0;
    void *event = events[head++];
    const struct si_native_event_vtable *vtable = *(const struct si_native_event_vtable **)event;
    if (execute)
        vtable->execute(event);
    vtable->delete_object(event);
    return 1;
}
unsigned si_registration_arm_reports(void) {
    return reports;
}
int si_registration_arm_connected_alive(void *proxy) {
    uint32_t state = 1;
    source.reply.lifecycle.vtable->alive(&source.reply.lifecycle, proxy, &state);
    return SI_REGISTRATION_CONNECT_OK;
}

int si_registration_arm_adopt(uint32_t *original_slot, uint32_t *borrowed_slot,
                              const void *const *expected) {
    const struct si_callback_api callbacks = {stock, wake, &scheduler};
    const struct si_child_registration_api native = {NULL,
                                                     (void (*)(void *))0x40a4a68,
                                                     (void (*)(void *))0x409d4e8,
                                                     (void (*)(void *))0x409e470,
                                                     expected[0],
                                                     expected[1],
                                                     (int (*)(void *))0x409e4f4};
    const struct si_original_registration_api copy = {
        (void (*)(void *, const void *))0x409d388, (void (*)(void *))0x409d2fc,
        (void (*)(void *, const void *))0x40a4c78, (void (*)(void *))0x409e470};
    return si_native_scheduler_init(&scheduler, enqueue, drain, NULL) &&
           si_callback_gate_init(&gate, &callbacks) &&
           si_callback_gate_set_owned(&gate, owned, NULL) &&
           si_callback_gate_set_registration_validator(&gate, validate, NULL) &&
           si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 42) &&
           si_child_registration_adopt_original(&source, &gate, &scheduler, original_slot,
                                                borrowed_slot, &native, &copy, expected[2],
                                                expected[3]);
}
int si_registration_arm_restore(const void *factory, void *listener, void *reply) {
    struct si_child_registration_api typed = source.native;
    typed.construct = (void (*)(void *, uint32_t, void *, const void *, void *))0x1679cc;
    typed.release = (void (*)(void *))0x167fbc;
    return si_child_registration_restore_original(&source, &typed, factory, listener, reply);
}
