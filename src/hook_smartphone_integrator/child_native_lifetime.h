#ifndef SI_CHILD_NATIVE_LIFETIME_H
#define SI_CHILD_NATIVE_LIFETIME_H
#include <pthread.h>

/* P5092 ProxyTracked and SvcTracked use the same six-slot Lifecycle vtable.
 * Two prefix words are preserved for the C++ ABI. Each owned native object
 * gets a private copy; only final deleting destructor slot1 is replaced. */
enum {
    SI_CHILD_NATIVE_LIFETIME_PROXY,
    SI_CHILD_NATIVE_LIFETIME_SERVICE,
    SI_CHILD_NATIVE_LIFETIME_OBJECTS,
    SI_CHILD_NATIVE_LIFETIME_PREFIX = 2,
    SI_CHILD_NATIVE_LIFETIME_SLOTS = 6,
    SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT = 1,
    SI_CHILD_NATIVE_LIFETIME_VTABLE_WORDS =
        SI_CHILD_NATIVE_LIFETIME_PREFIX + SI_CHILD_NATIVE_LIFETIME_SLOTS,
    /* Internal admission budget, unrelated to COMM protocol limits. */
    SI_CHILD_NATIVE_LIFETIME_LIMIT = 16
};
struct si_child_native_lifetime {
    pthread_t event_thread;
    void *objects[SI_CHILD_NATIVE_LIFETIME_OBJECTS];
    const void *original[SI_CHILD_NATIVE_LIFETIME_OBJECTS];
    void *vtable[SI_CHILD_NATIVE_LIFETIME_OBJECTS][SI_CHILD_NATIVE_LIFETIME_VTABLE_WORDS];
    int (*wake)(void *);
    void *wake_context;
    unsigned attached, deleting, closed, fault;
};
/* A source must live until both native final deleting destructors return.
 * Caller pins a strong native registration reference through attach so no
 * destructor can race vtable installation. Expected vtables come from the
 * verified native SI/COMM tables (including SI's weak vtable copies); this
 * adapter does not bypass their ABI/hash gate.
 * Wake/context have process lifetime and remain valid after source disposal.
 * The wake adapter records failures in the owner's separate queue barrier;
 * wake failure does not change the fact of completed native destruction.
 * No native unregister/refcount operation or ownership release is performed. */
int si_child_native_lifetime_init(struct si_child_native_lifetime *, int (*wake)(void *), void *);
int si_child_native_lifetime_attach(struct si_child_native_lifetime *, void *proxy, void *service,
                                    const void *proxy_vtable, const void *service_vtable);
/* SI-only. Closed is actual destructor completion, not isDead/unregister or
 * an elapsed delay. It is additional to the producer/owned/SI AO queue barrier. */
int si_child_native_lifetime_closed(struct si_child_native_lifetime *);
/* SI-only, after closed and all private queued references have retired. Allows
 * caller disposal; never detaches private vtables from still-live objects. */
int si_child_native_lifetime_dispose(struct si_child_native_lifetime *);
#endif
