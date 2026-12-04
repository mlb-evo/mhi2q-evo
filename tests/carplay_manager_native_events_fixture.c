/* QNX-compiled oracle for the actual native callbacks. No firmware libraries
 * are loaded: the ARM runner mocks mutex calls explicitly. */
#include "../src/carplay_manager/smartphone_native.c"
enum {
    EVENT_TEST_READY = 1,
    EVENT_TEST_STOP = 2,
    EVENT_TEST_WIRED_READY = 4,
    EVENT_TEST_WLAN_READY = 8
};
static unsigned event_test_calls;
static int event_test_cookie, event_test_watchdog;
static void event_test_state(void *self, int state) {
    (void)self;
    (void)state;
    ++event_test_calls;
}
static void event_test_watchdog_reply(void *self, int16_t cookie, int state) {
    (void)self;
    event_test_cookie = cookie;
    event_test_watchdog = state;
}
int cm_test_native_event(unsigned current, unsigned epoch, int state, unsigned flags) {
    struct cm_manager m = {0};
    struct cm_native n = {0};
    struct cm_state_event event = {0};
    unsigned tracked[CM_PROXY_IMPLEMENTATIONS_OFFSET / sizeof(unsigned) + CM_PROXY_STYLE_COUNT] = {
        0};
    void *vtable[] = {(void *)event_test_state};
    struct cm_adapter target = {vtable, NULL};
    ((void **)((unsigned char *)tracked + CM_PROXY_IMPLEMENTATIONS_OFFSET))[CM_STYLE_TYPED] =
        &target;
    m.epoch = current;
    m.session_ready = !!(flags & EVENT_TEST_READY);
    m.stop = !!(flags & EVENT_TEST_STOP);
    m.wired_record_ready = !!(flags & EVENT_TEST_WIRED_READY);
    m.wireless_core_bound = !!(flags & EVENT_TEST_WLAN_READY);
    n.manager = &m;
    event.native = &n;
    event.peer.tracked = tracked;
    event.epoch = epoch;
    event.state = state;
    event_test_calls = 0;
    event_run(&event);
    return event_test_calls;
}
int cm_test_native_watchdog(int stopping, int16_t cookie) {
    struct cm_manager m = {0};
    struct cm_native n = {0};
    unsigned tracked[CM_PROXY_IMPLEMENTATIONS_OFFSET / sizeof(unsigned) + CM_PROXY_STYLE_COUNT] = {
        0};
    void *vtable[] = {NULL, NULL, (void *)event_test_watchdog_reply};
    struct cm_adapter target = {vtable, NULL}, adapter = {NULL, &n};
    struct cm_proxy peer = {NULL, tracked, NULL};
    ((void **)((unsigned char *)tracked + CM_PROXY_IMPLEMENTATIONS_OFFSET))[CM_STYLE_TYPED] =
        &target;
    m.stop = stopping;
    n.manager = &m;
    event_test_cookie = -1;
    event_test_watchdog = -1;
    watchdog(&adapter, cookie, &peer);
    return event_test_cookie == cookie ? event_test_watchdog : -1;
}

enum native_test_action {
    NATIVE_TEST_INIT_NEW = 1,
    NATIVE_TEST_INIT_OLD,
    NATIVE_TEST_INIT_NULL,
    NATIVE_TEST_DUPLICATE_SETUP,
    NATIVE_TEST_TEARDOWN,
    NATIVE_TEST_DISCONNECT,
    NATIVE_TEST_REPLACE_PEER,
    NATIVE_TEST_SETUP_AFTER_TEARDOWN,
    NATIVE_TEST_REINIT_AFTER_TEARDOWN,
    NATIVE_TEST_EXTRA_CLIENT
};
struct native_test_snapshot {
    unsigned epoch, initialized, ready, setup, seen, cancel, stop, connector;
    unsigned shared_copies, shared_deletes, proxy_copies, proxy_deletes;
};
static unsigned shared_copies, shared_deletes, proxy_copies, proxy_deletes;
static void native_test_shared_copy(void *dest, const void *source) {
    ++shared_copies;
    *(struct cm_shared *)dest = *(const struct cm_shared *)source;
}
static void native_test_shared_destroy(void *source) {
    ++shared_deletes;
    memset(source, 0, sizeof(struct cm_shared));
}
static void native_test_proxy_copy(void *dest, const void *source) {
    ++proxy_copies;
    *(struct cm_proxy *)dest = *(const struct cm_proxy *)source;
}
static void native_test_proxy_destroy(void *source) {
    ++proxy_deletes;
    memset(source, 0, sizeof(struct cm_proxy));
}
int cm_test_native_lifecycle(unsigned action, struct native_test_snapshot *out) {
    struct cm_manager m = {0};
    struct cm_native n = {0};
    struct cm_adapter adapter = {NULL, &n};
    unsigned device[CM_DEVICE_BYTES / sizeof(unsigned)] = {0};
    struct cm_shared context = {device, device, NULL};
    struct cm_proxy peer = {NULL, &m, NULL}, replacement = {NULL, &n, NULL};
    m.native = &n;
    m.epoch = 7;
    m.initialized = m.session_ready = m.setup_seen = 1;
    m.connector = CM_CONNECTOR_NEW;
    n.manager = &m;
    n.context = context;
    n.peer = peer;
    n.shared_copy = native_test_shared_copy;
    n.shared_destroy = native_test_shared_destroy;
    n.proxy_copy = native_test_proxy_copy;
    n.proxy_destroy = native_test_proxy_destroy;
    shared_copies = shared_deletes = proxy_copies = proxy_deletes = 0;
    device[CM_DEVICE_CONNECTOR_OFFSET / sizeof(unsigned)] =
        action == NATIVE_TEST_INIT_OLD ? CM_CONNECTOR_OLD : CM_CONNECTOR_NEW;
    switch (action) {
    case NATIVE_TEST_INIT_NEW:
    case NATIVE_TEST_INIT_OLD:
    case NATIVE_TEST_INIT_NULL:
        init_service(&adapter, action == NATIVE_TEST_INIT_NULL ? NULL : &context, &peer);
        if (action == NATIVE_TEST_INIT_OLD)
            setup(&adapter, &peer);
        break;
    case NATIVE_TEST_DUPLICATE_SETUP:
        m.setup_seen = 0;
        setup(&adapter, &peer);
        m.setup = 0; /* Supervisor has consumed the first setup request. */
        setup(&adapter, &peer);
        break;
    case NATIVE_TEST_TEARDOWN:
    case NATIVE_TEST_SETUP_AFTER_TEARDOWN:
    case NATIVE_TEST_REINIT_AFTER_TEARDOWN:
        if (action == NATIVE_TEST_SETUP_AFTER_TEARDOWN)
            m.setup_seen = 0; /* Teardown arrived before the initial setup. */
        teardown(&adapter, 1, &peer);
        if (action == NATIVE_TEST_REINIT_AFTER_TEARDOWN)
            init_service(&adapter, &context, &peer);
        if (action != NATIVE_TEST_TEARDOWN)
            setup(&adapter, &peer);
        break;
    case NATIVE_TEST_DISCONNECT:
        disconnected(&adapter, 0, &peer);
        break;
    case NATIVE_TEST_REPLACE_PEER:
        connected(&adapter, 1, &replacement);
        break;
    case NATIVE_TEST_EXTRA_CLIENT:
        connected(&adapter, 2, &replacement);
        break;
    default:
        return 0;
    }
    *out = (struct native_test_snapshot){
        m.epoch, m.initialized, m.session_ready, m.setup,        m.setup_seen, m.cancel,
        m.stop,  m.connector,   shared_copies,   shared_deletes, proxy_copies, proxy_deletes};
    return 1;
}
/* Shared-Agent initialization uses the actual provider path. Runner supplies
 * saved library/config bytes and explicit native factory/registration mocks. */
static struct cm_manager shared_manager;
void cm_test_shared_initialize(void) {
    memset(&shared_manager, 0, sizeof(shared_manager));
    pthread_mutex_init(&shared_manager.mutex, NULL);
    pthread_cond_init(&shared_manager.condition, NULL);
}
int cm_test_owned_start(void) {
    return cm_native_start(&shared_manager);
}
int cm_test_shared_attach(void *agent) {
    return cm_native_attach(&shared_manager, agent);
}
void cm_test_shared_withdraw(void) {
    cm_native_stop(&shared_manager);
}
int cm_test_shared_detach(void) {
    return cm_native_detach(&shared_manager);
}
void cm_test_shared_pending(unsigned pending) {
    if (shared_manager.native)
        ((struct cm_native *)shared_manager.native)->pending = pending;
}
void cm_test_shared_status(uint32_t *out) {
    out[0] = shared_manager.started;
    out[1] = shared_manager.native != NULL;
    out[2] = shared_manager.stop;
}

/* Intentional bad native self: entry diagnostics must precede the fault. */
void cm_test_native_callback_fault(unsigned which) {
    if (which) {
        setup((void *)(uintptr_t)0xffff0000u, NULL);
    } else {
        init_service((void *)(uintptr_t)0xffff0000u, NULL, NULL);
    }
}

/* Actual native publication gate; allocation/mutex/SharedPtr are ARM boundaries. */
static unsigned publication_count;
static void (*publication_release)(void *, void *);
static void publication_shared(void *out, void *object, void (*release)(void *, void *),
                               void *owner) {
    (void)owner;
    publication_release = release;
    *(struct cm_shared *)out = (struct cm_shared){object, object, NULL};
}
static void publication_enqueue(void *ao, const void *object) {
    (void)ao;
    const struct cm_shared *shared = object;
    const struct cm_state_event *event = shared->pointer;
    if (event->state == CM_STARTED) {
        ++publication_count;
    }
}
static void publication_destroy(void *object) {
    struct cm_shared *shared = object;
    publication_release(shared->pointer, NULL);
}
unsigned cm_test_native_started_publication(unsigned wireless, unsigned wired, unsigned cancel) {
    struct cm_manager m = {0};
    struct cm_native n = {0};
    m.native = &n;
    m.wireless_core_bound = wireless;
    m.wired_record_ready = wired;
    m.cancel = cancel;
    m.epoch = 7;
    m.session_ready = 1;
    n.manager = &m;
    n.registered = 1;
    n.peer.tracked = &m;
    n.proxy_copy = native_test_proxy_copy;
    n.proxy_destroy = native_test_proxy_destroy;
    n.shared_init = publication_shared;
    n.enqueue = publication_enqueue;
    n.shared_destroy = publication_destroy;
    publication_count = 0;
    cm_native_state(&m, m.epoch, CM_STARTED);
    return publication_count;
}

/* Actual shared-Agent BT dispatch/state machine; native array/string ownership
 * is mocked here. Literal mode/count/address checks are independent of encoders. */
static unsigned bt_test_alive, bt_test_error, bt_test_calls, bt_test_first, bt_test_last;
static unsigned bt_test_wire;
static struct ph_array bt_test_array;
static struct ph_shared bt_test_element;
static int bt_test_is_alive(const void *proxy) {
    (void)proxy;
    return bt_test_alive;
}
static void bt_test_array_create(void *out, unsigned count) {
    bt_test_array = (struct ph_array){count, &bt_test_element};
    *(struct ph_shared *)out = (struct ph_shared){NULL, &bt_test_array, NULL};
}
static void bt_test_string_create(void *out, const char *text, unsigned encoding) {
    bt_test_wire &= encoding == 3 && !strcmp(text, "02:11:22:33:44:55");
    *(struct ph_shared *)out = (struct ph_shared){NULL, (void *)text, NULL};
}
static void bt_test_assign(void *out, const void *value) {
    *(struct ph_shared *)out = *(const struct ph_shared *)value;
}
static void bt_test_destroy(void *shared) {
    (void)shared;
}
static int bt_test_mode(void *self, unsigned mode, const struct ph_shared *array) {
    (void)self;
    struct ph_array *a = array->pointer;
    bt_test_wire &= a && ((mode == 2 && a->count == 1 && a->elements &&
                           !strcmp(a->elements->pointer, "02:11:22:33:44:55")) ||
                          (mode == 0 && a->count == 0));
    if (!bt_test_calls) {
        bt_test_first = mode;
    }
    ++bt_test_calls;
    bt_test_last = mode;
    return mode == 2 && bt_test_error ? -17 : 0;
}
void cm_test_bluetooth(unsigned scenario, uint32_t *out) {
    struct cm_manager m = {0};
    struct cm_native n = {0};
    struct cm_bluetooth b = {0};
    struct cm_bt_event event = {NULL, &n};
    struct ph_proxy_tracked tracked = {0};
    void *vtable[] = {(void *)bt_test_mode};
    void *interface = vtable;
    tracked.interface_pointer = &interface;
    b.proxy.tracked = &tracked;
    b.native = &n;
    b.constructed = 1;
    b.desired = 1;
    b.epoch = 7;
    b.is_alive = bt_test_is_alive;
    b.update_mode = bt_test_mode;
    b.array_create = bt_test_array_create;
    b.string_create = bt_test_string_create;
    b.assign = bt_test_assign;
    b.deadline = 100000;
    memcpy(b.address, "02:11:22:33:44:55", sizeof(b.address));
    n.manager = &m;
    n.bluetooth = &b;
    n.shared_destroy = bt_test_destroy;
    m.epoch = 7;
    m.session_ready = 1;
    bt_test_alive = bt_test_wire = 1;
    bt_test_calls = bt_test_error = bt_test_first = bt_test_last = 0;
    if (scenario == 2) {
        m.epoch = 8;
    }
    if (scenario == 3) {
        m.cancel = 1;
    }
    if (scenario == 4) {
        m.session_ready = 0;
    }
    if (scenario == 5 || scenario == 6) {
        bt_test_alive = 0;
    }
    if (scenario == 6) {
        b.deadline = 1;
    }
    if (scenario == 7) {
        b.desired = 0;
        b.claimed = 1;
    }
    if (scenario == 8) {
        m.cancel = 1;
        b.claimed = 1;
    }
    if (scenario == 9) {
        bt_test_error = 1;
    }
    if (scenario == 10) {
        b.claimed = 1;
        b.desired = 1;
    }
    bluetooth_run(&event);
    if (scenario == 9) {
        b.desired = 0;
        bluetooth_run(&event);
    }
    out[0] = bt_test_calls;
    out[1] = bt_test_first;
    out[2] = bt_test_last;
    out[3] = b.claimed;
    out[4] = b.failed;
    out[5] = b.desired;
    out[6] = bt_test_wire;
}
int cm_test_shared_bluetooth_open(void) {
    struct cm_native *n = shared_manager.native;
    if (!n || n->bluetooth) {
        return 0;
    }
    n->bluetooth = calloc(1, sizeof(*n->bluetooth));
    if (!n->bluetooth) {
        return 0;
    }
    n->bluetooth->native = n;
    return bluetooth_open(n);
}
