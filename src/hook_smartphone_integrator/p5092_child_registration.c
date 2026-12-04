#include "p5092_child_registration.h"
#include "../common/smartphone_app_protocol.h"
#include "native_owner.h"
#include <stdint.h>
#include <string.h>
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include <dlfcn.h>
enum {
    SI_REGISTRY_CONTROLLER_OFFSET = 0x30,
    SI_REGISTRY_ENTRIES_OFFSET = 0x28,
    SI_REGISTRY_CARPLAY_OFFSET = SI_REGISTRY_ENTRIES_OFFSET +
        SI_OWNER_APP_CARPLAY * sizeof(uint32_t),
    SI_REGISTRY_FACTORY_OFFSET = 0x728,
    SI_REGISTRY_REPLY_OFFSET = 0xcc8,
    SI_REGISTRY_BORROWED_OFFSET = SI_REGISTRY_REPLY_OFFSET + sizeof(uint32_t),
    SI_REGISTRY_TYPED_VTABLE = 0x1c0e28 + 2 * sizeof(uint32_t),
    SI_REGISTRY_SERVICE_VTABLE = 0x1c0248 + 2 * sizeof(uint32_t),
    SI_REGISTRY_CONSTRUCT = 0x1679cc,
    SI_REGISTRY_RELEASE = 0x167fbc,
    SI_REGISTRY_COMM_PROXY_COPY = 0x9d388,
    SI_REGISTRY_COMM_PROXY_DEFAULT = 0x9d2fc,
    SI_REGISTRY_COMM_PROXY_DESTROY = 0x9e470,
    SI_REGISTRY_COMM_PROXY_DISCONNECT = 0x9d4e8,
    SI_REGISTRY_COMM_PROXY_CONNECT = 0x9e4f4,
    SI_REGISTRY_COMM_ASSIGN = 0xa4c78,
    SI_REGISTRY_COMM_UNREGISTER = 0xa4a68,
    SI_REGISTRY_COMM_PROXY_VTABLE = 0xc72e8 + 2 * sizeof(uint32_t)
};
static uint32_t word(const void *object, unsigned offset) {
    uint32_t value;
    memcpy(&value, (const unsigned char *)object + offset, sizeof(value));
    return value;
}
static void *pointer(const void *object, unsigned offset) {
    return (void *)(uintptr_t)word(object, offset);
}
static void *method(void *library, const char *name, uintptr_t base, uintptr_t offset) {
    void *symbol = dlsym(library, name);
    return (uintptr_t)symbol == base + offset ? symbol : NULL;
}
#endif
int si_p5092_child_registration_bind_diagnostic(struct si_child_session_api *out, void *controller,
                                                void *comm, const char **failure_stage) {
    if (failure_stage)
        *failure_stage = "registry_arguments";
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    if (!out || !controller || !comm || !out->admit || !out->cancel_producers ||
        !out->producers_drained)
        return 0;
    struct si_child_session_api api = *out;
    uintptr_t copy = (uintptr_t)dlsym(comm, "_ZN4comm5ProxyC1ERKS0_");
    if (copy < SI_REGISTRY_COMM_PROXY_COPY) {
        if (failure_stage)
            *failure_stage = "registry_copy_symbol";
        return 0;
    }
    uintptr_t base = copy - SI_REGISTRY_COMM_PROXY_COPY;
    api.copy.copy_proxy = (void (*)(void *, const void *))copy;
    api.copy.empty_proxy =
        (void (*)(void *))method(comm, "_ZN4comm5ProxyC1Ev", base, SI_REGISTRY_COMM_PROXY_DEFAULT);
    api.copy.assign_reference = (void (*)(void *, const void *))method(
        comm, "_ZN4comm20TrackedReferenceBaseaSERKS0_", base, SI_REGISTRY_COMM_ASSIGN);
    api.copy.destroy_proxy =
        (void (*)(void *))method(comm, "_ZN4comm5ProxyD1Ev", base, SI_REGISTRY_COMM_PROXY_DESTROY);
    api.registration.construct =
        (void (*)(void *, uint32_t, void *, const void *, void *))SI_REGISTRY_CONSTRUCT;
    api.registration.release = (void (*)(void *))SI_REGISTRY_RELEASE;
    api.registration.disconnect = (void (*)(void *))method(comm, "_ZN4comm5Proxy10disconnectEv",
                                                           base, SI_REGISTRY_COMM_PROXY_DISCONNECT);
    api.registration.connect = (int (*)(void *))method(comm, "_ZN4comm5Proxy7connectEv", base,
                                                       SI_REGISTRY_COMM_PROXY_CONNECT);
    api.registration.unregister_service =
        (void (*)(void *))method(comm, "_ZNK4comm19ServiceRegistration17unregisterServiceEv", base,
                                 SI_REGISTRY_COMM_UNREGISTER);
    void *proxy_table = method(comm, "_ZTVN4comm12ProxyTrackedE", base,
                               SI_REGISTRY_COMM_PROXY_VTABLE - 2 * sizeof(uint32_t));
    api.registration.proxy_vtable =
        proxy_table ? (unsigned char *)proxy_table + 2 * sizeof(uint32_t) : NULL;
    api.registration.service_vtable = (const void *)SI_REGISTRY_SERVICE_VTABLE;
    api.factory = (unsigned char *)controller + SI_REGISTRY_FACTORY_OFFSET;
    api.original_listener = (unsigned char *)controller + SI_REGISTRY_CONTROLLER_OFFSET;
    api.original_reply = (unsigned char *)controller + SI_REGISTRY_REPLY_OFFSET;
    api.original_slot = (uint32_t *)((unsigned char *)controller + SI_REGISTRY_CONTROLLER_OFFSET +
                                     SI_REGISTRY_CARPLAY_OFFSET);
    api.borrowed_slot = (uint32_t *)((unsigned char *)controller + SI_REGISTRY_BORROWED_OFFSET);
    const char *failure = !api.copy.empty_proxy                  ? "registry_empty_symbol"
                          : !api.copy.assign_reference           ? "registry_assign_symbol"
                          : !api.copy.destroy_proxy              ? "registry_destroy_symbol"
                          : !api.registration.disconnect         ? "registry_disconnect_symbol"
                          : !api.registration.connect            ? "registry_connect_symbol"
                          : !api.registration.unregister_service ? "registry_unregister_symbol"
                          : !proxy_table                         ? "registry_proxy_vtable_symbol"
                          : !word(api.factory, 0)                ? "registry_factory_missing"
                          : !word(api.factory, sizeof(uint32_t))
                              ? "registry_factory_reference_missing"
                          : !*api.original_slot ? "registry_original_missing"
                          : (*api.borrowed_slot && *api.borrowed_slot != *api.original_slot)
                              ? "registry_foreign_borrowed"
                              : NULL;
    if (failure) {
        if (failure_stage)
            *failure_stage = failure;
        return 0;
    }
    const void *outer = (const void *)(uintptr_t)*api.original_slot;
    const void *proxy = pointer(outer, SI_REGISTRATION_PROXY_OFFSET);
    const void *service =
        proxy ? pointer(proxy, SI_REGISTRATION_PROXY_REPLY_OFFSET + SI_REGISTRATION_PROXY_OFFSET)
              : NULL;
    failure = !proxy                                                   ? "registry_proxy_missing"
              : !service                                               ? "registry_reply_missing"
              : word(outer, 0) != SI_REGISTRY_TYPED_VTABLE             ? "registry_outer_vtable"
              : pointer(proxy, 0) != api.registration.proxy_vtable     ? "registry_proxy_vtable"
              : pointer(service, 0) != api.registration.service_vtable ? "registry_reply_vtable"
              : word(proxy, SI_REGISTRATION_PROXY_INSTANCE_OFFSET) != CP_SMARTPHONE_SERVICE_INSTANCE
                  ? "registry_service_instance"
              : pointer(proxy, SI_REGISTRATION_PROXY_LISTENER_OFFSET) != api.original_listener
                  ? "registry_listener"
              : pointer(service, SI_REGISTRATION_SERVICE_IMPL_OFFSET) != api.original_reply
                  ? "registry_reply_implementation"
                  : NULL;
    if (failure) {
        if (failure_stage)
            *failure_stage = failure;
        return 0;
    }
    *out = api;
    if (failure_stage)
        *failure_stage = NULL;
    return 1;
#else
    (void)out;
    (void)controller;
    (void)comm;
    if (failure_stage)
        *failure_stage = "registry_unsupported_platform";
    return 0;
#endif
}

int si_p5092_child_registration_bind(struct si_child_session_api *out, void *controller,
                                     void *comm) {
    return si_p5092_child_registration_bind_diagnostic(out, controller, comm, NULL);
}
