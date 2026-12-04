#include "child_native_lifetime.h"
#include "../common/async_log.h"
#include <string.h>

static pthread_mutex_t registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct si_child_native_lifetime *registry[SI_CHILD_NATIVE_LIFETIME_LIMIT];
static unsigned registry_fault;
enum { CLOSED_ALL = (1u << SI_CHILD_NATIVE_LIFETIME_OBJECTS) - 1u };

static void deleted(void *object, unsigned kind) {
    struct si_child_native_lifetime *source = NULL;
    void (*original)(void *) = NULL;
    int (*wake)(void *) = NULL;
    void *wake_context = NULL;
    const unsigned mask = 1u << kind;
    pthread_mutex_lock(&registry_mutex);
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_LIMIT; ++i)
        if (registry[i] && registry[i]->objects[kind] == object) {
            source = registry[i];
            break;
        }
    if (!source || (source->deleting | source->closed) & mask) {
        registry_fault = 1;
        pthread_mutex_unlock(&registry_mutex);
        cp_log_puts("[si-child] native closure source mismatch; retaining ownership\n");
        return;
    }
    source->deleting |= mask;
    memcpy(&original,
           (const unsigned char *)source->original[kind] +
               SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT * sizeof(void *),
           sizeof(original));
    pthread_mutex_unlock(&registry_mutex);
    /* This can release the other tracked object recursively. Never hold the
     * registry lock across native code, and never read object after this call. */
    original(object);
    pthread_mutex_lock(&registry_mutex);
    source->deleting &= ~mask;
    source->closed |= mask;
    wake = source->wake;
    wake_context = source->wake_context;
    pthread_mutex_unlock(&registry_mutex);
    /* Last source access was above: SI may dispose it as soon as closed is
     * visible. Only copied process-lifetime wake state is touched afterwards. */
    if (!wake(wake_context)) {
        /* Closure remains true: native destruction already completed. The
         * process-lifetime wake adapter records its own scheduler/queue fault;
         * that separate barrier must fail rather than revoking this fact. */
        cp_log_puts("[si-child] native closure wake failed\n");
    }
}
static void delete_proxy(void *object) {
    deleted(object, SI_CHILD_NATIVE_LIFETIME_PROXY);
}
static void delete_service(void *object) {
    deleted(object, SI_CHILD_NATIVE_LIFETIME_SERVICE);
}
static int on_si(const struct si_child_native_lifetime *source) {
    return source && pthread_equal(source->event_thread, pthread_self());
}
int si_child_native_lifetime_init(struct si_child_native_lifetime *source, int (*wake)(void *),
                                  void *context) {
    if (!source || !wake)
        return 0;
    pthread_mutex_lock(&registry_mutex);
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_LIMIT; ++i)
        if (registry[i] == source) {
            pthread_mutex_unlock(&registry_mutex);
            return 0;
        }
    memset(source, 0, sizeof(*source));
    source->event_thread = pthread_self();
    source->wake = wake;
    source->wake_context = context;
    pthread_mutex_unlock(&registry_mutex);
    return 1;
}
int si_child_native_lifetime_attach(struct si_child_native_lifetime *source, void *proxy,
                                    void *service, const void *proxy_vtable,
                                    const void *service_vtable) {
    void *objects[] = {proxy, service};
    const void *expected[] = {proxy_vtable, service_vtable};
    unsigned free_slot = SI_CHILD_NATIVE_LIFETIME_LIMIT;
    if (!on_si(source) || source->attached || !proxy || !service || proxy == service ||
        !proxy_vtable || !service_vtable)
        return 0;
    pthread_mutex_lock(&registry_mutex);
    if (registry_fault)
        goto failed;
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_LIMIT; ++i) {
        if (!registry[i]) {
            free_slot = i;
            continue;
        }
        if (registry[i] == source)
            goto failed;
        for (unsigned a = 0; a < SI_CHILD_NATIVE_LIFETIME_OBJECTS; ++a)
            for (unsigned b = 0; b < SI_CHILD_NATIVE_LIFETIME_OBJECTS; ++b)
                if (registry[i]->objects[a] == objects[b])
                    goto failed;
    }
    if (free_slot == SI_CHILD_NATIVE_LIFETIME_LIMIT)
        goto failed;
    /* Complete both checks/copies before changing either native object. */
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_OBJECTS; ++i) {
        const void *actual;
        void (*destructor)(void *);
        memcpy(&actual, objects[i], sizeof(actual));
        if (actual != expected[i])
            goto failed;
        memcpy(&destructor,
               (const unsigned char *)actual +
                   SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT * sizeof(void *),
               sizeof(destructor));
        if (!destructor)
            goto failed;
        memcpy(source->vtable[i],
               (const unsigned char *)actual - SI_CHILD_NATIVE_LIFETIME_PREFIX * sizeof(void *),
               sizeof(source->vtable[i]));
    }
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_OBJECTS; ++i) {
        source->objects[i] = objects[i];
        source->original[i] = expected[i];
        source->vtable[i][SI_CHILD_NATIVE_LIFETIME_PREFIX + SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT] =
            i == SI_CHILD_NATIVE_LIFETIME_PROXY ? (void *)delete_proxy : (void *)delete_service;
    }
    source->attached = 1;
    registry[free_slot] = source;
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_OBJECTS; ++i) {
        void *vtable = &source->vtable[i][SI_CHILD_NATIVE_LIFETIME_PREFIX];
        memcpy(objects[i], &vtable, sizeof(vtable));
    }
    pthread_mutex_unlock(&registry_mutex);
    return 1;
failed:
    pthread_mutex_unlock(&registry_mutex);
    return 0;
}
int si_child_native_lifetime_closed(struct si_child_native_lifetime *source) {
    if (!on_si(source))
        return 0;
    pthread_mutex_lock(&registry_mutex);
    int closed = source->attached && source->closed == CLOSED_ALL && !source->deleting &&
                 !source->fault && !registry_fault;
    pthread_mutex_unlock(&registry_mutex);
    return closed;
}
int si_child_native_lifetime_dispose(struct si_child_native_lifetime *source) {
    if (!on_si(source))
        return 0;
    pthread_mutex_lock(&registry_mutex);
    int closed = source->attached && source->closed == CLOSED_ALL && !source->deleting &&
                 !source->fault && !registry_fault;
    if (closed) {
        for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_LIMIT; ++i)
            if (registry[i] == source)
                registry[i] = NULL;
        source->attached = 0;
    }
    pthread_mutex_unlock(&registry_mutex);
    return closed;
}
