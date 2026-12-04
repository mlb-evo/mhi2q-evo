/* Uninstalled fixture for saved COMM final-release/vtable ABI execution. */
#include "../src/hook_smartphone_integrator/child_native_lifetime.h"
static struct si_child_native_lifetime source;
static unsigned wakes;
static int wake(void *context) {
    (void)context;
    wakes++;
    return 1;
}
int si_native_lifetime_arm_bind(void *proxy, void *service, const void *proxy_vtable,
                                const void *service_vtable) {
    return si_child_native_lifetime_init(&source, wake, NULL) &&
           si_child_native_lifetime_attach(&source, proxy, service, proxy_vtable, service_vtable);
}
int si_native_lifetime_arm_closed(void) {
    return si_child_native_lifetime_closed(&source);
}
int si_native_lifetime_arm_dispose(void) {
    return si_child_native_lifetime_dispose(&source);
}
unsigned si_native_lifetime_arm_wakes(void) {
    return wakes;
}
