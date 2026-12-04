#include "../src/hook_smartphone_integrator/p5092_child_registration.h"
#include <string.h>

static struct si_child_session_api api;
static int admit(void *context, const struct si_child_selection *selection) {
    (void)context;
    (void)selection;
    return 0;
}
static int cancel(void *context, const struct si_callback_source *source) {
    (void)context;
    (void)source;
    return 0;
}
static int drained(void *context) {
    (void)context;
    return 0;
}
void *si_binding_fixture(unsigned *size) {
    memset(&api, 0, sizeof(api));
    api.admit = admit;
    api.cancel_producers = cancel;
    api.producers_drained = drained;
    api.context = &api;
    *size = sizeof(api);
    return &api;
}
/* Compile-time field access proves native binding without Python struct layout. */
int si_binding_check(void *controller) {
    unsigned char *c = controller;
    return api.admit == admit && api.cancel_producers == cancel &&
           api.producers_drained == drained && api.context == &api && api.factory == c + 0x728 &&
           api.original_listener == c + 0x30 && api.original_reply == c + 0xcc8 &&
           api.original_slot == (void *)(c + 0x58) && api.borrowed_slot == (void *)(c + 0xccc) &&
           (uintptr_t)api.registration.construct == 0x1679cc &&
           (uintptr_t)api.registration.release == 0x167fbc &&
           (uintptr_t)api.registration.connect == 0x409e4f4;
}
