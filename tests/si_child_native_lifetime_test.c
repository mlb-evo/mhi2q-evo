#include "../src/hook_smartphone_integrator/child_native_lifetime.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct native_object {
    const void *vtable;
    struct si_child_native_lifetime *source;
    unsigned kind;
};
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static unsigned entered, release_native, releases, wakes, wake_failure;
static void native_delete(void *opaque) {
    struct native_object *object = opaque;
    pthread_mutex_lock(&mutex);
    entered |= 1u << object->kind;
    pthread_cond_broadcast(&condition);
    while (object->kind == SI_CHILD_NATIVE_LIFETIME_PROXY && !release_native)
        pthread_cond_wait(&condition, &mutex);
    releases++;
    pthread_mutex_unlock(&mutex);
    free(object);
}
static void untouched(void *self) {
    assert(self);
}
static const void *native_vtable[] = {NULL,      NULL,      untouched, native_delete,
                                      untouched, untouched, untouched, untouched};
static int wake(void *context) {
    assert(context == &wakes);
    pthread_mutex_lock(&mutex);
    wakes++;
    int ok = !wake_failure;
    pthread_mutex_unlock(&mutex);
    return ok;
}
static struct native_object *object(struct si_child_native_lifetime *source, unsigned kind) {
    struct native_object *o = malloc(sizeof(*o));
    assert(o);
    o->vtable = native_vtable + 2;
    o->source = source;
    o->kind = kind;
    return o;
}
static void invoke(void *object, unsigned slot) {
    void (*call)(void *);
    const void *vtable;
    memcpy(&vtable, object, sizeof(vtable));
    memcpy(&call, (const unsigned char *)vtable + slot * sizeof(void *), sizeof(call));
    call(object);
}
static void *foreign_delete(void *opaque) {
    struct native_object *object = opaque;
    assert(!si_child_native_lifetime_closed(object->source));
    assert(!si_child_native_lifetime_dispose(object->source));
    invoke(object, SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT);
    return NULL;
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "native-lifetime-test"));
    struct si_child_native_lifetime source;
    assert(si_child_native_lifetime_init(&source, wake, &wakes));
    struct native_object *proxy = object(&source, SI_CHILD_NATIVE_LIFETIME_PROXY);
    struct native_object *service = object(&source, SI_CHILD_NATIVE_LIFETIME_SERVICE);
    assert(!si_child_native_lifetime_attach(&source, proxy, service, native_vtable + 2,
                                            native_vtable + 3));
    assert(proxy->vtable == native_vtable + 2 && service->vtable == native_vtable + 2);
    assert(si_child_native_lifetime_attach(&source, proxy, service, native_vtable + 2,
                                           native_vtable + 2));
    assert(!si_child_native_lifetime_init(&source, wake, &wakes));
    assert(!si_child_native_lifetime_dispose(&source));
    for (unsigned i = 0; i < SI_CHILD_NATIVE_LIFETIME_VTABLE_WORDS; ++i) {
        if (i == SI_CHILD_NATIVE_LIFETIME_PREFIX + SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT)
            continue;
        assert(source.vtable[0][i] == native_vtable[i]);
        assert(source.vtable[1][i] == native_vtable[i]);
    }
    invoke(service, SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT);
    assert(releases == 1 && wakes == 1);
    assert(!si_child_native_lifetime_closed(&source));
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, foreign_delete, proxy));
    pthread_mutex_lock(&mutex);
    while (!(entered & (1u << SI_CHILD_NATIVE_LIFETIME_PROXY)))
        pthread_cond_wait(&condition, &mutex);
    pthread_mutex_unlock(&mutex);
    assert(!si_child_native_lifetime_closed(&source));
    assert(!si_child_native_lifetime_dispose(&source));
    pthread_mutex_lock(&mutex);
    release_native = 1;
    pthread_cond_broadcast(&condition);
    pthread_mutex_unlock(&mutex);
    pthread_join(thread, NULL);
    assert(releases == 2 && wakes == 2);
    assert(si_child_native_lifetime_closed(&source));
    assert(si_child_native_lifetime_dispose(&source));
    assert(!si_child_native_lifetime_dispose(&source));
    /* Fresh source can reuse the storage only after complete native disposal.
     * Queue/wake failure is separate from truthful destructor completion. */
    assert(si_child_native_lifetime_init(&source, wake, &wakes));
    proxy = object(&source, SI_CHILD_NATIVE_LIFETIME_PROXY);
    service = object(&source, SI_CHILD_NATIVE_LIFETIME_SERVICE);
    assert(si_child_native_lifetime_attach(&source, proxy, service, native_vtable + 2,
                                           native_vtable + 2));
    wake_failure = 1;
    invoke(proxy, SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT);
    invoke(service, SI_CHILD_NATIVE_LIFETIME_DELETE_SLOT);
    assert(si_child_native_lifetime_closed(&source));
    assert(si_child_native_lifetime_dispose(&source));
    cp_log_stop();
    return 0;
}
