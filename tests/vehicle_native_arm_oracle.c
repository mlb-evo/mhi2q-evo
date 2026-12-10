/* Compile the actual QNX adapter and call its real callbacks in local ARM.
 * No alternate runtime implementation or selectable production mode. */
#include "../src/carplay_manager/dsicarplay/dsicarplay_native.c"
static struct dsicarplay_provider oracle_d;
static struct wd_native oracle_n;
static struct wv_owner oracle_owner;
static struct wv_source oracle_sources[CM_VEHICLE_SOURCE_COUNT];
static unsigned oracle_utf8_created, oracle_utf8_destroyed;
enum oracle_callback {
    ORACLE_TOTAL,
    ORACLE_RANGE,
    ORACLE_TEMPERATURE,
    ORACLE_ENGINE,
    ORACLE_SPEED,
    ORACLE_TANK,
    ORACLE_REVERSE,
    ORACLE_STANDSTILL,
    ORACLE_NMEA,
    ORACLE_GEAR
};
static int oracle_alive(const void *p) {
    (void)p;
    return 1;
}
static void oracle_utf8(void *out, const void *in) {
    memcpy(out, in, WCP_UNICODE_BYTES);
    ++oracle_utf8_created;
}
static void oracle_unicode_destroy(void *p) {
    memset(p, 0xa5, WCP_UNICODE_BYTES);
    ++oracle_utf8_destroyed;
}
void vehicle_oracle_reset(void) {
    memset(&oracle_d, 0, sizeof(oracle_d));
    memset(&oracle_n, 0, sizeof(oracle_n));
    memset(&oracle_owner, 0, sizeof(oracle_owner));
    memset(oracle_sources, 0, sizeof(oracle_sources));
    oracle_utf8_created = oracle_utf8_destroyed = 0;
    oracle_d.native = &oracle_n;
    oracle_n.vehicle = &oracle_owner;
    oracle_n.unicode.utf8 = oracle_utf8;
    oracle_n.unicode.destroy = oracle_unicode_destroy;
    oracle_owner.d = &oracle_d;
    oracle_owner.alive = oracle_alive;
    for (unsigned i = 0; i < CM_VEHICLE_SOURCE_COUNT; ++i) {
        struct wv_source *s = &oracle_sources[i];
        s->owner = &oracle_owner;
        s->kind = (enum cm_vehicle_source)i;
        s->active = 1;
        s->epoch = cm_vehicle_provider_bind(&oracle_d.vehicle, s->kind);
    }
}
void vehicle_oracle_apply(unsigned callback, const struct wd_shared *value, int validity,
                          unsigned boolean_value) {
    struct wv_source *k = &oracle_sources[CM_VEHICLE_SOURCE_KOMBI];
    struct wv_source *g = &oracle_sources[CM_VEHICLE_SOURCE_GENERAL];
    struct wv_source *v = &oracle_sources[CM_VEHICLE_SOURCE_DYNAMIC];
    struct wv_source *l = &oracle_sources[CM_VEHICLE_SOURCE_LOCATION];
    switch ((enum oracle_callback)callback) {
    case ORACLE_TOTAL:
        wv_total(k, value, validity);
        break;
    case ORACLE_RANGE:
        wv_range(k, value, validity);
        break;
    case ORACLE_TEMPERATURE:
        wv_temperature(k, value, validity);
        break;
    case ORACLE_ENGINE:
        wv_engine(k, value, validity);
        break;
    case ORACLE_SPEED:
        wv_speed(v, value, validity);
        break;
    case ORACLE_TANK:
        wv_tank(g, value, validity);
        break;
    case ORACLE_REVERSE:
        wv_reverse(g, (unsigned char)boolean_value, validity);
        break;
    case ORACLE_STANDSTILL:
        wv_standstill(g, (unsigned char)boolean_value, validity);
        break;
    case ORACLE_NMEA:
        wv_nmea(l, value);
        break;
    case ORACLE_GEAR:
        wv_gear(v, value, validity);
        break;
    }
}
unsigned vehicle_oracle_status(unsigned char *out, unsigned capacity) {
    struct cm_vehicle_measurements measurements;
    cm_vehicle_provider_snapshot(&oracle_d.vehicle, &measurements, NULL);
    return (unsigned)iap2_vehicle_encode_status(&measurements.status, IAP2_VEHICLE_ALL, out,
                                                capacity);
}
enum {
    ORACLE_FIX_VALID = 9,
    ORACLE_FIX_LATITUDE,
    ORACLE_FIX_LONGITUDE,
    ORACLE_FIX_COURSE,
    ORACLE_FIX_SPEED,
    ORACLE_FIX_AT,
    ORACLE_PARK_VALID,
    ORACLE_PARKED,
    ORACLE_PARK_AT
};
unsigned vehicle_oracle_get(unsigned field) {
    struct cm_vehicle_measurements measurements;
    struct cm_vehicle_identity identity;
    cm_vehicle_provider_snapshot(&oracle_d.vehicle, &measurements, &identity);
    switch (field) {
    case 0:
        return measurements.speed_valid;
    case 1:
        return measurements.speed_mm_s;
    case 2:
        return (unsigned)measurements.speed_observed_ms;
    case 3:
        return identity.engine_valid;
    case 4:
        return identity.engine;
    case 5:
        return measurements.reverse_valid && measurements.reverse;
    case 6:
        return measurements.standstill_valid && measurements.standstill;
    case 7:
        return oracle_utf8_created;
    case 8:
        return oracle_utf8_destroyed;
    case ORACLE_FIX_VALID:
        return measurements.fix.valid;
    case ORACLE_FIX_LATITUDE:
        return (unsigned)measurements.fix.latitude_e7;
    case ORACLE_FIX_LONGITUDE:
        return (unsigned)measurements.fix.longitude_e7;
    case ORACLE_FIX_COURSE:
        return measurements.fix.course_mdeg;
    case ORACLE_FIX_SPEED:
        return measurements.fix.speed_mm_s;
    case ORACLE_FIX_AT:
        return (unsigned)measurements.fix.observed_ms;
    case ORACLE_PARK_VALID:
        return measurements.park_valid;
    case ORACLE_PARKED:
        return measurements.parked;
    case ORACLE_PARK_AT:
        return (unsigned)measurements.park_observed_ms;
    default:
        return 0;
    }
}
unsigned vehicle_oracle_nmea(char *out, unsigned capacity) {
    const struct cm_vehicle_nmea *v = &oracle_d.vehicle.gga;
    if (!v->size || v->size >= capacity) {
        return 0;
    }
    memcpy(out, v->sentence, v->size + 1);
    return (unsigned)v->size;
}
void vehicle_oracle_rebind(unsigned source) {
    if (source < CM_VEHICLE_SOURCE_COUNT) {
        (void)cm_vehicle_provider_bind(&oracle_d.vehicle, (enum cm_vehicle_source)source);
    }
    /* Deliberately do not update the old callback context's epoch. */
}

static struct wv_receiver retry_receiver;
static void *retry_vtable[WD_REG_LIFECYCLE_WORDS + 1];
static unsigned retry_allow, retry_live, retry_released;

static void *retry_allocate(size_t size) {
    if (!retry_allow || retry_live || size != sizeof(retry_receiver)) {
        return NULL;
    }
    retry_live = 1;
    return &retry_receiver;
}
static int retry_dead(const void *p) {
    (void)p;
    return 0;
}
static int retry_register(void *p) {
    (void)p;
    return 1;
}
static void retry_unregister(const void *p) {
    (void)p;
}
static void retry_noop(void *p) {
    (void)p;
}
static void retry_life(void *p, int state, void *listener) {
    (void)p;
    (void)state;
    (void)listener;
}
static void retry_ctor(void *p, const void *id, const void *registration, unsigned style,
                       void *listener) {
    (void)p;
    (void)id;
    (void)registration;
    (void)style;
    (void)listener;
}
static void retry_copy(void *dest, const void *source) {
    (void)dest;
    (void)source;
}
static void retry_release(void *p) {
    if (p == &retry_receiver.source.registration && retry_live) {
        retry_live = 0;
        ++retry_released;
    }
}
void vehicle_oracle_retry_setup(void) {
    vehicle_oracle_reset();
    oracle_owner.loaded = 1;
    oracle_owner.allocate = retry_allocate;
    oracle_owner.alive = retry_dead;
    oracle_owner.life = retry_life;
    oracle_owner.ctor = retry_ctor;
    oracle_owner.reg = retry_register;
    oracle_owner.connect = retry_noop;
    oracle_owner.disconnect = retry_noop;
    oracle_owner.copy = retry_copy;
    oracle_owner.service_vtable = retry_vtable;
    oracle_owner.registration_vtable = retry_vtable;
    oracle_n.unregister_service = retry_unregister;
    oracle_n.proxy_destroy = retry_noop;
    oracle_n.registration_destroy = retry_release;
    retry_allow = retry_live = retry_released = 0;
}
unsigned vehicle_oracle_retry(unsigned allow) {
    retry_allow = allow;
    vehicle_native_poll(&oracle_d);
    return oracle_owner.next_instance[CM_VEHICLE_SOURCE_KOMBI] * 100 + retry_released;
}

static unsigned notification_calls;
static int notification_result, gear_notification_result;
static int oracle_notify_attribute(void *self, unsigned attribute) {
    (void)self;
    ++notification_calls;
    return attribute == CM_VEHICLE_DYNAMIC_MID_FREQUENCY ? gear_notification_result
                                                         : notification_result;
}
static int oracle_configure_nmea(void *self, const struct wd_shared *config) {
    (void)self;
    if (!config->pointer) {
        return -1;
    }
    ++notification_calls;
    return notification_result;
}
static void oracle_shared_init(void *out, void *p, void (*deleter)(void *, void *), void *owner) {
    (void)deleter;
    (void)owner;
    ((struct wd_shared *)out)->pointer = p;
}
unsigned vehicle_oracle_notify(unsigned kind, int result, int gear_result) {
    if (kind >= CM_VEHICLE_SOURCE_COUNT) {
        return 0;
    }
    void *methods[WV_CALLBACK_SLOTS] = {0};
    void **interface = methods;
    const struct wv_spec *spec = &wv_specs[kind];
    void *method = kind == CM_VEHICLE_SOURCE_LOCATION ? (void *)oracle_configure_nmea
                                                      : (void *)oracle_notify_attribute;
    methods[spec->notify_slot] = method;
    oracle_owner.bases[kind] = (uintptr_t)method - spec->notify_entry;
    oracle_n.shared_init = oracle_shared_init;
    oracle_n.shared_destroy = retry_noop;
    notification_calls = 0;
    notification_result = result;
    gear_notification_result = gear_result;
    struct wv_source *s = &oracle_sources[kind];
    s->notified = 0;
    int first = wv_notify(s, &interface);
    int second = wv_notify(s, &interface);
    return (unsigned)(100 * first + 10 * second) + notification_calls;
}
