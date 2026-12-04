/* P5092 ARM32 typed provider. Host builds deliberately cannot claim SI readiness. */
#define _POSIX_C_SOURCE 200809L
#include "carplay_manager.h"
#include "agent_owner.h"
#include "../common/async_log.h"
#include <string.h>
#ifdef __QNXNTO__
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/dispatch.h>
#include <time.h>
#include <unistd.h>
enum {
    CM_VTABLE_PREFIX = 2,
    CM_REG_LIFECYCLE_WORDS = 10,
    CM_FACTORY_AO_SLOT = 4,
    CM_STYLE_TYPED = 0,
    CM_TRACKED_REFERENCES = 2,
    CM_AGENT_BYTES = 4096,
    CM_PROXY_STYLE_OFFSET = 4,
    CM_PROXY_IMPLEMENTATIONS_OFFSET = 0x48,
    CM_PROXY_STYLE_COUNT = 2,
    CM_REPLY_STATE_SLOT = CP_SMARTPHONE_REPLY_STATE_SLOT,
    CM_REPLY_WATCHDOG_SLOT = CP_SMARTPHONE_REPLY_WATCHDOG_SLOT,
    CM_REPLY_FLUSH_SLOT = CP_SMARTPHONE_REPLY_FLUSH_SLOT,
    CM_EVENT_DRAIN_MS = 500,
    CM_SERVICE_INSTANCE = CP_SMARTPHONE_SERVICE_INSTANCE,
    CM_AGENT_STARTED = 0,
    CM_LIFECYCLE_INITIAL = 0,
    CM_NODE_BYTES = 3
};
#define CM_CRC_POLYNOMIAL 0xedb88320u
struct cm_shared {
    void *control, *pointer, *owner;
};
struct cm_uuid {
    unsigned words[5];
};
struct cm_instance {
    struct cm_uuid family;
    unsigned index;
};
struct cm_proxy {
    void **vtable;
    void *tracked;
    void **lifecycle;
};
struct cm_svc {
    unsigned lifecycle[7];
    struct cm_instance instance;
    struct cm_uuid *interface_key;
    const char *name;
    unsigned style, references;
    void *core, *implementation;
    struct cm_shared factory;
    struct cm_uuid owned_key;
};
struct cm_registration {
    void **vtable;
    struct cm_svc *tracked;
    void **lifecycle;
};
struct cm_bluetooth;
struct cm_native;
struct cm_adapter {
    void **vtable;
    struct cm_native *native;
};
struct cm_native {
    struct cm_manager *manager;
    struct cm_bluetooth *bluetooth;
    struct cm_adapter adapter, starter;
    struct cm_proxy peer;
    struct cm_shared context, factory, ao;
    struct cm_registration registration;
    void *agent;
    unsigned char osal[1];
    name_attach_t *owner;
    int constructed, registered, pending, borrowed;
    void (*proxy_copy)(void *, const void *);
    void (*proxy_destroy)(void *);
    void (*shared_copy)(void *, const void *);
    void (*shared_destroy)(void *);
    void (*shared_init)(void *, void *, void (*)(void *, void *), void *);
    void (*enqueue)(void *, const void *);
    void (*shutdown)(void *);
    void (*agent_destroy)(void *);
    void (*unregister_service)(const void *);
    void (*registration_destroy)(void *);
};
struct cm_state_event {
    void **vtable;
    struct cm_native *native;
    struct cm_proxy peer;
    unsigned epoch;
    enum cm_service_state state;
};
typedef char cm_svc_size[(sizeof(struct cm_svc) == 0x6c) ? 1 : -1];
typedef char cm_shared_size[(sizeof(struct cm_shared) == 12) ? 1 : -1];
typedef char cm_proxy_size[(sizeof(struct cm_proxy) == 12) ? 1 : -1];
static void *symbol(const char *name) {
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p)
        cp_log_printf("carplay_manager=missing_symbol name=%s\n", name);
    return p;
}
static int fingerprint(const char *path, size_t size, uint32_t crc) {
    unsigned char bytes[4096];
    size_t total = 0, count;
    uint32_t actual = UINT32_MAX;
    FILE *f = fopen(path, "rb");
    if (!f) {
        cp_log_printf("carplay_manager=fingerprint_open_failed path=%s errno=%d\n", path, errno);
        return 0;
    }
    while ((count = fread(bytes, 1, sizeof(bytes), f))) {
        size_t i;
        total += count;
        for (i = 0; i < count; i++) {
            unsigned bit;
            actual ^= bytes[i];
            for (bit = 0; bit < 8; bit++)
                actual = (actual >> 1) ^ ((actual & 1u) ? CM_CRC_POLYNOMIAL : 0u);
        }
    }
    int ok = !ferror(f) && total == size && (actual ^ UINT32_MAX) == crc;
    fclose(f);
    if (!ok)
        cp_log_printf("carplay_manager=fingerprint_failed path=%s\n", path);
    return ok;
}
static struct cm_native *native(void *self) {
    return ((struct cm_adapter *)self)->native;
}
static void *reply(const struct cm_proxy *p) {
    if (!p->tracked)
        return NULL;
    unsigned style;
    memcpy(&style, (unsigned char *)p->tracked + CM_PROXY_STYLE_OFFSET, sizeof(style));
    if (style >= CM_PROXY_STYLE_COUNT)
        return NULL;
    return ((void **)((unsigned char *)p->tracked + CM_PROXY_IMPLEMENTATIONS_OFFSET))[style];
}
/* Caller holds manager.mutex. Retain owned native references until shutdown,
 * but make a cancelled context immediately ineligible for another setup. */
static void revoke_session_locked(struct cm_manager *m) {
    m->initialized = m->session_ready = m->setup = 0;
}
static void keep_peer(struct cm_native *n, const struct cm_proxy *p) {
    if (!p || !p->tracked || n->peer.tracked == p->tracked)
        return;
    if (n->peer.tracked) {
        ++n->manager->epoch;
        n->manager->stop = 1;
        revoke_session_locked(n->manager);
        cp_log_puts("carplay_manager=unexpected_peer_replacement");
        return;
    }
    memset(&n->peer, 0, sizeof(n->peer));
    n->proxy_copy(&n->peer, p);
}
static uint64_t diagnostic_monotonic_ms(void) {
    struct timespec time;
    int saved_error = errno;
    int result = clock_gettime(CLOCK_MONOTONIC, &time);
    errno = saved_error;
    return result ? 0 : (uint64_t)time.tv_sec * 1000u + (unsigned)time.tv_nsec / 1000000u;
}
static void init_service(void *self, const struct cm_shared *context, const struct cm_proxy *p) {
    /* Log before dereferencing the native callback/context: a bad ABI access
     * must leave an entry marker, even if no return is possible. */
    cp_log_printf("carplay_manager=callback name=init stage=enter pid=%ld mono_ms=%llu "
                  "context_present=%u peer_present=%u\n",
                  (long)getpid(), (unsigned long long)diagnostic_monotonic_ms(), context != NULL,
                  p != NULL);
    struct cm_native *n = native(self);
    struct cm_manager *m = n->manager;
    pthread_mutex_lock(&m->mutex);
    ++m->epoch;
    m->initialized = 0;
    m->session_ready = 0;
    m->setup = m->setup_seen = m->cancel = m->connector = 0;
    if (n->context.control)
        n->shared_destroy(&n->context);
    memset(&n->context, 0, sizeof(n->context));
    keep_peer(n, p);
    if (context && context->pointer) {
        n->shared_copy(&n->context, context);
        memcpy(&m->connector, (unsigned char *)n->context.pointer + CM_DEVICE_CONNECTOR_OFFSET,
               sizeof(m->connector));
        m->initialized = m->connector == CM_CONNECTOR_OLD || m->connector == CM_CONNECTOR_NEW;
        if (m->session_bound && m->connector != m->session.connector)
            m->initialized = 0;
    }
    cp_log_printf("carplay_manager=init epoch=%u valid=%u connector=%u\n", m->epoch, m->initialized,
                  m->connector);
    pthread_mutex_unlock(&m->mutex);
    cp_log_printf("carplay_manager=callback name=init stage=leave pid=%ld mono_ms=%llu\n",
                  (long)getpid(), (unsigned long long)diagnostic_monotonic_ms());
}
static void setup(void *self, const struct cm_proxy *p) {
    cp_log_printf(
        "carplay_manager=callback name=setup stage=enter pid=%ld mono_ms=%llu peer_present=%u\n",
        (long)getpid(), (unsigned long long)diagnostic_monotonic_ms(), p != NULL);
    struct cm_native *n = native(self);
    struct cm_manager *m = n->manager;
    pthread_mutex_lock(&m->mutex);
    keep_peer(n, p);
    unsigned epoch = m->epoch;
    /* Legacy development target is explicitly USB-only. An actual WLAN
     * descriptor must never accidentally enter its USB supervisor. */
    int valid = m->initialized && !m->stop && !m->cancel && m->connector == CM_CONNECTOR_NEW &&
                (!m->session_bound || m->session.transport == CP_SESSION_USB ||
                 (m->session.transport == CP_SESSION_WLAN && m->wireless_core_bound));
    if (valid && !m->setup_seen) {
        m->setup = 1;
        m->setup_seen = 1;
    }
    unsigned queued = m->setup, initialized = m->initialized, stop = m->stop, cancel = m->cancel;
    pthread_mutex_unlock(&m->mutex);
    cp_log_printf("carplay_manager=callback name=setup stage=leave pid=%ld mono_ms=%llu epoch=%u "
                  "valid=%u queued=%u initialized=%u stop=%u cancel=%u\n",
                  (long)getpid(), (unsigned long long)diagnostic_monotonic_ms(), epoch, !!valid,
                  queued, initialized, stop, cancel);
    if (!valid) {
        cp_log_printf(
            "carplay_manager=setup_rejected epoch=%u reason=context_or_old_role_not_supported\n",
            epoch);
        cm_native_state(m, epoch, CM_SETUP_FAILED);
    }
}
static void teardown(void *self, int physical, const struct cm_proxy *p) {
    struct cm_native *n = native(self);
    struct cm_manager *m = n->manager;
    pthread_mutex_lock(&m->mutex);
    keep_peer(n, p);
    ++m->epoch;
    m->cancel = 1;
    revoke_session_locked(m);
    pthread_mutex_unlock(&m->mutex);
    cp_log_printf("carplay_manager=teardown physical=%d\n", !!physical);
}
static void watchdog(void *self, int16_t cookie, const struct cm_proxy *p) {
    struct cm_native *n = native(self);
    void *r = reply(p);
    if (r) {
        void (*call)(void *, int16_t, int) = (*(void ***)r)[CM_REPLY_WATCHDOG_SLOT];
        pthread_mutex_lock(&n->manager->mutex);
        int state = n->manager->stop ? CM_WATCHDOG_NOK : CM_WATCHDOG_OK;
        pthread_mutex_unlock(&n->manager->mutex);
        call(r, cookie, state);
    }
}
static void flush(void *self, const struct cm_proxy *p) {
    (void)self;
    void *r = reply(p);
    if (r) {
        void (*call)(void *, int) = (*(void ***)r)[CM_REPLY_FLUSH_SLOT];
        call(r, 1); /* This first-stage manager has no dirty persistent state. */
    }
}
static void persistence(void *self, int mode, const struct cm_proxy *p) {
    (void)self;
    (void)p;
    cp_log_printf("carplay_manager=persistence_mode mode=%d writes=none\n", mode);
}
static void connected(void *self, unsigned count, const struct cm_proxy *p) {
    struct cm_native *n = native(self);
    pthread_mutex_lock(&n->manager->mutex);
    if (count == 1)
        keep_peer(n, p);
    else {
        n->manager->stop = 1;
        revoke_session_locked(n->manager);
    }
    pthread_mutex_unlock(&n->manager->mutex);
}
static void disconnected(void *self, unsigned count, const struct cm_proxy *p) {
    struct cm_native *n = native(self);
    (void)count;
    (void)p;
    pthread_mutex_lock(&n->manager->mutex);
    ++n->manager->epoch;
    n->manager->stop = 1;
    revoke_session_locked(n->manager);
    if (n->peer.tracked)
        n->proxy_destroy(&n->peer);
    memset(&n->peer, 0, sizeof(n->peer));
    pthread_mutex_unlock(&n->manager->mutex);
}
static void noop(void *self) {
    (void)self;
}
static void *adapter_vtable[] = {
    (void *)init_service, (void *)setup,     (void *)teardown,     (void *)watchdog, (void *)flush,
    (void *)persistence,  (void *)connected, (void *)disconnected, (void *)noop,     (void *)noop};
static void startup(void *self, const int *event, const int *detail) {
    struct cm_manager *m = native(self)->manager;
    pthread_mutex_lock(&m->mutex);
    m->started = *event == CM_AGENT_STARTED;
    m->start_failed = *event != CM_AGENT_STARTED;
    pthread_cond_signal(&m->condition);
    pthread_mutex_unlock(&m->mutex);
    cp_log_printf("carplay_manager=agent_event event=%d detail=%d\n", *event, *detail);
}
static void *starter_vtable[] = {(void *)noop, (void *)noop, (void *)startup};
static void event_destroy(void *self) {
    (void)self;
}
static void event_delete(void *self) {
    struct cm_state_event *e = self;
    struct cm_manager *m = e->native->manager;
    e->native->proxy_destroy(&e->peer);
    pthread_mutex_lock(&m->mutex);
    --e->native->pending;
    pthread_cond_signal(&m->condition);
    pthread_mutex_unlock(&m->mutex);
    free(e);
}
static int event_run(void *self) {
    struct cm_state_event *e = self;
    struct cm_manager *m = e->native->manager;
    pthread_mutex_lock(&m->mutex);
    int valid = e->epoch == m->epoch && !m->stop &&
                (e->state != CM_SETUP_COMPLETED || m->session_ready) &&
                (e->state != CM_STARTED || m->wireless_core_bound ||
                 (m->wired_record_ready && m->session_ready && !m->cancel));
    pthread_mutex_unlock(&m->mutex);
    void *r = valid ? reply(&e->peer) : NULL;
    if (r) {
        void (*call)(void *, int) = (*(void ***)r)[CM_REPLY_STATE_SLOT];
        call(r, e->state);
    }
    return 1;
}
static int event_is_a(const void *self, const void *type) {
    (void)self;
    (void)type;
    return 0;
}
static void *event_vtable[] = {(void *)event_destroy, (void *)event_delete, (void *)event_run,
                               (void *)event_is_a};
static void release_event(void *p, void *owner) {
    (void)owner;
    event_delete(p);
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    struct cm_native *n = m->native;
    /* Each transport proves complete RECORD delivery before admitting STARTED. */
    if (!n || !n->registered) {
        return;
    }
    struct cm_state_event *e = calloc(1, sizeof(*e));
    if (!e)
        return;
    pthread_mutex_lock(&m->mutex);
    if (!n->peer.tracked || epoch != m->epoch || m->stop ||
        (state == CM_SETUP_COMPLETED && !m->session_ready) ||
        (state == CM_STARTED && !m->wireless_core_bound &&
         (!m->wired_record_ready || !m->session_ready || m->cancel))) {
        pthread_mutex_unlock(&m->mutex);
        free(e);
        return;
    }
    e->vtable = event_vtable;
    e->native = n;
    e->epoch = epoch;
    e->state = state;
    n->proxy_copy(&e->peer, &n->peer);
    ++n->pending;
    pthread_mutex_unlock(&m->mutex);
    struct cm_shared shared;
    n->shared_init(&shared, e, release_event, NULL);
    n->enqueue(n->ao.pointer, &shared);
    n->shared_destroy(&shared);
}
#include "bluetooth_native.h"
#define LOAD(member, name)                                                                         \
    do {                                                                                           \
        n->member = symbol(name);                                                                  \
        if (!n->member)                                                                            \
            return 0;                                                                              \
    } while (0)
static int native_open(struct cm_manager *m, void *shared_agent) {
    static const struct {
        const char *path;
        size_t size;
        uint32_t crc;
    } libs[] = {{"/eso/lib/libosal.so", 520192, 0xa783172cu},
                {"/eso/lib/libiplcommon.so", 303104, 0xa2131964u},
                {"/eso/lib/libutil.so", 954368, 0x062938d7u},
                {"/eso/lib/libcomm.so", 827392, 0x3b6f7104u},
                {"/eso/lib/factories/libasimmxsmartphoneappproxy.so", 57064, 0xfc3c8f4eu}};
    struct stat st;
    if (!m)
        return 0;
    pthread_mutex_lock(&m->mutex);
    if (m->native || m->stop) {
        pthread_mutex_unlock(&m->mutex);
        return 0;
    }
    struct cm_native *n = calloc(1, sizeof(*n));
    if (!n) {
        pthread_mutex_unlock(&m->mutex);
        return 0;
    }
    n->manager = m;
    m->native = n;
    n->borrowed = shared_agent != NULL;
    n->agent = shared_agent;
    pthread_mutex_unlock(&m->mutex);
    if (!n->borrowed) {
        n->owner = name_attach(NULL, CM_AGENT_OWNER_NAME, 0);
        if (!n->owner || !lstat(CM_AGENT_ENDPOINT, &st) || errno != ENOENT) {
            cp_log_printf("carplay_manager=agent_owner_rejected errno=%d\n", errno);
            return 0;
        }
    }
    if (!fingerprint(CM_FRAMEWORK, 25129, 0x0f6f2268u) ||
        (!n->borrowed && setenv("IPL_CONFIG_FILE_FRAMEWORK", CM_FRAMEWORK, 1)))
        return 0;
    unsigned i;
    for (i = 0; i < sizeof(libs) / sizeof(libs[0]); i++)
        if (!fingerprint(libs[i].path, libs[i].size, libs[i].crc))
            return 0;
    for (i = 0; i < sizeof(libs) / sizeof(libs[0]); i++)
        if (!dlopen(libs[i].path, RTLD_NOW | RTLD_GLOBAL)) {
            cp_log_printf("carplay_manager=dlopen_failed path=%s detail=%s\n", libs[i].path,
                          dlerror());
            return 0;
        }
    LOAD(proxy_copy, "_ZN4comm5ProxyC1ERKS0_");
    LOAD(proxy_destroy, "_ZN4comm5ProxyD1Ev");
    LOAD(shared_copy, "_ZN4util20SharedPtrDefaultBaseC1ERKS0_");
    LOAD(shared_destroy, "_ZN4util20SharedPtrDefaultBaseD1Ev");
    LOAD(shared_init, "_ZN4util20SharedPtrDefaultBaseC1EPvPFvS1_S1_ES1_");
    LOAD(enqueue, "_ZN4comm12ActiveObject5enqueERKN4util9SharedPtrINS_17ActiveObjectEventENS1_"
                  "20SharedPtrDefaultBaseEEE");
    LOAD(shutdown, "_ZN4comm5Agent8shutdownEv");
    LOAD(agent_destroy, "_ZN4comm5AgentD1Ev");
    LOAD(unregister_service, "_ZNK4comm19ServiceRegistration17unregisterServiceEv");
    LOAD(registration_destroy, "_ZN4comm19ServiceRegistrationD1Ev");
    void (*osal)(void *, int, int) = symbol("_ZN4osal4OsalC1Ebb");
    void (*util)(const char *, int, int, int, int) = symbol("_ZN4util4Util4initEPKcbbbb");
    void (*ctor)(void *, const void *, const void *, int) = symbol(
        "_ZN4comm5AgentC1ERKN3ipl12basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEES9_b");
    int (*start)(void *, void *, int) =
        symbol("_ZN4comm5Agent5startEPNS_25AgentStarterEventReceiverEb");
    void (*factory)(void *, void *, const char *, const char *) =
        symbol("_ZN4comm11AgentCommon29createSingleThreadedAOFactoryEPKcS2_");
    void (*life)(void *, int, void *) =
        symbol("_ZN4comm13LifecycleImplC1ENS_9Lifecycle5StateEPNS_17LifecycleListenerE");
    void (*uuid)(void *, unsigned, unsigned, unsigned, unsigned short, unsigned char, unsigned char,
                 unsigned char, unsigned char, unsigned char, unsigned char) =
        symbol("_ZN3ipl4UUIDC1Ejjjthhhhhh");
    void *(*allocate)(size_t) = symbol("_Znwj");
    int (*reg)(void *) = symbol("_ZN4comm19ServiceRegistration15registerServiceEv");
    int (*is_alive)(const void *) = symbol("_ZNK4comm19ServiceRegistration7isAliveEv");
    void **svt = symbol("_ZTVN4comm10SvcTrackedE"),
         **rvt = symbol("_ZTVN4comm19ServiceRegistrationE");
    if (!osal || !util || !ctor || !start || !factory || !life || !uuid || !allocate || !reg ||
        !is_alive || !svt || !rvt) {
        return 0;
    }
    if (!n->borrowed) {
        osal(n->osal, 0, 0);
        util(CM_AGENT, 0, 0, 0, 0);
        struct {
            unsigned capacity, length;
            const char *pointer;
        } name = {sizeof(CM_AGENT) - 1, sizeof(CM_AGENT) - 1, CM_AGENT},
          node = {CM_NODE_BYTES, CM_NODE_BYTES, "mmx"};
        n->agent = calloc(1, CM_AGENT_BYTES);
        if (!n->agent)
            return 0;
        n->starter.vtable = starter_vtable;
        n->starter.native = n;
        ctor(n->agent, &name, &node, 0);
        n->constructed = 1;
        start(n->agent, &n->starter, 0);
        struct timespec until;
        if (clock_gettime(CLOCK_REALTIME, &until))
            return 0;
        until.tv_sec += CM_START_TIMEOUT_SECONDS;
        pthread_mutex_lock(&m->mutex);
        while (!m->started && !m->start_failed)
            if (pthread_cond_timedwait(&m->condition, &m->mutex, &until))
                break;
        int ready = m->started && !m->start_failed;
        pthread_mutex_unlock(&m->mutex);
        if (!ready)
            return 0;
    }
    factory(&n->factory, n->agent, CM_SERVICE, CM_AGENT);
    if (!n->factory.pointer)
        return 0;
    struct cm_svc *svc = allocate(sizeof(*svc));
    if (!svc)
        return 0;
    memset(svc, 0, sizeof(*svc));
    life(svc, CM_LIFECYCLE_INITIAL, NULL);
    *(void **)svc = svt + CM_VTABLE_PREFIX;
    uuid(&svc->instance.family, CP_SMARTPHONE_SERVICE_FAMILY_FIELDS);
    svc->instance.index = CM_SERVICE_INSTANCE;
    uuid(&svc->owned_key, CP_SMARTPHONE_SERVICE_INTERFACE_FIELDS);
    svc->interface_key = &svc->owned_key;
    svc->name = CM_SERVICE;
    svc->style = CM_STYLE_TYPED;
    svc->references = CM_TRACKED_REFERENCES;
    n->adapter.vtable = adapter_vtable;
    n->adapter.native = n;
    svc->implementation = &n->adapter;
    n->shared_copy(&svc->factory, &n->factory);
    n->registration.vtable = rvt + CM_VTABLE_PREFIX;
    n->registration.lifecycle = rvt + CM_REG_LIFECYCLE_WORDS;
    n->registration.tracked = svc;
    void (*get_ao)(void *, void *, const void *) =
        (*(void ***)n->factory.pointer)[CM_FACTORY_AO_SLOT];
    get_ao(&n->ao, n->factory.pointer, &n->registration);
    if (!n->ao.pointer)
        return 0;
    int registration_result = reg(&n->registration);
    n->registered = 1;
    if (n->borrowed) {
        pthread_mutex_lock(&m->mutex);
        m->started = 1;
        pthread_cond_signal(&m->condition);
        pthread_mutex_unlock(&m->mutex);
    }
    cp_log_printf("carplay_manager=smartphone_service_registered instance=2 agent_borrowed=%d "
                  "native_result=%d native_alive=%d\n",
                  n->borrowed, registration_result, is_alive(&n->registration));
    return 1;
}
int cm_native_start(struct cm_manager *m) {
    return native_open(m, NULL);
}
int cm_native_attach(struct cm_manager *m, void *agent) {
    return agent && native_open(m, agent);
}
void cm_native_withdraw(struct cm_manager *m) {
    struct cm_native *n = m->native;
    if (!n)
        return;
    cm_native_bluetooth_release(m, 0);
    /* Give terminal replies a bounded delivery opportunity on the live AO. */
    struct timespec until;
    if (!clock_gettime(CLOCK_REALTIME, &until)) {
        until.tv_nsec += CM_EVENT_DRAIN_MS * 1000000L;
        if (until.tv_nsec >= 1000000000L) {
            until.tv_sec++;
            until.tv_nsec -= 1000000000L;
        }
        pthread_mutex_lock(&m->mutex);
        while (n->pending)
            if (pthread_cond_timedwait(&m->condition, &m->mutex, &until))
                break;
        pthread_mutex_unlock(&m->mutex);
    }
    bluetooth_withdraw(n);
    if (n->registered)
        n->unregister_service(&n->registration);
    n->registered = 0;
}
static int native_finish(struct cm_manager *m) {
    struct cm_native *n = m->native;
    if (!n)
        return 1;
    pthread_mutex_lock(&m->mutex);
    m->stop = 1;
    int pending = n->pending;
    pthread_mutex_unlock(&m->mutex);
    if (pending) {
        /* Owner keeps Agent, callbacks, provider and lock alive on failure.
         * Shutdown return alone never permits freeing a queued event context. */
        cp_log_printf("carplay_manager=shutdown_retained pending=%d borrowed=%d\n", pending,
                      n->borrowed);
        return 0;
    }
    bluetooth_finish(n);
    if (n->peer.tracked)
        n->proxy_destroy(&n->peer);
    if (n->context.control)
        n->shared_destroy(&n->context);
    if (n->registration.tracked)
        n->registration_destroy(&n->registration);
    if (n->ao.control)
        n->shared_destroy(&n->ao);
    if (n->factory.control)
        n->shared_destroy(&n->factory);
    if (n->constructed && !n->borrowed)
        n->agent_destroy(n->agent);
    if (!n->borrowed)
        free(n->agent);
    if (n->owner && name_detach(n->owner, 0) < 0) {
        cp_log_printf("carplay_manager=agent_owner_release_failed errno=%d retained_until_exit=1\n",
                      errno);
    }
    free(n);
    m->native = NULL;
    return 1;
}
int cm_native_detach(struct cm_manager *m) {
    struct cm_native *n = m->native;
    if (n && (!n->borrowed || n->registered))
        return 0;
    return native_finish(m);
}
void cm_native_stop(struct cm_manager *m) {
    struct cm_native *n = m->native;
    if (!n)
        return;
    cm_native_withdraw(m);
    if (n->borrowed) {
        cp_log_puts("carplay_manager=awaiting_shared_agent_shutdown");
        return;
    }
    if (n->constructed)
        n->shutdown(n->agent);
    (void)native_finish(m);
}
#else
int cm_native_bluetooth_request(struct cm_manager *m, unsigned epoch, const char *address) {
    (void)m;
    (void)epoch;
    (void)address;
    return 0;
}
void cm_native_bluetooth_poll(struct cm_manager *m) {
    (void)m;
}
void cm_native_bluetooth_release(struct cm_manager *m, unsigned epoch) {
    (void)m;
    (void)epoch;
}
int cm_native_start(struct cm_manager *m) {
    (void)m;
    cp_log_puts("carplay_manager=native_SI_requires_QNX_P5092");
    return 0;
}
int cm_native_attach(struct cm_manager *m, void *agent) {
    (void)m;
    (void)agent;
    return 0;
}
void cm_native_withdraw(struct cm_manager *m) {
    (void)m;
}
int cm_native_detach(struct cm_manager *m) {
    return m && !m->native;
}
void cm_native_stop(struct cm_manager *m) {
    (void)m;
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    (void)m;
    (void)epoch;
    (void)state;
}
#endif
