#ifndef SI_CHILD_REGISTRATION_H
#define SI_CHILD_REGISTRATION_H
#include "child_reply.h"
#include "child_native_lifetime.h"
#include "native_queue.h"

/* P5092 generated Proxy/ServiceRegistration ABI. Runtime must fingerprint the
 * native functions/tables before supplying this process-local API. Not IPC. */
enum {
    SI_REGISTRATION_NATIVE_WORDS = 3,
    SI_REGISTRATION_PROXY_OFFSET = 4,
    SI_REGISTRATION_PROXY_INSTANCE_OFFSET = 0x30,
    SI_REGISTRATION_REPLY_INSTANCE_OFFSET = 0x30, /* Mutable COMM identity. */
    SI_REGISTRATION_PROXY_LISTENER_OFFSET = 0x18,
    SI_REGISTRATION_PROXY_REPLY_OFFSET = 0x6c,
    SI_REGISTRATION_SERVICE_IMPL_OFFSET = 0x48
};
/* Stock registry accepts zero from Proxy::connect; readiness is asynchronous. */
enum { SI_REGISTRATION_CONNECT_OK = 0 };
struct si_child_registration_api {
    void (*construct)(void *, uint32_t, void *, const void *, void *);
    void (*unregister_service)(void *);
    void (*disconnect)(void *);
    void (*release)(void *);
    const void *proxy_vtable, *service_vtable;
    int (*connect)(void *);
};
enum si_child_registration_phase {
    SI_REGISTRATION_EMPTY,
    SI_REGISTRATION_CONSTRUCTING,
    SI_REGISTRATION_OPEN,
    SI_REGISTRATION_RETIRING,
    SI_REGISTRATION_CLOSED,
    SI_REGISTRATION_DISPOSED
};
struct si_child_registration {
    struct si_child_reply reply;
    struct si_child_native_lifetime lifetime;
    struct si_native_scheduler *scheduler;
    struct si_callback_gate *gate;
    struct si_child_registration_api native;
    uint32_t wrapper[SI_REGISTRATION_NATIVE_WORDS];
    uint32_t *borrowed_slot, *original_slot;
    void *original_wrapper;
    void *proxy, *service;
    uint64_t fence, restore_fence;
    uint32_t original_vtable;
    unsigned restore_started, restore_connect_started;
    enum si_child_registration_phase phase;
    unsigned fault, released, private_reply;
};
/* Fresh zeroed storage, SI only, after the original CarPlay registration has
 * actually retired and its callbacks/queue drained. The global registry must
 * not own this private wrapper. Slot is only CSmartphoneAppWrapper's borrowed
 * proxy field: it must be empty, and is never overwritten if it changes.
 * Object stays alive on failure after construction; never free speculatively.
 * Native layout is ARM32 only. Factory is the actual retained native SharedPtr. */
int si_child_registration_open(struct si_child_registration *, struct si_callback_gate *,
                               struct si_native_scheduler *, const struct si_callback_source *,
                               uint64_t serial, const struct si_child_registration_api *,
                               const void *factory, uint32_t *borrowed_slot);
struct si_original_registration_api {
    void (*copy_proxy)(void *, const void *);
    void (*empty_proxy)(void *);
    void (*assign_reference)(void *, const void *);
    void (*destroy_proxy)(void *);
};
/* SI only under SI_CHILD guard, without a managed process source. Transfers
 * the original CarPlay reference to an actual native Proxy copy. Leaves the
 * registry's outer object present, but assigns it an empty reference through
 * native C++ methods: removing that slot would truncate the stock registry's
 * contiguous scan and break other apps. Release in native must be Proxy D1 for
 * this copied generic wrapper. Expected listener/reply are actual SI objects.
 * Caller proves idle native process/context before this destructive operation.
 * Other registrations and their references are never modified. */
int si_child_registration_adopt_original(struct si_child_registration *, struct si_callback_gate *,
                                         struct si_native_scheduler *, uint32_t *original_slot,
                                         uint32_t *borrowed_slot,
                                         const struct si_child_registration_api *,
                                         const struct si_original_registration_api *,
                                         const void *listener, const void *reply);
/* SI only, idempotent. Retire callbacks, withdraw our borrowed slot, unregister
 * reply service, disconnect proxy, release our strong reference, in that order. */
int si_child_registration_retire(struct si_child_registration *);
/* SI only: both actual D0 returns + private reply quiescence precede the
 * independent controller fence. Does not substitute for child timer/process
 * retirement. Caller must still check callback_gate_child_drained. */
int si_child_registration_poll(struct si_child_registration *);
/* After poll and private gate/source drain. The process-lifetime validator
 * router must no longer select this object before caller frees its storage. */
int si_child_registration_dispose(struct si_child_registration *);
/* Original-only, after dispose and child producer/queue drain. Reconstructs the
 * same typed wrapper in its retained registry slot via actual native D1/C1,
 * then fences generated controller notifications under SI_CHILD guard. A
 * disconnected proxy is normal when the former manager process is gone.
 * The typed API differs from native.release used for the copied generic Proxy.
 * Repeated calls poll, never construct another registration. */
int si_child_registration_restore_original(struct si_child_registration *,
                                           const struct si_child_registration_api *typed,
                                           const void *factory, void *listener, void *reply);
#endif
