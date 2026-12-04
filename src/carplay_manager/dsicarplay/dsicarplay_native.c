/* Pinned ARM P5092 native service adapter. Never execute these layouts on a host. */
#define _POSIX_C_SOURCE 200809L
#include "dsicarplay_internal.h"
#include "../agent_owner.h"
#include "../airplay/clock.h"
#include "native_unicode.h"
#include "../../common/async_log.h"
#include <string.h>
int dsicarplay_copy_array(const struct wd_shared *shared, void *out, unsigned *count,
                          unsigned limit, size_t width) {
    const struct wd_array *array;
    *count = 0;
    if (!shared || !shared->pointer)
        return 1;
    array = shared->pointer;
    if (array->count > limit || (array->count && !array->items))
        return 0;
    unsigned i;
    for (i = 0; i < array->count; i++) {
        if (!array->items[i].pointer)
            return 0;
        memcpy((unsigned char *)out + i * width, array->items[i].pointer, width);
    }
    *count = array->count;
    return 1;
}
#ifdef __QNXNTO__
#include "dsicarplay_config.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/dispatch.h>
struct wd_library {
    const char *path;
    size_t size;
    uint32_t crc;
    void *handle;
};
static struct wd_library libraries[] = {
    {"/eso/lib/libosal.so", 520192, 0xa783172cu, NULL},
    {"/eso/lib/libiplcommon.so", 303104, 0xa2131964u, NULL},
    {"/eso/lib/libutil.so", 954368, 0x062938d7u, NULL},
    {"/eso/lib/libcomm.so", 827392, 0x3b6f7104u, NULL},
    {"/eso/lib/libdsicommon.so", 28672, 0x20b1b6aeu, NULL},
    {"/eso/lib/factories/libdsicarplayproxy.so", 73288, 0xa200071du, NULL}};
struct wd_basic_string {
    unsigned capacity, length;
    const char *pointer;
};
struct wd_registration {
    void **vtable;
    struct wd_svc *tracked;
    void **lifecycle;
};
struct wd_int_array {
    unsigned count;
    const int *items;
};
struct wd_adapter {
    void **vtable;
    struct dsicarplay_provider *d;
};
struct wd_event {
    void **vtable;
    struct dsicarplay_provider *d;
};
struct wd_start {
    void **vtable;
    struct dsicarplay_provider *d;
};
struct wv_owner;
struct wd_native {
    struct wv_owner *vehicle;
    uint64_t vehicle_poll_at;
    unsigned vehicle_closing;
    struct wd_adapter adapter;
    struct wd_start starter;
    unsigned char osal[1];
    void *agent;
    struct wd_registration registration;
    struct wd_shared factory, ao;
    int constructed, registered, posted;
    void (*proxy_copy)(void *, const void *);
    void (*proxy_destroy)(void *);
    void (*shared_init)(void *, void *, void (*)(void *, void *), void *);
    void (*shared_destroy)(void *);
    void (*string_create)(void *, const char *, unsigned);
    struct wcp_unicode_api unicode;
    void (*agent_shutdown)(void *);
    void (*agent_destroy)(void *);
    void (*unregister_service)(const void *);
    void (*registration_destroy)(void *);
    void (*enqueue)(void *, const void *);
};
typedef char wd_svc_size[(sizeof(struct wd_svc) == 0x6c) ? 1 : -1];
typedef char wd_shared_size[(sizeof(struct wd_shared) == 12) ? 1 : -1];
typedef char wd_proxy_size[(sizeof(struct wd_proxy) == 12) ? 1 : -1];
typedef char wd_resource_size[(sizeof(struct dm_resource_request) == 24) ? 1 : -1];
typedef char wd_mode_resource_size
    [(sizeof(struct wd_mode_resource) == WD_RESOURCE_WORDS * sizeof(int)) ? 1 : -1];
typedef char wd_mode_app_size[(sizeof(struct wd_mode_app) == WD_APP_WORDS * sizeof(int)) ? 1 : -1];
typedef char wd_app_size[(sizeof(struct dm_app_request) == 12) ? 1 : -1];
static void *symbol(const char *name) {
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p)
        cp_log_printf("dsicarplay=missing_symbol name=%s\n", name);
    return p;
}
static int fingerprint(const char *path, size_t expected, uint32_t wanted) {
    unsigned char b[4096];
    size_t size = 0, n;
    uint32_t crc = UINT32_MAX;
    FILE *f = fopen(path, "rb");
    if (!f) {
        cp_log_printf("dsicarplay=fingerprint_failed reason=file_open path=%s errno=%d\n", path,
                      errno);
        return 0;
    }
    while ((n = fread(b, 1, sizeof(b), f))) {
        size_t i;
        size += n;
        for (i = 0; i < n; i++) {
            unsigned bit;
            crc ^= b[i];
            for (bit = 0; bit < 8; bit++)
                crc = (crc >> 1) ^ ((crc & 1u) ? WD_CRC32_POLYNOMIAL : 0u);
        }
    }
    int read_failed = ferror(f), saved_errno = errno;
    uint32_t actual = crc ^ UINT32_MAX;
    fclose(f);
    if (read_failed)
        cp_log_printf("dsicarplay=fingerprint_failed reason=file_read path=%s errno=%d\n", path,
                      saved_errno);
    else if (size != expected)
        cp_log_printf(
            "dsicarplay=fingerprint_failed reason=size_mismatch path=%s actual=%lu expected=%lu\n",
            path, (unsigned long)size, (unsigned long)expected);
    else if (actual != wanted)
        cp_log_printf(
            "dsicarplay=fingerprint_failed reason=crc_mismatch path=%s actual=%08x expected=%08x\n",
            path, actual, wanted);
    return !read_failed && size == expected && actual == wanted;
}
static struct wd_client *client_locked(struct dsicarplay_provider *d, const struct wd_proxy *p) {
    unsigned i;
    for (i = 0; i < WD_CLIENT_LIMIT; i++)
        if (d->clients[i].id && d->clients[i].proxy.tracked == p->tracked)
            return &d->clients[i];
    return NULL;
}
static void connected(void *self, unsigned client, const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct wd_native *n = d->native;
    unsigned i;
    (void)client;
    pthread_mutex_lock(&d->mutex);
    if (!d->stopping && !client_locked(d, proxy))
        for (i = 0; i < WD_CLIENT_LIMIT; i++)
            if (!d->clients[i].id) {
                struct wd_client *c = &d->clients[i];
                n->proxy_copy(&c->proxy, proxy);
                c->id = d->next_client++;
                if (!c->id)
                    c->id = d->next_client++;
                cp_log_printf("dsicarplay=client_connected client=%u\n", c->id);
                break;
            }
    pthread_mutex_unlock(&d->mutex);
}
static void disconnected(void *self, unsigned client, const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct wd_native *n = d->native;
    (void)client;
    pthread_mutex_lock(&d->mutex);
    struct wd_client *c = client_locked(d, proxy);
    if (c) {
        cp_log_printf("dsicarplay=client_disconnected client=%u\n", c->id);
        if (c->siri_release) {
            d->input_failed = 1;
            dsicarplay_signal(d);
        }
        n->proxy_destroy(&c->proxy);
        memset(c, 0, sizeof(*c));
    }
    pthread_mutex_unlock(&d->mutex);
}
static void publish_locked(struct dsicarplay_provider *d);
static void request_mode(void *self, const struct wd_shared *resources,
                         const struct wd_shared *apps, const struct wd_shared *reason,
                         const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct dm_request q = {0};
    enum wd_error error = WD_OK;
    if (!dsicarplay_copy_array(resources, q.resource, &q.resources, DM_RESOURCE_COUNT,
                               sizeof(q.resource[0]))) {
        error = WD_ERR_RESOURCE_ARRAY;
    }
    if (!dsicarplay_copy_array(apps, q.app, &q.apps, DM_APP_COUNT, sizeof(q.app[0])) &&
        error == WD_OK) {
        error = WD_ERR_APP_ARRAY;
    }
    if (reason && reason->pointer) {
        struct wd_native *native = d->native;
        size_t length;
        if (!wcp_unicode_copy(&native->unicode, reason->pointer, q.reason, sizeof(q.reason),
                              &length) &&
            error == WD_OK)
            error = WD_ERR_REASON_STRING;
    }
    int acknowledged = 0;
    pthread_mutex_lock(&d->mutex);
    struct wd_client *c = client_locked(d, proxy);
    if (c && !d->stopping) {
        q.client = c->id;
        c->response = 1;
        /* Already on the service AO: issue the stock zero-owner acknowledgement
         * before waking the phone thread with an admitted command. */
        publish_locked(d);
        acknowledged = !c->response;
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
    if (!q.client)
        error = WD_ERR_CLIENT_UNKNOWN;
    else if (error == WD_OK && !acknowledged)
        error = WD_ERR_ACK_UNAVAILABLE;
    if (error == WD_OK)
        error = dsicarplay_admit(d, &q);
    cp_log_printf("dsicarplay=requestModeChange client=%u resources=%u apps=%u "
                  "acknowledged=%d accepted=%d active=%d reason=%s\n",
                  q.client, q.resources, q.apps, acknowledged, error == WD_OK, d->active,
                  dsicarplay_error_name(error));
    if (error != WD_OK)
        dsicarplay_complete(d, q.client, error, 0, 0);
}
struct wd_configuration_wire {
    struct wd_shared apps, resources;
    int resolution, width, height, x_offset, y_offset;
    struct wd_shared name;
    unsigned char right_hand_drive;
    int touch_width, touch_height;
    struct wd_shared bluetooth;
    unsigned char night;
    int physical_height, physical_width, input_features;
};
typedef char wd_configuration_size[(sizeof(struct wd_configuration_wire) == 0x60) ? 1 : -1];
typedef char
    wd_configuration_offsets[(offsetof(struct wd_configuration_wire, resources) == 0x0c &&
                              offsetof(struct wd_configuration_wire, resolution) == 0x18 &&
                              offsetof(struct wd_configuration_wire, name) == 0x2c &&
                              offsetof(struct wd_configuration_wire, right_hand_drive) == 0x38 &&
                              offsetof(struct wd_configuration_wire, touch_width) == 0x3c &&
                              offsetof(struct wd_configuration_wire, bluetooth) == 0x44 &&
                              offsetof(struct wd_configuration_wire, night) == 0x50 &&
                              offsetof(struct wd_configuration_wire, physical_height) == 0x54 &&
                              offsetof(struct wd_configuration_wire, input_features) == 0x5c)
                                 ? 1
                                 : -1];
static int copy_text(struct dsicarplay_provider *d, const struct wd_shared *shared, char *out,
                     size_t capacity) {
    size_t length;
    if (!shared || !shared->pointer) {
        out[0] = 0;
        return 1;
    }
    struct wd_native *native = d->native;
    return wcp_unicode_copy(&native->unicode, shared->pointer, out, capacity, &length);
}
static unsigned caller_id(struct dsicarplay_provider *d, const struct wd_proxy *proxy) {
    pthread_mutex_lock(&d->mutex);
    struct wd_client *c = client_locked(d, proxy);
    unsigned id = c ? c->id : 0;
    pthread_mutex_unlock(&d->mutex);
    return id;
}
static void start_service(void *self, const struct wd_shared *config,
                          const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct dm_configuration c = {0};
    unsigned client = caller_id(d, proxy);
    if (!client) {
        dsicarplay_complete_request(d, client, DM_COMMAND_COUNT, WD_ERR_CLIENT_UNKNOWN, 0, 0);
        return;
    }
    uint64_t attempt = dsicarplay_attempt_generation(d);
    enum wd_error error = WD_ERR_CONFIGURATION;
    cp_log_printf("dsicarplay=rpc_enter rpc=startService client=%u shared_present=%u "
                  "payload_present=%u\n",
                  client, config != NULL, config && config->pointer != NULL);
    if (config && config->pointer) {
        const struct wd_configuration_wire *w = config->pointer;
        cp_log_printf("dsicarplay=configuration_received client=%u resolution=%d raw_width=%d "
                      "raw_height=%d x_offset=%d y_offset=%d physical_width=%d physical_height=%d "
                      "touch_width=%d touch_height=%d night=%u rhd=%u input_flags=%d\n",
                      client, w->resolution, w->width, w->height, w->x_offset, w->y_offset,
                      w->physical_width, w->physical_height, w->touch_width, w->touch_height,
                      w->night, w->right_hand_drive, w->input_features);
        c.resolution = w->resolution;
        static const int widths[] = {DM_PRESET_800_WIDTH, DM_PRESET_960_WIDTH,
                                     DM_PRESET_1024_WIDTH},
                         heights[] = {DM_PRESET_800_HEIGHT, DM_PRESET_960_HEIGHT,
                                      DM_PRESET_1024_HEIGHT};
        c.width = w->resolution >= DM_RESOLUTION_800 && w->resolution < DM_RESOLUTION_CUSTOM
                      ? widths[w->resolution]
                      : w->width;
        c.height = w->resolution >= DM_RESOLUTION_800 && w->resolution < DM_RESOLUTION_CUSTOM
                       ? heights[w->resolution]
                       : w->height;
        c.x_offset = w->x_offset;
        c.y_offset = w->y_offset;
        c.right_hand_drive = w->right_hand_drive;
        c.touch_width = w->touch_width;
        c.touch_height = w->touch_height;
        c.night = w->night;
        c.physical_height = w->physical_height;
        c.physical_width = w->physical_width;
        c.input_features = w->input_features;
        int apps_valid = dsicarplay_copy_array(&w->apps, c.initial.app, &c.initial.apps,
                                               DM_APP_COUNT, sizeof(c.initial.app[0]));
        int resources_valid =
            dsicarplay_copy_array(&w->resources, c.initial.resource, &c.initial.resources,
                                  DM_RESOURCE_COUNT, sizeof(c.initial.resource[0]));
        int name_valid = copy_text(d, &w->name, c.name, sizeof(c.name));
        cp_log_printf(
            "dsicarplay=configuration_fields client=%u apps_present=%u apps_count=%u "
            "apps_copied=%d resources_present=%u resources_count=%u resources_copied=%d "
            "name_present=%u name_length=%u name_copied=%d name=%s "
            "bluetooth_present=%u bluetooth_count=%u\n",
            client, w->apps.pointer != NULL,
            w->apps.pointer ? ((const struct wd_array *)w->apps.pointer)->count : 0u, apps_valid,
            w->resources.pointer != NULL,
            w->resources.pointer ? ((const struct wd_array *)w->resources.pointer)->count : 0u,
            resources_valid, w->name.pointer != NULL,
            w->name.pointer ? *(const uint32_t *)((const unsigned char *)w->name.pointer +
                                                  WCP_UNICODE_LENGTH_OFFSET)
                            : 0u,
            name_valid, name_valid ? c.name : "<invalid>", w->bluetooth.pointer != NULL,
            w->bluetooth.pointer ? ((const struct wd_array *)w->bluetooth.pointer)->count : 0u);
        int valid = apps_valid && resources_valid && name_valid;
        if (w->bluetooth.pointer) {
            const struct wd_array *a = w->bluetooth.pointer;
            if (a->count > DM_CONFIG_BT_LIMIT || (a->count && !a->items))
                valid = 0;
            else {
                c.bluetooth_count = a->count;
                for (unsigned i = 0; i < a->count; i++)
                    if (!a->items[i].pointer ||
                        !copy_text(d, &a->items[i], c.bluetooth[i], sizeof(c.bluetooth[i]))) {
                        cp_log_printf("dsicarplay=configuration_field_failed client=%u "
                                      "field=bluetooth index=%u reason=invalid_string\n",
                                      client, i);
                        valid = 0;
                    }
            }
        }
        if (valid)
            error = dsicarplay_configuration_for(d, client, attempt, &c);
    }
    cp_log_printf("dsicarplay=startService client=%u config_present=%d active=%d config_copied=%d "
                  "reason=%s\n",
                  client, config && config->pointer, d->active, error == WD_OK,
                  dsicarplay_error_name(error));
    if (error != WD_OK && error != WD_ERR_STALE_GENERATION) {
        dsicarplay_start_failed(d, client, attempt, error);
        dsicarplay_complete_request(d, client, DM_COMMAND_COUNT, error, 0, 0);
    }
}
static void admit_command(void *self, unsigned kind, int argument, int state,
                          const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct dm_request q = {0};
    q.kind = kind;
    q.argument = argument;
    q.button_state = state;
    q.client = caller_id(d, proxy);
    enum wd_error error = q.client ? dsicarplay_admit(d, &q) : WD_ERR_CLIENT_UNKNOWN;
    /* mono_ns: admission time, to place a burst against the receiver loop. */
    cp_log_printf("dsicarplay=rpc name=%s client=%u argument=%d state=%d accepted=%d active=%d "
                  "reason=%s mono_ns=%llu\n",
                  dm_command_name(kind), q.client, argument, state, error == WD_OK, d->active,
                  dsicarplay_error_name(error), (unsigned long long)airplay_clock_now_ns());
    if (error != WD_OK)
        dsicarplay_complete_request(d, q.client, kind, error, 0, 0);
}
static void post_button(void *self, int button, int state, const struct wd_proxy *proxy) {
    admit_command(self, DM_COMMAND_BUTTON, button, state, proxy);
}
static void post_rotary(void *self, int steps, const struct wd_proxy *proxy) {
    admit_command(self, DM_COMMAND_ROTARY, steps, 0, proxy);
}
static void request_ui(void *self, int ui, const struct wd_proxy *proxy) {
    admit_command(self, DM_COMMAND_UI, ui, 0, proxy);
}
#include "dsicarplay_ui_native.h"
/* P5092 COMM method 10, adapter slot 9, Boolean argument, request type 1011. */
static void request_night(void *self, unsigned char night, const struct wd_proxy *proxy) {
    admit_command(self, DM_COMMAND_NIGHT, !!night, 0, proxy);
}
/* P5092 COMM method 34, adapter slot 10, DSI request type 1012. */
static void request_siri(void *self, int action, const struct wd_proxy *proxy) {
    admit_command(self, DM_COMMAND_SIRI, action, 0, proxy);
}
/* Factory COMM method 38 calls adapter slot 6. Stock responseUpdateMode
 * (dio 0x16b7e4) logs the returned Resource/AppState arrays; it does not issue
 * changeModes or signal audio availability. Copy within the callback lifetime. */
static void response_update_mode(void *self, const struct wd_shared *resources,
                                 const struct wd_shared *apps, const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    struct wd_mode_resource resource[DM_RESOURCE_COUNT];
    struct wd_mode_app app[DM_APP_COUNT];
    unsigned resource_count, app_count, i;
    unsigned client = caller_id(d, proxy);
    int resources_valid = dsicarplay_copy_array(resources, resource, &resource_count,
                                                DM_RESOURCE_COUNT, sizeof(resource[0]));
    int apps_valid = dsicarplay_copy_array(apps, app, &app_count, DM_APP_COUNT, sizeof(app[0]));
    cp_log_printf("dsicarplay=responseUpdateMode client=%u resources=%u apps=%u "
                  "resources_valid=%d apps_valid=%d\n",
                  client, resource_count, app_count, resources_valid, apps_valid);
    if (resources_valid)
        for (i = 0; i < resource_count; i++)
            cp_log_printf("dsicarplay=hmi_mode_resource client=%u index=%u id=%d owner=%d\n",
                          client, i, resource[i].id, resource[i].owner);
    if (apps_valid)
        for (i = 0; i < app_count; i++)
            cp_log_printf("dsicarplay=hmi_mode_app client=%u index=%u id=%d owner=%d speech=%d\n",
                          client, i, app[i].id, app[i].owner, app[i].speech);
}
/* Factory COMM method 42 calls adapter slot 11 with int32 type and caller proxy. */
static void response_update_main_audio_type(void *self, int audio_type,
                                            const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    unsigned client = caller_id(d, proxy);
    (void)dsicarplay_audio_ack(d, client, audio_type);
}
#define UNSUPPORTED_RPC(slot)                                                                      \
    static void unsupported_##slot(void *self) {                                                   \
        (void)self;                                                                                \
        cp_log_printf("dsicarplay=unsupported_rpc adapter_slot=%u reason=rpc_not_implemented\n",   \
                      (unsigned)WD_UNSUPPORTED_SLOT_##slot);                                       \
    }
UNSUPPORTED_RPC(2)
UNSUPPORTED_RPC(4)
UNSUPPORTED_RPC(7)
UNSUPPORTED_RPC(19)
#undef UNSUPPORTED_RPC
static void notify_single(void *self, int id, const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    if (id < 0 || (unsigned)id > WD_MAX_NOTIFY_ID || !(WD_NOTIFY_MASK & (1u << id)))
        return;
    pthread_mutex_lock(&d->mutex);
    struct wd_client *c = client_locked(d, proxy);
    if (c) {
        c->notifications |= 1u << id;
        c->confirm |= 1u << id;
        dsicarplay_phone_subscribe_locked(d, c, (unsigned)id);
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
    cp_log_printf("dsicarplay=subscribe attribute=%d supported=%d\n", id,
                  id == DM_ATTRIBUTE_MODES || id == DM_ATTRIBUTE_AUDIO ||
                      id == DM_ATTRIBUTE_TEXT_INPUT || id == DM_ATTRIBUTE_CALLS ||
                      id == DM_ATTRIBUTE_TELEPHONY ||
                      (id >= DM_ATTRIBUTE_TRACK && id <= DM_ATTRIBUTE_COVERART));
}
static void notify_array(void *self, const struct wd_shared *shared, const struct wd_proxy *proxy) {
    const struct wd_int_array *a = shared ? shared->pointer : NULL;
    unsigned i;
    if (!a || a->count > WD_MAX_NOTIFY_ID || (a->count && !a->items))
        return;
    for (i = 0; i < a->count; i++)
        notify_single(self, a->items[i], proxy);
}
static void notify_all(void *self, const struct wd_proxy *proxy) {
    unsigned i;
    for (i = 0; i <= WD_MAX_NOTIFY_ID; i++)
        notify_single(self, (int)i, proxy);
}
static void clear_single(void *self, int id, const struct wd_proxy *proxy) {
    struct dsicarplay_provider *d = ((struct wd_adapter *)self)->d;
    if (id < 0 || (unsigned)id > WD_MAX_NOTIFY_ID)
        return;
    pthread_mutex_lock(&d->mutex);
    struct wd_client *c = client_locked(d, proxy);
    if (c) {
        c->notifications &= ~(1u << id);
        c->confirm &= ~(1u << id);
        ++c->phone_subscription;
        if (id == DM_ATTRIBUTE_CALLS) {
            memset(c->call_queue, 0, sizeof(c->call_queue));
            c->call_head = c->call_count = 0;
        }
        if (id == DM_ATTRIBUTE_AUDIO)
            c->audio_changed = 0;
    }
    pthread_mutex_unlock(&d->mutex);
}
static void clear_array(void *self, const struct wd_shared *shared, const struct wd_proxy *proxy) {
    const struct wd_int_array *a = shared ? shared->pointer : NULL;
    unsigned i;
    if (!a || a->count > WD_MAX_NOTIFY_ID || (a->count && !a->items))
        return;
    for (i = 0; i < a->count; i++)
        clear_single(self, a->items[i], proxy);
}
static void clear_all(void *self, const struct wd_proxy *proxy) {
    unsigned i;
    for (i = 0; i <= WD_MAX_NOTIFY_ID; i++)
        clear_single(self, (int)i, proxy);
}
static void *adapter_vtable[WD_TYPED_SLOTS] = {
    (void *)start_service,        (void *)post_button,    (void *)unsupported_2,
    (void *)post_rotary,          (void *)unsupported_4,  (void *)request_mode,
    (void *)response_update_mode, (void *)unsupported_7,  (void *)request_ui,
    (void *)request_night,        (void *)request_siri,   (void *)response_update_main_audio_type,
    (void *)request_ui_url,       (void *)notify_array,   (void *)notify_single,
    (void *)notify_all,           (void *)clear_array,    (void *)clear_all,
    (void *)clear_single,         (void *)unsupported_19, (void *)connected,
    (void *)disconnected};
static void startup_destroy(void *self) {
    (void)self;
}
static void startup_receive(void *self, const int *event, const int *detail) {
    struct dsicarplay_provider *d = ((struct wd_start *)self)->d;
    pthread_mutex_lock(&d->mutex);
    if (*event == WD_START_STARTED)
        d->native_started = 1;
    else
        d->native_failed = 1;
    pthread_cond_signal(&d->condition);
    pthread_mutex_unlock(&d->mutex);
    cp_log_printf("dsicarplay=agent_start_event event=%d detail=%d\n", *event, *detail);
}
static void *startup_vtable[] = {(void *)startup_destroy, (void *)startup_destroy,
                                 (void *)startup_receive};
static void release_plain(void *p, void *owner) {
    (void)owner;
    free(p);
}
static void release_array(void *p, void *owner) {
    struct wd_array *a = p;
    struct wd_native *n = owner;
    unsigned i;
    for (i = 0; i < a->count; i++)
        n->shared_destroy(&a->items[i]);
    free(a->items);
    free(a);
}
static int array_create(struct wd_native *n, struct wd_shared *out, unsigned count,
                        const int *fields, unsigned width) {
    struct wd_array *a = calloc(1, sizeof(*a));
    unsigned i;
    if (!a)
        return 0;
    a->items = calloc(count, sizeof(*a->items));
    if (!a->items) {
        free(a);
        return 0;
    }
    for (i = 0; i < count; i++) {
        int *p = malloc(width * sizeof(*p));
        if (!p) {
            release_array(a, n);
            return 0;
        }
        memcpy(p, fields + i * width, width * sizeof(*p));
        n->shared_init(&a->items[i], p, release_plain, NULL);
        ++a->count;
    }
    n->shared_init(out, a, release_array, n);
    return 1;
}
#include "dsicarplay_phone_native.h"
#include "dsicarplay_now_playing_native.h"
#include "dsicarplay_coverart_native.h"
#include "dsicarplay_text_input_native.h"
static int protocol_error(enum wd_error error, unsigned kind) {
    if (kind == DM_COMMAND_COUNT)
        return DM_ERROR_SERVICE_START;
    switch (error) {
    case WD_ERR_INVALID_ARGUMENTS:
    case WD_ERR_RESOURCE_ARRAY:
    case WD_ERR_APP_ARRAY:
    case WD_ERR_REASON_STRING:
    case WD_ERR_CONFIGURATION:
        return DM_ERROR_INVALID_ARGUMENT;
    case WD_ERR_SESSION_NOT_READY:
    case WD_ERR_SESSION_CLOSED:
    case WD_ERR_STALE_GENERATION:
    case WD_ERR_OBSERVE:
    case WD_ERR_INPUT_FOCUS:
    case WD_ERR_CLIENT_UNKNOWN:
    case WD_ERR_STOPPING:
        return DM_ERROR_INVALID_SESSION;
    case WD_ERR_PROVIDER_UNAVAILABLE:
    case WD_ERR_NATIVE_FAILED:
        return DM_ERROR_SERVICE_START;
    default:
        return DM_ERROR_AIRPLAY;
    }
}
static void publish_locked(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    unsigned i;
    for (i = 0; i < WD_CLIENT_LIMIT; i++) {
        struct wd_client *c = &d->clients[i];
        void *iface;
        if (!c->id || !c->proxy.tracked)
            continue;
        /* Match dio_manager 0x1817bc..0x1817cc: choose the implementation
         * using tracked style. Run on the service AO, serialized with updates. */
        unsigned char *tracked = c->proxy.tracked;
        unsigned style;
        memcpy(&style, tracked + WD_PROXY_STYLE_OFFSET, sizeof(style));
        if (style >= WD_PROXY_IMPLEMENTATION_COUNT) {
            cp_log_printf("dsicarplay=reply_failed client=%u reason=proxy_style_unknown style=%u\n",
                          c->id, style);
            continue;
        }
        memcpy(&iface, tracked + WD_PROXY_IMPLEMENTATIONS_OFFSET + style * sizeof(iface),
               sizeof(iface));
        if (!iface) {
            cp_log_printf("dsicarplay=reply_failed client=%u reason=typed_reply_unavailable\n",
                          c->id);
            continue;
        }
        if (c->response || (c->notifications & (1u << DM_ATTRIBUTE_MODES) &&
                            (c->changed || c->confirm & (1u << DM_ATTRIBUTE_MODES)))) {
            struct wd_shared resources = {0}, apps = {0};
            int r[] = {DM_SCREEN, dm_owner(d->state.screen), DM_AUDIO, dm_owner(d->state.audio)};
            int a[] = {
                DM_PHONE,      dm_owner(d->state.phone),      0,
                DM_NAVIGATION, dm_owner(d->state.navigation), 0,
                DM_SPEECH,     dm_owner(d->state.speech),     dm_speech(d->state.speech_mode)};
            if (c->response) {
                memset(r, 0, sizeof(r));
                memset(a, 0, sizeof(a));
                r[0] = DM_SCREEN;
                r[2] = DM_AUDIO;
                a[0] = DM_PHONE;
                a[3] = DM_NAVIGATION;
                a[6] = DM_SPEECH;
            }
            if (array_create(n, &resources, DM_RESOURCE_COUNT, r, WD_RESOURCE_WORDS) &&
                array_create(n, &apps, DM_APP_COUNT, a, WD_APP_WORDS)) {
                int (*call)(void *, const void *, const void *, int) =
                    (*(void ***)iface)[c->response ? WD_REPLY_RESPONSE_SLOT : WD_REPLY_MODE_SLOT];
                int validity =
                    c->response ? DM_VALID
                                : (d->valid ? DM_VALID : DM_INVALID) |
                                      ((c->confirm & (1u << DM_ATTRIBUTE_MODES)) ? DM_CONFIRM : 0);
                int result = call(iface, &resources, &apps, validity);
                cp_log_printf("dsicarplay=mode_reply response=%u validity=%d result=%d\n",
                              c->response, validity, result);
                if (c->response) {
                    --c->response;
                    c->changed = 1;
                } else {
                    c->confirm &= ~(1u << DM_ATTRIBUTE_MODES);
                    c->changed = 0;
                }
            } else
                cp_log_printf("dsicarplay=reply_failed client=%u reason=mode_array_allocation\n",
                              c->id);
            n->shared_destroy(&resources);
            n->shared_destroy(&apps);
        }
        if ((c->confirm & (1u << DM_ATTRIBUTE_AUDIO)) ||
            (c->audio_changed && (c->notifications & (1u << DM_ATTRIBUTE_AUDIO)))) {
            int (*call)(void *, int, int) = (*(void ***)iface)[WD_REPLY_AUDIO_SLOT];
            uint64_t publication_now = airplay_clock_now_ms();
            int negotiated = dsicarplay_media_publication_ready(d, c, publication_now);
            struct wd_audio_transaction *transaction = dsicarplay_audio_transaction(d);
            int audio_type = transaction->audio_type ? transaction->audio_type : DM_AUDIO_MEDIA;
            struct wd_proxy retained;
            unsigned client = c->id;
            uint64_t generation = transaction->generation, stream = transaction->stream;
            int pending = negotiated && transaction->pending;
            int deferred_ack = 0, result;
            int validity = dsicarplay_audio_publication_validity(c, negotiated);
            /* Keep the native proxy alive while dispatch runs on this AO.
             * No COMM dispatch or HMI wait holds the DSI model mutex. */
            n->proxy_copy(&retained, &c->proxy);
            if (pending)
                (void)dsicarplay_media_dispatch_begin(d, c, publication_now);
            pthread_mutex_unlock(&d->mutex);
            result = call(iface, negotiated ? audio_type : DM_AUDIO_UNKNOWN, validity);
            pthread_mutex_lock(&d->mutex);
            if (negotiated && transaction->client == client &&
                transaction->generation == generation && transaction->stream == stream) {
                transaction->dispatching = 0;
                if (result)
                    transaction->failed = 1;
                deferred_ack = !result && transaction->dispatch_ack && !transaction->failed;
                transaction->dispatch_ack = 0;
                cp_log_printf("audio_hmi stage=published client=%u stream=%llu type=%d "
                              "validity=%d confirmation=%u result=%d\n",
                              client, (unsigned long long)stream, audio_type, validity,
                              (unsigned)((validity & DM_CONFIRM) != 0), result);
            }
            n->proxy_destroy(&retained);
            if (deferred_ack) {
                pthread_mutex_unlock(&d->mutex);
                /* Revalidate the real ACK received during dispatch, after the
                 * dispatch status is known; cancellation cannot grant it. */
                (void)dsicarplay_audio_ack(d, client, audio_type);
                pthread_mutex_lock(&d->mutex);
            }
            if (c->id != client || d->stopping)
                continue;
        }
        unsigned phone_client = c->id;
        publish_text_input_locked(d, c, iface);
        if (c->id != phone_client || d->stopping) {
            continue;
        }
        publish_phone_locked(d, c, iface);
        if (c->id != phone_client || d->stopping)
            continue;
        publish_now_playing_locked(d, c, iface);
        if (c->id != phone_client || d->stopping)
            continue;
        publish_coverart_locked(d, c, iface);
        if (c->id != phone_client || d->stopping)
            continue;
        for (unsigned kind = 0; kind <= DM_COMMAND_COUNT; kind++)
            for (unsigned error = WD_OK + 1u; error < WD_ERROR_COUNT; error++) {
                if (!(c->error[kind] & (1u << error)))
                    continue;
                struct wd_shared text = {0};
                char message[WD_FAILURE_TEXT_BYTES];
                int length =
                    snprintf(message, sizeof(message), "reason=%s cseq=%u detail=%d",
                             dsicarplay_error_name((enum wd_error)error),
                             c->failures[kind][error].cseq, c->failures[kind][error].detail);
                if (length < 0 || (size_t)length >= sizeof(message)) {
                    cp_log_printf(
                        "dsicarplay=reply_failed client=%u reason=exception_text_capacity\n",
                        c->id);
                    continue;
                }
                n->string_create(&text, message, WD_SHARED_TEXT_ENCODING);
                if (text.pointer) {
                    int (*call)(void *, int, const void *, int) =
                        (*(void ***)iface)[WD_REPLY_EXCEPTION_SLOT];
                    int result = call(iface, protocol_error((enum wd_error)error, kind), &text,
                                      c->failures[kind][error].request_type);
                    cp_log_printf("dsicarplay=exception_reply client=%u cseq=%u reason=%s "
                                  "detail=%d result=%d rpc=%s\n",
                                  c->id, c->failures[kind][error].cseq,
                                  dsicarplay_error_name((enum wd_error)error),
                                  c->failures[kind][error].detail, result, dm_command_name(kind));
                    c->error[kind] &= ~(1u << error);
                } else
                    cp_log_printf(
                        "dsicarplay=reply_failed client=%u reason=exception_string_allocation\n",
                        c->id);
                n->shared_destroy(&text);
            }
    }
}
static void vehicle_native_poll(struct dsicarplay_provider *);
static void vehicle_native_stop_on_ao(struct dsicarplay_provider *);
static void event_run(void *self) {
    struct dsicarplay_provider *d = ((struct wd_event *)self)->d;
    pthread_mutex_lock(&d->mutex);
    ((struct wd_native *)d->native)->posted = 0;
    if (!d->stopping)
        publish_locked(d);
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i)
        if (dsicarplay_text_input_pending_locked(d, &d->clients[i]) ||
            dsicarplay_phone_pending_locked(d, &d->clients[i]) ||
            dsicarplay_now_playing_pending_locked(d, &d->clients[i]) ||
            dsicarplay_coverart_pending_locked(d, &d->clients[i]) ||
            (d->clients[i].audio_changed &&
             (d->clients[i].notifications & (1u << DM_ATTRIBUTE_AUDIO)))) {
            dsicarplay_signal(d);
            break;
        }
    struct wd_native *n = d->native;
    unsigned vehicle_closing = n->vehicle_closing;
    int vehicle_due = airplay_clock_now_ms() >= n->vehicle_poll_at;
    unsigned stopping = d->stopping;
    pthread_mutex_unlock(&d->mutex);
    if (vehicle_closing) {
        vehicle_native_stop_on_ao(d);
    } else if (!stopping && vehicle_due) {
        vehicle_native_poll(d);
    }
}
static void event_destroy(void *self) {
    (void)self;
}
static void event_delete(void *self) {
    free(self);
}
static int event_is_a(const void *self, const void *type) {
    (void)self;
    (void)type;
    /* Custom publication events are not COMM InternalEvent/CallEvent types.
     * ActiveObject::threadLoop tests this slot before dispatching run(). */
    return 0;
}
static void *event_vtable[] = {(void *)event_destroy, (void *)event_delete, (void *)event_run,
                               (void *)event_is_a};
static void post_event(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    struct wd_event *e;
    struct wd_shared shared = {0};
    if (n->posted)
        return;
    unsigned i;
    int needed = n->vehicle_closing || airplay_clock_now_ms() >= n->vehicle_poll_at;
    for (i = 0; i < WD_CLIENT_LIMIT; i++) {
        struct wd_client *c = &d->clients[i];
        unsigned errors = 0;
        for (unsigned kind = 0; kind <= DM_COMMAND_COUNT; kind++)
            errors |= c->error[kind];
        if (c->id &&
            (dsicarplay_text_input_pending_locked(d, c) || dsicarplay_phone_pending_locked(d, c) ||
             dsicarplay_now_playing_pending_locked(d, c) ||
             dsicarplay_coverart_pending_locked(d, c) || c->response || errors ||
             c->confirm & ((1u << DM_ATTRIBUTE_MODES) | (1u << DM_ATTRIBUTE_AUDIO)) ||
             (c->audio_changed && c->notifications & (1u << DM_ATTRIBUTE_AUDIO)) ||
             (c->changed && c->notifications & (1u << DM_ATTRIBUTE_MODES)))) {
            needed = 1;
        }
    }
    if (!needed)
        return;
    e = malloc(sizeof(*e));
    if (!e) {
        cp_log_printf("dsicarplay=reply_failed reason=event_allocation errno=%d\n", errno);
        return;
    }
    e->vtable = event_vtable;
    e->d = d;
    n->posted = 1;
    n->shared_init(&shared, e, release_plain, NULL);
    n->enqueue(n->ao.pointer, &shared);
    n->shared_destroy(&shared);
}
static void uuid(struct wd_uuid *out, unsigned a, unsigned b, unsigned c, unsigned short d,
                 unsigned char e, unsigned char f, unsigned char g, unsigned char h,
                 unsigned char i, unsigned char j) {
    void (*ctor)(void *, unsigned, unsigned, unsigned, unsigned short, unsigned char, unsigned char,
                 unsigned char, unsigned char, unsigned char, unsigned char) =
        symbol("_ZN3ipl4UUIDC1Ejjjthhhhhh");
    ctor(out, a, b, c, d, e, f, g, h, i, j);
}
#include "dsicarplay_vehicle_native.h"
#define LOAD(member, name)                                                                         \
    do {                                                                                           \
        n->member = symbol(name);                                                                  \
        if (!n->member)                                                                            \
            return 0;                                                                              \
    } while (0)
static int initialize(struct dsicarplay_provider *d) {
    struct wd_native *n = d->native;
    unsigned i;
    struct stat endpoint;
    if (strcmp(d->framework, DSICARPLAY_STOCK_FRAMEWORK)) {
        cp_log_puts("dsicarplay=framework_rejected reason=override_forbidden");
        return 0;
    }
    if (!lstat(WD_DIO_ENDPOINT, &endpoint)) {
        cp_log_puts("dsicarplay=initialization_failed reason=stock_agent_endpoint_exists");
        return 0;
    }
    if (errno != ENOENT) {
        cp_log_printf("dsicarplay=initialization_failed reason=stock_endpoint_stat errno=%d\n",
                      errno);
        return 0;
    }
    if (!fingerprint(d->framework, WD_FRAMEWORK_BYTES, WD_FRAMEWORK_CRC32)) {
        cp_log_printf("dsicarplay=framework_rejected reason=fingerprint path=%s\n", d->framework);
        return 0;
    }
    if (setenv(WD_FRAMEWORK_ENV, d->framework, 1)) {
        cp_log_printf("dsicarplay=framework_rejected reason=environment_set path=%s errno=%d\n",
                      d->framework, errno);
        return 0;
    }
    for (i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i++)
        if (!fingerprint(libraries[i].path, libraries[i].size, libraries[i].crc)) {
            return 0;
        }
    for (i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i++) {
        libraries[i].handle = dlopen(libraries[i].path, RTLD_NOW | RTLD_GLOBAL);
        if (!libraries[i].handle) {
            cp_log_printf("dsicarplay=dlopen_failed path=%s detail=%s\n", libraries[i].path,
                          dlerror());
            return 0;
        }
    }
    LOAD(proxy_copy, "_ZN4comm5ProxyC1ERKS0_");
    LOAD(proxy_destroy, "_ZN4comm5ProxyD1Ev");
    LOAD(shared_init, "_ZN4util20SharedPtrDefaultBaseC1EPvPFvS1_S1_ES1_");
    LOAD(shared_destroy, "_ZN4util20SharedPtrDefaultBaseD1Ev");
    LOAD(string_create,
         "_ZN14CITypesFactory12createStringEPKcN4util20UnicodeString_common8EncodingE");
    LOAD(unicode.utf8, "_ZNK4util14UnicodeString84utf8Ev");
    LOAD(unicode.destroy, "_ZN4util14UnicodeString8D1Ev");
    LOAD(agent_shutdown, "_ZN4comm5Agent8shutdownEv");
    LOAD(agent_destroy, "_ZN4comm5AgentD1Ev");
    LOAD(unregister_service, "_ZNK4comm19ServiceRegistration17unregisterServiceEv");
    LOAD(registration_destroy, "_ZN4comm19ServiceRegistrationD1Ev");
    LOAD(enqueue, "_ZN4comm12ActiveObject5enqueERKN4util9SharedPtrINS_17ActiveObjectEventENS1_"
                  "20SharedPtrDefaultBaseEEE");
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
    void (*copy)(void *, const void *) = symbol("_ZN4util20SharedPtrDefaultBaseC1ERKS0_");
    int (*register_service)(void *) = symbol("_ZN4comm19ServiceRegistration15registerServiceEv");
    int (*is_alive)(const void *) = symbol("_ZNK4comm19ServiceRegistration7isAliveEv");
    void *(*allocate)(size_t) = symbol("_Znwj");
    void *svt = symbol("_ZTVN4comm10SvcTrackedE"),
         *rvt = symbol("_ZTVN4comm19ServiceRegistrationE");
    if (!osal || !util || !ctor || !start || !factory || !life || !copy || !register_service ||
        !is_alive || !allocate || !svt || !rvt || !symbol("_ZN3ipl4UUIDC1Ejjjthhhhhh")) {
        return 0;
    }
    osal(n->osal, 0, 0);
    util(WD_AGENT_NAME, 0, 0, 0, 0);
    struct wd_basic_string name = {sizeof(WD_AGENT_NAME) - 1, sizeof(WD_AGENT_NAME) - 1,
                                   WD_AGENT_NAME};
    struct wd_basic_string node = {WD_NODE_BYTES, WD_NODE_BYTES, WD_NODE_NAME};
    n->agent = calloc(1, WD_AGENT_BYTES);
    if (!n->agent) {
        cp_log_printf("dsicarplay=initialization_failed stage=agent_allocation errno=%d\n", errno);
        return 0;
    }
    n->starter.vtable = startup_vtable;
    n->starter.d = d;
    ctor(n->agent, &name, &node, 0);
    n->constructed = 1;
    int result = start(n->agent, &n->starter, 0);
    struct timespec until;
    if (clock_gettime(CLOCK_REALTIME, &until)) {
        cp_log_printf("dsicarplay=initialization_failed stage=clock_realtime errno=%d\n", errno);
        return 0;
    }
    until.tv_sec += WD_START_TIMEOUT_SECONDS;
    pthread_mutex_lock(&d->mutex);
    while (!d->native_started && !d->native_failed && !d->stopping) {
        int wait_error = pthread_cond_timedwait(&d->condition, &d->mutex, &until);
        if (wait_error) {
            cp_log_printf("dsicarplay=agent_start_failed reason=%s error=%d\n",
                          wait_error == ETIMEDOUT ? "start_timeout" : "condition_wait", wait_error);
            break;
        }
    }
    int ready = d->native_started && !d->native_failed && !d->stopping;
    pthread_mutex_unlock(&d->mutex);
    cp_log_printf("dsicarplay=agent_ready ready=%d start_return=%d\n", ready, result);
    if (!ready)
        return 0;
    factory(&n->factory, n->agent, WD_SERVICE_NAME, WD_AGENT_NAME);
    if (!n->factory.pointer) {
        cp_log_puts("dsicarplay=initialization_failed stage=factory_creation");
        return 0;
    }
    struct wd_svc *svc = allocate(sizeof(*svc));
    if (!svc) {
        cp_log_puts("dsicarplay=initialization_failed stage=service_allocation");
        return 0;
    }
    memset(svc, 0, sizeof(*svc));
    life(svc, WD_LIFECYCLE_INITIAL, NULL);
    *(void **)svc = (void **)svt + WD_VTABLE_PREFIX;
    uuid(&svc->instance.key, WD_SERVICE_FAMILY_FIELDS);
    svc->instance.index = WD_SERVICE_INSTANCE;
    uuid(&svc->owned_key, WD_SERVICE_INTERFACE_FIELDS);
    svc->interface_key = &svc->owned_key;
    svc->name = WD_SERVICE_NAME;
    svc->references = WD_TRACKED_REFERENCES;
    svc->style = WD_STYLE_TYPED;
    n->adapter.vtable = adapter_vtable;
    n->adapter.d = d;
    svc->implementation = &n->adapter;
    copy(&svc->factory, &n->factory);
    n->registration.vtable = (void **)rvt + WD_VTABLE_PREFIX;
    n->registration.lifecycle = (void **)rvt + WD_REG_LIFECYCLE_WORDS;
    n->registration.tracked = svc;
    /* Same hidden SharedPtr result ABI as CoreApi registerService 0x28f24. */
    void (*get_ao)(void *, void *, const void *) =
        (*(void ***)n->factory.pointer)[WD_FACTORY_GET_AO_SLOT];
    get_ao(&n->ao, n->factory.pointer, &n->registration);
    if (!n->ao.pointer) {
        cp_log_puts("dsicarplay=initialization_failed stage=active_object_get");
        return 0;
    }
    int registration_result = register_service(&n->registration);
    n->registered = 1;
    cp_log_printf(
        "dsicarplay=service_registered instance=0 agent=%s active=%d config=unchanged_stock "
        "native_result=%d native_alive=%d\n",
        WD_AGENT_NAME, d->active, registration_result, is_alive(&n->registration));
    n->vehicle = calloc(1, sizeof(*n->vehicle));
    if (n->vehicle) {
        n->vehicle->d = d;
    } else {
        n->vehicle_poll_at = UINT64_MAX;
    }
    return dsicarplay_extension_attach(d, n->agent);
}
void *dsicarplay_native_worker(void *arg) {
    struct dsicarplay_provider *d = arg;
    struct wd_native *n = calloc(1, sizeof(*n));
    unsigned i;
    name_attach_t *owner = n ? name_attach(NULL, CM_AGENT_OWNER_NAME, 0) : NULL;
    if (!n || !owner) {
        cp_log_printf("dsicarplay=initialization_failed stage=%s errno=%d\n",
                      n ? "agent_owner" : "worker_allocation", errno);
        free(n);
        pthread_mutex_lock(&d->mutex);
        d->native_failed = 1;
        dsicarplay_signal(d);
        pthread_mutex_unlock(&d->mutex);
        if (d->extension.start_failed) {
            d->extension.start_failed(d->extension.context);
        }
        return NULL;
    }
    cp_log_puts("dsicarplay=agent_owner_acquired mechanism=qnx_name_attach");
    d->native = n;
    if (!initialize(d)) {
        cp_log_puts("dsicarplay=initialization_failed");
        pthread_mutex_lock(&d->mutex);
        d->native_failed = 1;
        dsicarplay_signal(d);
        pthread_mutex_unlock(&d->mutex);
        if (d->extension.start_failed) {
            d->extension.start_failed(d->extension.context);
        }
    } else {
        pthread_mutex_lock(&d->mutex);
        while (!d->stopping && !d->native_failed) {
            post_event(d);
            struct timespec until;
            if (clock_gettime(CLOCK_REALTIME, &until)) {
                cp_log_printf("dsicarplay=worker_failed reason=clock_realtime errno=%d\n", errno);
                d->native_failed = 1;
                break;
            }
            ++until.tv_sec;
            (void)pthread_cond_timedwait(&d->condition, &d->mutex, &until);
        }
        pthread_mutex_unlock(&d->mutex);
    }
    pthread_mutex_lock(&d->mutex);
    d->stopping = 1;
    d->ready = 0;
    d->count = 0;
    pthread_mutex_unlock(&d->mutex);
    /* Native callbacks may use d/n during shutdown; the receiver joins this
     * coordinator before freeing either callback context. No native dlclose. */
    if (!vehicle_native_withdraw(d)) {
        pthread_mutex_lock(&d->mutex);
        d->retain_native = 1;
        pthread_mutex_unlock(&d->mutex);
        cp_log_puts("dsicarplay=shutdown_retained reason=vehicle_source_withdraw");
        return NULL;
    }
    if (n->registered)
        n->unregister_service(&n->registration);
    dsicarplay_extension_withdraw(d);
    if (n->constructed)
        n->agent_shutdown(n->agent);
    if (!dsicarplay_extension_finish(d)) {
        cp_log_puts("dsicarplay=shutdown_retained reason=shared_service_detach");
        return NULL;
    }
    vehicle_native_finish(d);
    for (i = 0; i < WD_CLIENT_LIMIT; i++)
        if (d->clients[i].id)
            n->proxy_destroy(&d->clients[i].proxy);
    if (n->registration.tracked)
        n->registration_destroy(&n->registration);
    if (n->ao.control)
        n->shared_destroy(&n->ao);
    if (n->factory.control)
        n->shared_destroy(&n->factory);
    if (n->constructed)
        n->agent_destroy(n->agent);
    free(n->agent);
    free(n);
    d->native = NULL;
    if (name_detach(owner, 0) < 0) {
        cp_log_printf("dsicarplay=agent_owner_release_failed errno=%d retained_until_exit=1\n",
                      errno);
    }
    cp_log_puts("dsicarplay=worker_stopped");
    return NULL;
}
#endif
