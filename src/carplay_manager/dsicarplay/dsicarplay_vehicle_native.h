#include "../../common/carplay_nav_diagnostic.h"
/* Included by dsicarplay_native.c. All source/proxy mutations run on the
 * existing service AO; copied measurement state uses the provider mutex. */
#include "../vehicle_native_abi.h"
enum {
    WV_RETRY_MS = 1000,
    WV_CALLBACK_SLOTS = 140,
    WV_POLL_MS = 1000,
    WV_CONNECT_MS = 15000,
    WV_VECTOR_LIMIT = 16,
    WV_BC_VIEW_CONFIGURATION_OFFSET = 0x39c,
    WV_DYNAMIC_DISPLAY_SPEED_OFFSET = 0x2c,
    WV_DYNAMIC_REAL_SPEED_OFFSET = 0x50,
    WV_DYNAMIC_GEAR_OFFSET = 0x1c,
    WV_DOUBLE_VALUE_OFFSET = 8,
    WV_DOUBLE_UNIT_OFFSET = 16,
    WV_SCALAR_VALUE_OFFSET = 4,
    WV_SCALAR_UNIT_OFFSET = 8,
    WV_NMEA_CONFIG_BYTES = 32,
    WV_NMEA_PERIOD_OFFSET = 0,
    WV_NMEA_DEAD_RECKONING_OFFSET = 16,
    WV_NMEA_SELECTOR_OFFSET = 24,
    WV_NMEA_STOCK_SELECTOR = 1
};
enum wv_comm_result { WV_COMM_REMOTE_QUEUED = 0, WV_COMM_INLINE_ACCEPTED = 1 };
static int wv_call_accepted(int result) {
    return result == WV_COMM_REMOTE_QUEUED || result == WV_COMM_INLINE_ACCEPTED;
}
enum {
    WV_KOMBI_VIEW_SLOT = 12,
    WV_KOMBI_RANGE_SLOT = 16,
    WV_KOMBI_TEMPERATURE_SLOT = 45,
    WV_KOMBI_TOTAL_RANGE_SLOT = 80,
    WV_GENERAL_TANK_SLOT = 1,
    WV_GENERAL_REVERSE_SLOT = 4,
    WV_GENERAL_STANDSTILL_SLOT = 5,
    WV_DYNAMIC_SPEED_SLOT = 10,
    WV_DYNAMIC_GEAR_SLOT = 11,
    WV_LOCATION_NMEA_SLOT = 1
};
struct wv_owner;
struct wv_source {
    void **vtable;
    struct wv_owner *owner;
    enum cm_vehicle_source kind;
    struct wd_registration registration;
    struct wd_proxy proxy;
    void *callbacks[WV_CALLBACK_SLOTS];
    uint64_t epoch, deadline, park_max_gap_ms;
    unsigned active, notified, gear_notify_reported;
    unsigned park_samples;
    uint64_t gear_samples, gear_at_ms, gear_max_gap_ms;
    int gear_mode, gear_validity;
    unsigned gear_reported, gear_present;
    struct cp_nav_diagnostic navigation_diagnostic;
};
/* The generated stub holds a native SvcTracked reference during dispatch.
 * Put the callback context in that allocation so even retired calls keep it
 * alive. P5092 SvcTracked::D0 destroys the prefix and calls unsized delete. */
struct wv_receiver {
    struct wd_svc service;
    struct wv_source source;
};
struct wv_owner {
    struct dsicarplay_provider *d;
    struct wv_source *current[CM_VEHICLE_SOURCE_COUNT];
    unsigned next_instance[CM_VEHICLE_SOURCE_COUNT], loaded, closing, withdrawn;
    uint64_t retry_at[CM_VEHICLE_SOURCE_COUNT];
    uintptr_t bases[CM_VEHICLE_SOURCE_COUNT];
    void *libraries[CM_VEHICLE_SOURCE_COUNT];
    void (*life)(void *, int, void *);
    void (*ctor)(void *, const void *, const void *, unsigned, void *);
    int (*reg)(void *);
    void *(*allocate)(size_t);
    void (*copy)(void *, const void *);
    int (*alive)(const void *);
    void (*connect)(void *), (*disconnect)(void *);
    void **service_vtable, **registration_vtable;
};
static int wv_ignore(void *self, ...) {
    (void)self;
    return 0;
}
static int wv_int(const void *p, unsigned offset) {
    int value;
    memcpy(&value, (const unsigned char *)p + offset, sizeof(value));
    return value;
}
static const void *wv_pointer(const struct wd_shared *value) {
    return value && value->control ? value->pointer : NULL;
}
static int wv_enter(struct wv_source *s) {
    struct dsicarplay_provider *d = s->owner->d;
    if (!s->active || !s->owner->alive(&s->proxy)) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->stopping || !cm_vehicle_provider_accept(&d->vehicle, s->kind, s->epoch)) {
        pthread_mutex_unlock(&d->mutex);
        return 0;
    }
    return 1;
}
static struct cm_vehicle_bc_value wv_bc(const void *p, int validity, int wide, uint64_t now) {
    struct cm_vehicle_bc_value value;
    memset(&value, 0, sizeof(value));
    value.observed_ms = now;
    value.validity = validity;
    if (p) {
        value.present = 1;
        value.state = wv_int(p, 0);
        if (wide) {
            memcpy(&value.value, (const unsigned char *)p + WV_DOUBLE_VALUE_OFFSET, sizeof(double));
            value.unit = wv_int(p, WV_DOUBLE_UNIT_OFFSET);
        } else {
            float number;
            memcpy(&number, (const unsigned char *)p + WV_SCALAR_VALUE_OFFSET, sizeof(number));
            value.value = number;
            value.unit = wv_int(p, WV_SCALAR_UNIT_OFFSET);
        }
    }
    return value;
}
static void wv_total(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    s->owner->d->vehicle.raw.total_range =
        wv_bc(wv_pointer(data), validity, 1, airplay_clock_now_ms());
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_range(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    const void *p = wv_pointer(data);
    struct cm_vehicle_bc_value v;
    memset(&v, 0, sizeof(v));
    v.validity = validity;
    if (p) {
        v.present = 1;
        v.state = wv_int(p, 0);
        v.value = wv_int(p, WV_SCALAR_VALUE_OFFSET);
        v.unit = wv_int(p, WV_SCALAR_UNIT_OFFSET);
    }
    s->owner->d->vehicle.raw.range_1 = v;
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_temperature(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    s->owner->d->vehicle.raw.temperature =
        wv_bc(wv_pointer(data), validity, 0, airplay_clock_now_ms());
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_engine(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    const unsigned char *p = wv_pointer(data);
    const void *config =
        p ? wv_pointer((const struct wd_shared *)(p + WV_BC_VIEW_CONFIGURATION_OFFSET)) : NULL;
    struct cm_vehicle_identity *identity = &s->owner->d->vehicle.identity;
    int source_engine = config ? wv_int(config, 0) : CM_VEHICLE_ENGINE_NOT_INSTALLED;
    identity->engine_valid =
        cm_vehicle_engine_type(config != NULL, validity, source_engine, &identity->engine);
    cp_log_printf(
        "vehicle_provider=engine valid=%u value=%u dsi_validity=%d present=%u dsi_engine=%d\n",
        identity->engine_valid, identity->engine_valid ? identity->engine : 0, validity,
        config != NULL, source_engine);
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_speed(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    const unsigned char *p = wv_pointer(data);
    const void *real =
        p ? wv_pointer((const struct wd_shared *)(p + WV_DYNAMIC_REAL_SPEED_OFFSET)) : NULL;
    const void *display =
        p ? wv_pointer((const struct wd_shared *)(p + WV_DYNAMIC_DISPLAY_SPEED_OFFSET)) : NULL;
    uint64_t now = airplay_clock_now_ms();
    struct cm_vehicle_raw_measurements *raw = &s->owner->d->vehicle.raw;
    raw->speed_validity = validity;
    raw->real_speed = wv_bc(real, validity, 0, now);
    raw->display_speed = wv_bc(display, validity, 0, now);
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_gear(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    const void *value = data ? wv_pointer(data) : NULL;
    /* DSI confirmation preserves the underlying validity, as for other reports. */
    uint64_t now = airplay_clock_now_ms();
    uint64_t observed_ms = value && cm_vehicle_dsi_valid(validity) ? now : 0;
    int mode = value ? wv_int(value, WV_DYNAMIC_GEAR_OFFSET) : 0;
    unsigned parked = observed_ms && mode == CM_VEHICLE_DSI_GEAR_PARK;
    struct cm_vehicle_raw_measurements *raw = &s->owner->d->vehicle.raw;
    unsigned valid = observed_ms != 0;
    if (raw->parked && now >= raw->park_observed_ms) {
        uint64_t gap_ms = now - raw->park_observed_ms;
        if (gap_ms > s->park_max_gap_ms) {
            s->park_max_gap_ms = gap_ms;
        }
    }
    if (s->gear_samples && now >= s->gear_at_ms && now - s->gear_at_ms > s->gear_max_gap_ms) {
        s->gear_max_gap_ms = now - s->gear_at_ms;
    }
    s->gear_samples++;
    s->gear_at_ms = now;
    if (raw->park_valid != valid || raw->parked != parked || !s->gear_reported ||
        s->gear_mode != mode || s->gear_validity != validity ||
        s->gear_present != (value != NULL)) {
        cp_log_printf("vehicle_provider=gear_park valid=%u parked=%u previous_park_samples=%u "
                      "previous_park_max_gap_ms=%llu present=%u dsi_validity=%d trans_mode=%d "
                      "samples=%llu now_ms=%llu\n",
                      valid, parked, s->park_samples, (unsigned long long)s->park_max_gap_ms,
                      value != NULL, validity, mode, (unsigned long long)s->gear_samples,
                      (unsigned long long)now);
        s->park_samples = 0;
        s->park_max_gap_ms = 0;
    }
    s->gear_mode = mode;
    s->gear_validity = validity;
    s->gear_present = value != NULL;
    s->gear_reported = 1;
    s->park_samples += parked;
    raw->park_valid = valid;
    raw->parked = parked;
    raw->park_observed_ms = observed_ms;
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_tank(void *self, const struct wd_shared *data, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    const unsigned char *p = wv_pointer(data);
    struct cm_vehicle_raw_measurements *raw = &s->owner->d->vehicle.raw;
    raw->tank_present = p != NULL;
    raw->tank_validity = validity;
    raw->fuel_warning = p && *p;
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_reverse(void *self, unsigned char value, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    s->owner->d->vehicle.raw.reverse_validity = validity;
    s->owner->d->vehicle.raw.reverse = !!value;
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_standstill(void *self, unsigned char value, int validity) {
    struct wv_source *s = self;
    if (!wv_enter(s)) {
        return;
    }
    s->owner->d->vehicle.raw.standstill_validity = validity;
    s->owner->d->vehicle.raw.standstill = !!value;
    pthread_mutex_unlock(&s->owner->d->mutex);
}
static void wv_nmea(void *self, const struct wd_shared *data) {
    struct wv_source *s = self;
    const struct wd_array *array = wv_pointer(data);
    if (!s->active || !array || array->count > WV_VECTOR_LIMIT || (array->count && !array->items)) {
        return;
    }
    struct wd_native *n = s->owner->d->native;
    unsigned accepted = 0;
    for (unsigned i = 0; i < array->count; ++i) {
        char sentence[IAP2_VEHICLE_NMEA_MAX_BYTES + 1];
        size_t size = 0;
        const void *string = wv_pointer(&array->items[i]);
        if (!string || !wcp_unicode_copy(&n->unicode, string, sentence, sizeof(sentence), &size)) {
            continue;
        }
        if (!wv_enter(s)) {
            return;
        }
        accepted += cm_vehicle_provider_nmea(&s->owner->d->vehicle, s->epoch, sentence, size,
                                             airplay_clock_now_ms());
        enum cm_vehicle_rmc_status status = s->owner->d->vehicle.rmc_status;
        if (cp_nav_diagnostic_changed(&s->navigation_diagnostic, (unsigned)status,
                                      airplay_clock_now_ms())) {
            cp_log_printf("navigation stage=rmc result=%s\n", cm_vehicle_rmc_status_name(status));
        }
        pthread_mutex_unlock(&s->owner->d->mutex);
    }
    if (!array->count && wv_enter(s)) {
        memset(&s->owner->d->vehicle.gga, 0, sizeof(s->owner->d->vehicle.gga));
        memset(&s->owner->d->vehicle.rmc, 0, sizeof(s->owner->d->vehicle.rmc));
        pthread_mutex_unlock(&s->owner->d->mutex);
    }
    if (accepted != array->count) {
        /* A fully accepted batch is routine; log only rejected sentences. */
        cp_log_printf("vehicle_provider=nmea epoch=%llu count=%u accepted=%u\n",
                      (unsigned long long)s->epoch, array->count, accepted);
    }
}
static void wv_uuid(struct wd_uuid *out, const unsigned fields[10]) {
    uuid(out, fields[0], fields[1], fields[2], (unsigned short)fields[3], (unsigned char)fields[4],
         (unsigned char)fields[5], (unsigned char)fields[6], (unsigned char)fields[7],
         (unsigned char)fields[8], (unsigned char)fields[9]);
}
static void *wv_interface(struct wv_source *s) {
    if (!s->owner->alive(&s->proxy) || !s->proxy.tracked) {
        return NULL;
    }
    void *interface;
    memcpy(&interface, (const unsigned char *)s->proxy.tracked + WD_TYPED_POINTER_OFFSET,
           sizeof(interface));
    return interface;
}
static const unsigned *wv_attributes(enum cm_vehicle_source kind, unsigned *count) {
    static const unsigned kombi[] = {CM_VEHICLE_KOMBI_VIEW_OPTIONS, CM_VEHICLE_KOMBI_RANGE_1,
                                     CM_VEHICLE_KOMBI_TEMPERATURE, CM_VEHICLE_KOMBI_TOTAL_RANGE};
    static const unsigned general[] = {CM_VEHICLE_GENERAL_TANK, CM_VEHICLE_GENERAL_REVERSE,
                                       CM_VEHICLE_GENERAL_STANDSTILL};
    static const unsigned dynamic[] = {CM_VEHICLE_DYNAMIC_HIGH_FREQUENCY,
                                       CM_VEHICLE_DYNAMIC_MID_FREQUENCY};
    if (kind == CM_VEHICLE_SOURCE_KOMBI) {
        *count = sizeof(kombi) / sizeof(kombi[0]);
        return kombi;
    }
    if (kind == CM_VEHICLE_SOURCE_GENERAL) {
        *count = sizeof(general) / sizeof(general[0]);
        return general;
    }
    *count = sizeof(dynamic) / sizeof(dynamic[0]);
    return dynamic;
}
static void wv_retire(struct wv_source *s) {
    struct dsicarplay_provider *d = s->owner->d;
    struct wd_native *n = d->native;
    pthread_mutex_lock(&d->mutex);
    s->active = 0;
    if (s->kind == CM_VEHICLE_SOURCE_DYNAMIC) {
        cp_log_printf("vehicle_provider=gear_summary samples=%llu max_gap_ms=%llu "
                      "last_trans_mode=%d last_dsi_validity=%d present=%u parked_samples=%u "
                      "park_max_gap_ms=%llu\n",
                      (unsigned long long)s->gear_samples, (unsigned long long)s->gear_max_gap_ms,
                      s->gear_mode, s->gear_validity, s->gear_present, s->park_samples,
                      (unsigned long long)s->park_max_gap_ms);
    }
    cm_vehicle_provider_retire(&d->vehicle, s->kind, s->epoch);
    pthread_mutex_unlock(&d->mutex);
    void *interface = wv_interface(s);
    if (interface && s->notified && s->kind != CM_VEHICLE_SOURCE_LOCATION) {
        const struct wv_spec *spec = &wv_specs[s->kind];
        int (*clear)(void *, unsigned) = (*(void ***)interface)[spec->clear_slot];
        if ((uintptr_t)clear == s->owner->bases[s->kind] + spec->clear_entry) {
            unsigned count;
            const unsigned *attributes = wv_attributes(s->kind, &count);
            for (unsigned i = 0; i < count && i < s->notified; ++i) {
                int result = clear(interface, attributes[i]);
                if (!wv_call_accepted(result)) {
                    cp_log_printf(
                        "vehicle_provider=clear_failed source=%u attribute=%u result=%d\n", s->kind,
                        attributes[i], result);
                }
            }
        }
    }
    s->owner->disconnect(&s->proxy);
    n->unregister_service(&s->registration);
    n->proxy_destroy(&s->proxy);
    cp_log_printf("vehicle_provider=retired source=%u epoch=%llu\n", s->kind,
                  (unsigned long long)s->epoch);
    /* The registration may own the final reference, including s itself. */
    n->registration_destroy(&s->registration);
}
static struct wv_source *wv_open(struct wv_owner *owner, enum cm_vehicle_source kind,
                                 uint64_t now) {
    struct wd_native *n = owner->d->native;
    const struct wv_spec *spec = &wv_specs[kind];
    if (owner->next_instance[kind] == UINT32_MAX) {
        return NULL;
    }
    struct wv_receiver *receiver = owner->allocate(sizeof(*receiver));
    if (!receiver) {
        return NULL;
    }
    memset(receiver, 0, sizeof(*receiver));
    struct wv_source *s = &receiver->source;
    s->owner = owner;
    s->kind = kind;
    s->deadline = now + WV_CONNECT_MS;
    for (unsigned i = 0; i < WV_CALLBACK_SLOTS; ++i) {
        s->callbacks[i] = (void *)wv_ignore;
    }
    if (kind == CM_VEHICLE_SOURCE_KOMBI) {
        s->callbacks[WV_KOMBI_VIEW_SLOT] = (void *)wv_engine;
        s->callbacks[WV_KOMBI_RANGE_SLOT] = (void *)wv_range;
        s->callbacks[WV_KOMBI_TEMPERATURE_SLOT] = (void *)wv_temperature;
        s->callbacks[WV_KOMBI_TOTAL_RANGE_SLOT] = (void *)wv_total;
    } else if (kind == CM_VEHICLE_SOURCE_GENERAL) {
        s->callbacks[WV_GENERAL_TANK_SLOT] = (void *)wv_tank;
        s->callbacks[WV_GENERAL_REVERSE_SLOT] = (void *)wv_reverse;
        s->callbacks[WV_GENERAL_STANDSTILL_SLOT] = (void *)wv_standstill;
    } else if (kind == CM_VEHICLE_SOURCE_DYNAMIC) {
        s->callbacks[WV_DYNAMIC_SPEED_SLOT] = (void *)wv_speed;
        s->callbacks[WV_DYNAMIC_GEAR_SLOT] = (void *)wv_gear;
    } else {
        s->callbacks[WV_LOCATION_NMEA_SLOT] = (void *)wv_nmea;
    }
    s->vtable = s->callbacks;
    struct wd_svc *service = &receiver->service;
    owner->life(service, WD_LIFECYCLE_INITIAL, NULL);
    *(void **)service = owner->service_vtable + WD_VTABLE_PREFIX;
    wv_uuid(&service->instance.key, spec->uuid[2]);
    /* Each retired subscription keeps its own immutable receiver instance. */
    service->instance.index = owner->next_instance[kind]++;
    wv_uuid(&service->owned_key, spec->uuid[3]);
    service->interface_key = &service->owned_key;
    service->name = spec->name;
    service->style = WD_STYLE_TYPED;
    service->references = WD_TRACKED_REFERENCES;
    service->implementation = s;
    owner->copy(&service->factory, &n->factory);
    s->registration.vtable = owner->registration_vtable + WD_VTABLE_PREFIX;
    s->registration.lifecycle = owner->registration_vtable + WD_REG_LIFECYCLE_WORDS;
    s->registration.tracked = service;
    struct wd_instance instance;
    struct wd_uuid key;
    memset(&instance, 0, sizeof(instance));
    wv_uuid(&instance.key, spec->uuid[0]);
    wv_uuid(&key, spec->uuid[1]);
    struct {
        const struct wd_instance *instance;
        const struct wd_uuid *key;
        const char *name;
    } identity = {&instance, &key, spec->name};
    owner->ctor(&s->proxy, &identity, &s->registration, WD_STYLE_TYPED, NULL);
    (void)owner->reg(&s->registration);
    owner->connect(&s->proxy);
    cp_log_printf("vehicle_provider=connecting source=%u instance=%u\n", kind,
                  service->instance.index);
    return s;
}
static int wv_notify(struct wv_source *s, void *interface) {
    if (s->kind == CM_VEHICLE_SOURCE_LOCATION && s->notified) {
        return 1;
    }
    const struct wv_spec *spec = &wv_specs[s->kind];
    int (*call)(void *, unsigned) = (*(void ***)interface)[spec->notify_slot];
    if ((uintptr_t)call != s->owner->bases[s->kind] + spec->notify_entry) {
        return 0;
    }
    unsigned count;
    const unsigned *attributes = wv_attributes(s->kind, &count);
    if (s->kind == CM_VEHICLE_SOURCE_LOCATION) {
        struct wd_native *n = s->owner->d->native;
        unsigned char *config = calloc(1, WV_NMEA_CONFIG_BYTES);
        if (!config) {
            return 0;
        }
        unsigned period = WV_POLL_MS, enabled = 1, selector = WV_NMEA_STOCK_SELECTOR;
        memcpy(config + WV_NMEA_PERIOD_OFFSET, &period, sizeof(period));
        memcpy(config + WV_NMEA_DEAD_RECKONING_OFFSET, &enabled, sizeof(enabled));
        memcpy(config + WV_NMEA_SELECTOR_OFFSET, &selector, sizeof(selector));
        struct wd_shared shared = {0};
        /* The native SharedPtr deleter takes (pointer, context). */
        n->shared_init(&shared, config, release_plain, NULL);
        int (*configure)(void *, const struct wd_shared *) = (void *)call;
        int result = configure(interface, &shared);
        n->shared_destroy(&shared);
        if (!wv_call_accepted(result)) {
            cp_log_printf("vehicle_provider=configure_failed source=%u result=%d\n", s->kind,
                          result);
            return 0;
        }
        s->notified = 1;
        return 1;
    }
    while (s->notified < count) {
        unsigned attribute = attributes[s->notified];
        int result = call(interface, attribute);
        if (!wv_call_accepted(result)) {
            if (s->kind == CM_VEHICLE_SOURCE_DYNAMIC &&
                attribute == CM_VEHICLE_DYNAMIC_MID_FREQUENCY) {
                /* Retry Park on the next poll and keep the speed subscription alive. */
                if (!s->gear_notify_reported) {
                    cp_log_printf("vehicle_provider=gear_notify_failed result=%d\n", result);
                    s->gear_notify_reported = 1;
                }
                return 1;
            }
            cp_log_printf("vehicle_provider=notify_failed source=%u attribute=%u result=%d\n",
                          s->kind, attribute, result);
            return 0;
        }
        ++s->notified;
    }
    return 1;
}
static int wv_load(struct wv_owner *owner) {
#define WV_LOAD(member, text)                                                                      \
    do {                                                                                           \
        owner->member = symbol(text);                                                              \
        if (!owner->member)                                                                        \
            return 0;                                                                              \
    } while (0)
    WV_LOAD(life, "_ZN4comm13LifecycleImplC1ENS_9Lifecycle5StateEPNS_17LifecycleListenerE");
    WV_LOAD(ctor, "_ZN4comm5ProxyC1ERKNS_11TrackedBase12IdentityArgsERKNS_19ServiceRegistrationENS_"
                  "14InterfaceStyleEPNS_17LifecycleListenerE");
    WV_LOAD(reg, "_ZN4comm19ServiceRegistration15registerServiceEv");
    WV_LOAD(allocate, "_Znwj");
    WV_LOAD(copy, "_ZN4util20SharedPtrDefaultBaseC1ERKS0_");
    WV_LOAD(alive, "_ZNK4comm5Proxy7isAliveEv");
    WV_LOAD(connect, "_ZN4comm5Proxy7connectEv");
    WV_LOAD(disconnect, "_ZN4comm5Proxy10disconnectEv");
    WV_LOAD(service_vtable, "_ZTVN4comm10SvcTrackedE");
    WV_LOAD(registration_vtable, "_ZTVN4comm19ServiceRegistrationE");
#undef WV_LOAD
    for (unsigned i = 0; i < CM_VEHICLE_SOURCE_COUNT; ++i) {
        const struct wv_spec *spec = &wv_specs[i];
        if (!fingerprint(spec->path, spec->bytes, spec->crc) ||
            !(owner->libraries[i] = dlopen(spec->path, RTLD_NOW | RTLD_GLOBAL))) {
            return 0;
        }
        void *entry = dlsym(owner->libraries[i], "getProxyStubFactory");
        if (!entry) {
            return 0;
        }
        owner->bases[i] = (uintptr_t)entry - spec->factory_entry;
    }
    return 1;
}
static void vehicle_native_poll(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    uint64_t now = airplay_clock_now_ms();
    if (!n->vehicle) {
        return;
    }
    if (!n->vehicle->loaded && !n->vehicle->closing) {
        n->vehicle->loaded = 1;
        if (!wv_load(n->vehicle)) {
            pthread_mutex_lock(&d->mutex);
            n->vehicle->closing = n->vehicle->withdrawn = 1;
            n->vehicle_poll_at = UINT64_MAX;
            pthread_mutex_unlock(&d->mutex);
            cp_log_puts("vehicle_provider=unavailable reason=abi_or_library");
            return;
        }
    }
    struct wv_owner *owner = n->vehicle;
    if (owner->closing) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    n->vehicle_poll_at = now + WV_POLL_MS;
    pthread_mutex_unlock(&d->mutex);
    for (unsigned i = 0; i < CM_VEHICLE_SOURCE_COUNT; ++i) {
        struct wv_source *s = owner->current[i];
        if (!s) {
            if (now < owner->retry_at[i]) {
                continue;
            }
            owner->retry_at[i] = now + WV_RETRY_MS;
            s = wv_open(owner, (enum cm_vehicle_source)i, now);
            if (!s) {
                continue;
            }
            owner->current[i] = s;
        }
        void *interface = wv_interface(s);
        if (!interface) {
            if (s->active || now >= s->deadline) {
                owner->current[i] = NULL;
                owner->retry_at[i] = now + WV_RETRY_MS;
                wv_retire(s);
            }
            continue;
        }
        if (!s->active) {
            pthread_mutex_lock(&d->mutex);
            s->epoch = cm_vehicle_provider_bind(&d->vehicle, s->kind);
            s->active = s->epoch != 0;
            pthread_mutex_unlock(&d->mutex);
            cp_log_printf("vehicle_provider=ready source=%u epoch=%llu admitted=%u\n", s->kind,
                          (unsigned long long)s->epoch, s->active);
        }
        if (s->active && !wv_notify(s, interface) && now >= s->deadline) {
            owner->current[i] = NULL;
            owner->retry_at[i] = now + WV_RETRY_MS;
            wv_retire(s);
        }
    }
}
static void vehicle_native_stop_on_ao(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    struct wv_owner *owner = n->vehicle;
    if (!owner) {
        return;
    }
    owner->closing = 1;
    for (unsigned i = 0; i < CM_VEHICLE_SOURCE_COUNT; ++i) {
        struct wv_source *s = owner->current[i];
        if (s) {
            wv_retire(s);
        }
        owner->current[i] = NULL;
    }
    pthread_mutex_lock(&d->mutex);
    owner->withdrawn = 1;
    pthread_cond_signal(&d->condition);
    pthread_mutex_unlock(&d->mutex);
}
static int vehicle_native_withdraw(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    if (!n->vehicle) {
        return 1;
    }
    pthread_mutex_lock(&d->mutex);
    n->vehicle_closing = 1;
    n->vehicle_poll_at = 0;
    post_event(d);
    struct timespec until;
    int ok = !clock_gettime(CLOCK_REALTIME, &until);
    if (ok) {
        ++until.tv_sec;
        while (!n->vehicle->withdrawn && ok) {
            ok = pthread_cond_timedwait(&d->condition, &d->mutex, &until) == 0;
        }
        ok = n->vehicle->withdrawn;
    }
    pthread_mutex_unlock(&d->mutex);
    return ok;
}
static void vehicle_native_finish(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    struct wv_owner *owner = n->vehicle;
    if (!owner) {
        return;
    }
    /* Libraries remain loaded, matching the Agent's other generated proxies. */
    free(owner);
    n->vehicle = NULL;
}
