/* Uninstalled fixture. Real compiled callback/gate; native binding is synthetic. */
#include "../src/hook_smartphone_integrator/child_reply.h"
static struct si_callback_gate gate;
static struct si_child_reply source;
static unsigned calls, kind, first, second;
static int wake(void *context) {
    (void)context;
    return 1;
}
static void stock(void *context, enum si_callback_kind k, uint32_t a, uint32_t b) {
    (void)context;
    (void)k;
    (void)a;
    (void)b;
}
static void owned(void *context, const struct si_callback_source *identity, enum si_callback_kind k,
                  uint32_t a, uint32_t b) {
    (void)context;
    (void)identity;
    calls++;
    kind = k;
    first = a;
    second = b;
}
int si_reply_arm_initialize(uintptr_t lifecycle) {
    const struct si_callback_api api = {stock, wake, NULL};
    struct si_callback_source identity;
    return si_callback_gate_init(&gate, &api) && si_callback_gate_set_owned(&gate, owned, NULL) &&
           si_callback_gate_set_registration_validator(&gate, si_child_reply_validate, &source) &&
           si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 42) &&
           si_callback_gate_bind_source(&gate, 100, 0) &&
           si_callback_gate_capture_source(&gate, 100, &identity) &&
           si_child_reply_init(&source, &gate, &identity, 1) &&
           si_child_reply_bind(&source, lifecycle);
}
void *si_reply_arm_interface(void) {
    return &source.reply;
}
void *si_reply_arm_lifecycle(void) {
    return &source.lifecycle;
}
void si_reply_arm_drain(void) {
    si_callback_gate_drain(&gate);
}
void si_reply_arm_retire(void) {
    si_child_reply_retire(&source);
}
void si_reply_arm_status(uint32_t *out) {
    out[0] = calls;
    out[1] = kind;
    out[2] = first;
    out[3] = second;
    out[4] = source.metadata_seen;
    out[5] = source.fault;
    out[6] = gate.count;
}
