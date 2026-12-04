/* Included by smartphone_native.c: shares its already-started stock Agent.
 * All proxy mutations and updateMode calls run on the smartphone service AO.
 * No OSAL/Agent constructor, framework override or second process is used. */
#include "../bluetooth_handoff_helper/p5092_abi.h"
#include "profile/info.h"

typedef char cm_bt_svc_layout[(sizeof(struct ph_svc) == PH_SVC_STORAGE_BYTES) ? 1 : -1];
typedef char cm_bt_proxy_layout[(sizeof(struct ph_proxy) == sizeof(struct cm_proxy)) ? 1 : -1];
enum { CM_BT_POLL_MS = 100, CM_BT_CONNECT_MS = PH_CONNECT_TIMEOUT_SECONDS * 1000 };
struct cm_bluetooth {
    struct cm_native *native;
    struct ph_registration registration;
    struct ph_proxy proxy;
    struct ph_shared factory;
    void *reply_vtable;
    void *library;
    int (*update_mode)(void *, unsigned, const struct ph_shared *);
    unsigned epoch, desired, claimed, failed, posted, registered, constructed;
    uint64_t deadline, next_poll;
    char address[PH_MAC_LENGTH + 1];
    int (*is_alive)(const void *);
    void (*connect)(void *);
    void (*disconnect)(void *);
    void (*array_create)(void *, unsigned);
    void (*string_create)(void *, const char *, unsigned);
    void (*assign)(void *, const void *);
};
struct cm_bt_event {
    void **vtable;
    struct cm_native *native;
};
static void bluetooth_array(void *self, const struct ph_shared *array) {
    (void)self;
    (void)array;
}
static void bluetooth_state(void *self, unsigned state) {
    (void)self;
    cp_log_printf("wired_bluetooth_reply state=%u profile_disconnect_confirmed=0\n", state);
}
static void bluetooth_flags(void *self, const struct ph_shared *array, unsigned char a,
                            unsigned char b) {
    (void)self;
    (void)array;
    (void)a;
    (void)b;
}
static void bluetooth_arrays(void *self, const struct ph_shared *a, const struct ph_shared *b) {
    (void)self;
    (void)a;
    (void)b;
}
static void bluetooth_flag(void *self, const struct ph_shared *a, unsigned char b) {
    (void)self;
    (void)a;
    (void)b;
}
static void bluetooth_client(void *self, unsigned client) {
    (void)self;
    (void)client;
}
static void *bluetooth_replies[PH_REPLY_VTABLE_SLOTS] = {
    (void *)bluetooth_array,
    (void *)bluetooth_state,
    (void *)bluetooth_flags,
    (void *)bluetooth_arrays,
    (void *)bluetooth_flag,
    (void *)bluetooth_flag,
    [PH_REPLY_CLIENT_CONNECTED_SLOT] = (void *)bluetooth_client,
    [PH_REPLY_CLIENT_DISCONNECTED_SLOT] = (void *)bluetooth_client};
static void bluetooth_uuid(struct ph_uuid *out, const struct ph_uuid_fields *fields) {
    void (*ctor)(void *, uint32_t, uint32_t, uint32_t, unsigned short, unsigned char, unsigned char,
                 unsigned char, unsigned char, unsigned char, unsigned char) =
        symbol("_ZN3ipl4UUIDC1Ejjjthhhhhh");
    ctor(out, fields->a, fields->b, fields->c, fields->d, fields->e, fields->f, fields->g,
         fields->h, fields->i, fields->j);
}
static int bluetooth_open(struct cm_native *n) {
    struct cm_bluetooth *b = n->bluetooth;
    if (!fingerprint(PH_PROXY_LIBRARY_PATH, PH_PROXY_LIBRARY_BYTES, PH_PROXY_LIBRARY_CRC32) ||
        !(b->library = dlopen(PH_PROXY_LIBRARY_PATH, RTLD_NOW | RTLD_GLOBAL))) {
        return 0;
    }
#define BT_LOAD(target, name)                                                                      \
    do {                                                                                           \
        target = symbol(name);                                                                     \
        if (!target)                                                                               \
            return 0;                                                                              \
    } while (0)
    void (*factory)(void *, void *, const char *, const char *);
    void (*life)(void *, unsigned, void *);
    void (*ctor)(void *, const struct ph_identity *, const void *, unsigned, void *);
    int (*reg)(void *);
    void *(*allocate)(size_t);
    void **svt, **rvt;
    BT_LOAD(factory, "_ZN4comm11AgentCommon29createSingleThreadedAOFactoryEPKcS2_");
    BT_LOAD(life, "_ZN4comm13LifecycleImplC1ENS_9Lifecycle5StateEPNS_17LifecycleListenerE");
    BT_LOAD(ctor, "_ZN4comm5ProxyC1ERKNS_11TrackedBase12IdentityArgsERKNS_19ServiceRegistrationENS_"
                  "14InterfaceStyleEPNS_17LifecycleListenerE");
    BT_LOAD(reg, "_ZN4comm19ServiceRegistration15registerServiceEv");
    BT_LOAD(allocate, "_Znwj");
    BT_LOAD(svt, "_ZTVN4comm10SvcTrackedE");
    BT_LOAD(rvt, "_ZTVN4comm19ServiceRegistrationE");
    BT_LOAD(b->is_alive, "_ZNK4comm5Proxy7isAliveEv");
    BT_LOAD(b->connect, "_ZN4comm5Proxy7connectEv");
    BT_LOAD(b->disconnect, "_ZN4comm5Proxy10disconnectEv");
    BT_LOAD(b->array_create, "_ZN14CITypesFactory17createStringArrayEj");
    BT_LOAD(b->string_create,
            "_ZN14CITypesFactory12createStringEPKcN4util20UnicodeString_common8EncodingE");
    BT_LOAD(b->assign, "_ZN4util20SharedPtrDefaultBaseaSERKS0_");
#undef BT_LOAD
    void *factory_entry = dlsym(b->library, "getProxyStubFactory");
    if (!factory_entry) {
        return 0;
    }
    b->update_mode =
        (void *)((uintptr_t)factory_entry - PH_PROXY_FACTORY_ENTRY + PH_UPDATE_MODE_ENTRY);
    factory(&b->factory, n->agent, PH_INAME, CM_AGENT);
    if (!b->factory.pointer) {
        return 0;
    }
    struct ph_svc *svc = allocate(sizeof(*svc));
    if (!svc) {
        return 0;
    }
    memset(svc, 0, sizeof(*svc));
    life(svc, PH_LIFECYCLE_INITIAL, NULL);
    *(void **)svc = svt + PH_VTABLE_PREFIX_WORDS;
    bluetooth_uuid(&svc->instance.key, &ph_reply_key);
    svc->instance.index = PH_REPLY_INSTANCE;
    bluetooth_uuid(&svc->owned_key, &ph_reply_interface_key);
    svc->interface_key = &svc->owned_key;
    svc->name = PH_INAME;
    svc->style = PH_STYLE_TYPED;
    svc->references = PH_TRACKED_OWNED_REFERENCES;
    b->reply_vtable = bluetooth_replies;
    svc->implementation = &b->reply_vtable;
    n->shared_copy(&svc->factory, &b->factory);
    b->registration.vtable = rvt + PH_VTABLE_PREFIX_WORDS;
    b->registration.lifecycle_vtable = rvt + PH_REG_LIFECYCLE_VTABLE_WORDS;
    b->registration.tracked = svc;
    struct ph_instance instance;
    struct ph_uuid key;
    memset(&instance, 0, sizeof(instance));
    bluetooth_uuid(&instance.key, &ph_service_key);
    instance.index = PH_SERVICE_INSTANCE;
    bluetooth_uuid(&key, &ph_service_interface_key);
    struct ph_identity identity = {&instance, &key, PH_INAME};
    ctor(&b->proxy, &identity, &b->registration, PH_STYLE_TYPED, NULL);
    b->constructed = 1;
    reg(&b->registration);
    b->registered = 1;
    b->connect(&b->proxy);
    cp_log_puts("wired_bluetooth=connecting agent=dio_manager framework=stock");
    return 1;
}
static int bluetooth_update(struct cm_bluetooth *b, unsigned mode) {
    struct ph_proxy_tracked *tracked = b->proxy.tracked;
    if (!b->is_alive(&b->proxy) || !tracked || !tracked->interface_pointer || !b->update_mode) {
        return -1;
    }
    void *interface = tracked->interface_pointer;
    int (*call)(void *, unsigned, const struct ph_shared *) = *(void **)(*(void **)interface);
    if (call != b->update_mode) {
        return -1;
    }
    struct ph_shared array = {0}, string = {0};
    unsigned count = mode == PH_MODE_CARPLAY ? 1u : 0u;
    b->array_create(&array, count);
    struct ph_array *items = array.pointer;
    if (!items || items->count != count || (count && !items->elements)) {
        b->native->shared_destroy(&array);
        return -1;
    }
    if (count) {
        b->string_create(&string, b->address, PH_STRING_ENCODING_SELECTOR);
        if (!string.pointer) {
            b->native->shared_destroy(&string);
            b->native->shared_destroy(&array);
            return -1;
        }
        b->assign(items->elements, &string);
        b->native->shared_destroy(&string);
    }
    int result = call(interface, mode, &array);
    b->native->shared_destroy(&array);
    cp_log_printf("wired_bluetooth=dispatch epoch=%u mode=%u result=%d completion=unconfirmed\n",
                  b->epoch, mode, result);
    return result;
}
static void bluetooth_run(void *self) {
    struct cm_native *n = ((struct cm_bt_event *)self)->native;
    struct cm_manager *m = n->manager;
    pthread_mutex_lock(&m->mutex);
    struct cm_bluetooth *b = n->bluetooth;
    int valid = b->epoch == m->epoch && m->session_ready && !m->stop && !m->cancel;
    if (!valid) {
        b->desired = 0;
    }
    uint64_t now = cm_now_ms();
    if (b->desired && !b->failed && !b->claimed) {
        if (!b->constructed && !bluetooth_open(n)) {
            b->failed = 1;
        }
        if (!b->failed && b->is_alive(&b->proxy)) {
            /* Claim before dispatch: even an error must get a mode0 cleanup. */
            b->claimed = 1;
            b->failed = bluetooth_update(b, PH_MODE_CARPLAY) != 0;
        } else if (now >= b->deadline) {
            b->failed = 1;
        }
        if (b->failed) {
            cp_log_puts("wired_bluetooth=failed stage=connect_or_dispatch");
        }
    }
    if (!b->desired && b->claimed) {
        int result = bluetooth_update(b, PH_MODE_NOTHING);
        b->claimed = 0;
        b->failed = result != 0;
        cp_log_printf(
            "wired_bluetooth=release epoch=%u dispatch_result=%d completion=unconfirmed\n",
            b->epoch, result);
    }
    b->posted = 0;
    b->next_poll = now + CM_BT_POLL_MS;
    pthread_mutex_unlock(&m->mutex);
}
static void bluetooth_event_delete(void *self) {
    struct cm_bt_event *e = self;
    struct cm_manager *m = e->native->manager;
    pthread_mutex_lock(&m->mutex);
    --e->native->pending;
    pthread_cond_signal(&m->condition);
    pthread_mutex_unlock(&m->mutex);
    free(e);
}
static void bluetooth_event_release(void *self, void *owner) {
    (void)owner;
    bluetooth_event_delete(self);
}
static void *bluetooth_event_vtable[] = {(void *)event_destroy, (void *)bluetooth_event_delete,
                                         (void *)bluetooth_run, (void *)event_is_a};
void cm_native_bluetooth_poll(struct cm_manager *m) {
    struct cm_native *n = m->native;
    if (!n || !n->registered) {
        return;
    }
    pthread_mutex_lock(&m->mutex);
    struct cm_bluetooth *b = n->bluetooth;
    if (!b || b->posted || cm_now_ms() < b->next_poll ||
        !((b->desired && !b->claimed && !b->failed) || (!b->desired && b->claimed))) {
        pthread_mutex_unlock(&m->mutex);
        return;
    }
    struct cm_bt_event *e = calloc(1, sizeof(*e));
    if (!e) {
        pthread_mutex_unlock(&m->mutex);
        return;
    }
    e->vtable = bluetooth_event_vtable;
    e->native = n;
    b->posted = 1;
    ++n->pending;
    pthread_mutex_unlock(&m->mutex);
    struct cm_shared shared = {0};
    n->shared_init(&shared, e, bluetooth_event_release, NULL);
    n->enqueue(n->ao.pointer, &shared);
    n->shared_destroy(&shared);
}
int cm_native_bluetooth_request(struct cm_manager *m, unsigned epoch, const char *address) {
    struct cm_native *n = m->native;
    if (!n || !n->registered || !address || !carplay_info_mac_valid(address)) {
        return 0;
    }
    pthread_mutex_lock(&m->mutex);
    if (!epoch || epoch != m->epoch || !m->session_ready || m->stop || m->cancel ||
        (m->session_bound && m->session.transport != CP_SESSION_USB)) {
        pthread_mutex_unlock(&m->mutex);
        return 0;
    }
    if (!n->bluetooth) {
        n->bluetooth = calloc(1, sizeof(*n->bluetooth));
        if (n->bluetooth) {
            n->bluetooth->native = n;
        }
    }
    struct cm_bluetooth *b = n->bluetooth;
    int accepted = b && !b->failed;
    if (accepted && b->epoch == epoch && b->desired) {
        accepted = !strcmp(b->address, address);
    } else if (accepted && !b->claimed && !b->posted) {
        b->epoch = epoch;
        b->desired = 1;
        memcpy(b->address, address, sizeof(b->address));
        b->deadline = cm_now_ms() + CM_BT_CONNECT_MS;
        b->next_poll = 0;
    } else {
        accepted = 0;
    }
    pthread_mutex_unlock(&m->mutex);
    if (accepted) {
        cm_native_bluetooth_poll(m);
    }
    return accepted;
}
void cm_native_bluetooth_release(struct cm_manager *m, unsigned epoch) {
    struct cm_native *n = m->native;
    if (!n) {
        return;
    }
    pthread_mutex_lock(&m->mutex);
    if (n->bluetooth && (!epoch || epoch == n->bluetooth->epoch)) {
        n->bluetooth->desired = 0;
        n->bluetooth->next_poll = 0;
    }
    pthread_mutex_unlock(&m->mutex);
    cm_native_bluetooth_poll(m);
}
static void bluetooth_withdraw(struct cm_native *n) {
    struct cm_bluetooth *b = n->bluetooth;
    if (!b) {
        return;
    }
    pthread_mutex_lock(&n->manager->mutex);
    if (b->claimed) {
        cp_log_puts("wired_bluetooth=release_unconfirmed fallback=proxy_disconnect");
    }
    if (b->constructed) {
        b->disconnect(&b->proxy);
    }
    if (b->registered) {
        n->unregister_service(&b->registration);
    }
    b->registered = 0;
    pthread_mutex_unlock(&n->manager->mutex);
}
static void bluetooth_finish(struct cm_native *n) {
    struct cm_bluetooth *b = n->bluetooth;
    if (!b) {
        return;
    }
    /* Only after owner Agent shutdown has joined all callbacks. No dlclose. */
    if (b->constructed) {
        n->proxy_destroy(&b->proxy);
    }
    if (b->registration.tracked) {
        n->registration_destroy(&b->registration);
    }
    if (b->factory.control) {
        n->shared_destroy(&b->factory);
    }
    free(b);
    n->bluetooth = NULL;
}
