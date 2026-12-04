#include "callback_gate.h"
#include "bt_bootstrap.h"
#include "bt_discovery.h"
#include "child_timer.h"
#include "child_session.h"
#include "p5092_child_registration.h"
#include "canonical_identity.h"
#include "dispatch_boundary.h"
#include "managed_profile.h"
#include "native_queue.h"
#include "p5092_intercepts.h"
#include "p5092_owner.h"
#include "p5092_child.h"
#include "p5092_runtime_abi.h"
#include "wireless_payload.h"
#include "../common/async_log.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include "p5092_runtime_fingerprint.h"
#include <time.h>
typedef void (*call0)(void *);
typedef void (*call1)(void *, uint32_t);
typedef void (*call2)(void *, uint32_t, uint32_t);
typedef void (*call3)(void *, uint32_t, uint32_t, uint32_t);
static uint32_t original[SI_INTERCEPT_COUNT];
static struct si_p5092_support support;
static struct si_p5092_owner_api prepared;
static struct si_p5092_owner_context owner_context;
static struct si_record_store records;
static struct si_p5092_child_native child_native;
static struct si_p5092_child child_backend;
static struct si_child_lifecycle child;
static struct si_child_timer child_timer;
static unsigned child_timer_initialized;
static struct si_child_session child_session;
static struct si_child_channel *child_transport;
static struct si_bt_bootstrap *bt_bootstrap;
static struct si_bt_event bt_offer;
static unsigned bt_present, bt_discovery_initialized;
static struct si_bt_discovery bt_discovery;
static struct si_bt_source bt_attempted, bt_announced_source;
static struct cp_bt_listener bt_announced;
static unsigned bt_announced_ready, autostart_inhibited;
/* Allow the authenticated BT discovery started by a manual selection to finish. */
enum { SI_EXPLICIT_DISCOVERY_WAIT_MS = 30000 };
static uint32_t pending_connect_id;
static uint64_t pending_connect_at;
/* Secondary USB observation for the canonical phone; native strings never move. */
static struct si_native_payload usb_observation;
static uint32_t usb_observation_id;
static unsigned usb_observation_valid;
/* Physical observation survives projection-list pruning until the real detach. */
static uint32_t usb_observed_device;
static uint64_t usb_observed_detection;
static unsigned usb_observed_valid;
static void usb_observation_restore(uint32_t requested);
static void usb_observation_prune(void);
static int bt_launch(uint32_t id, unsigned explicit_request);
static unsigned child_session_initialized, managed_usb;
static uint64_t child_requests;
static struct si_callback_command child_commands[SI_CALLBACK_QUEUE_CAPACITY];
static unsigned child_command_head, child_command_count;
/* Native payloads have stable addresses: never move live UnicodeString8. */
static struct si_native_payload child_payloads[SI_CALLBACK_QUEUE_CAPACITY];
static struct si_canonical_identity identity;
static struct si_callback_gate callbacks;
static struct si_native_scheduler scheduler;
static struct si_dispatch_boundary boundary;
static void *libraries[3];
static pthread_mutex_t snapshot_mutex = PTHREAD_MUTEX_INITIALIZER;
/* Foreign callbacks only inspect this value/pointer-identity snapshot. They
 * never inspect native strings, row vectors or mutable controller fields. */
static struct {
    void *controller, *states[SI_RUNTIME_NATIVE_STATE_COUNT];
    uint32_t current_id;
    uint64_t revision;
    unsigned bound, fault, stopping, closing;
} snapshot;
static unsigned installed;
static unsigned timer_source_ready(void) {
    unsigned ready;
    pthread_mutex_lock(&snapshot_mutex);
    ready = child_timer_initialized;
    pthread_mutex_unlock(&snapshot_mutex);
    return ready;
}
static int logger_fd = -1;
/* SI-thread diagnostics report transitions, not every drain/heartbeat. */
struct si_wait_trace {
    const char *stage;
    uint64_t epoch, generation;
    uint32_t id;
    int error;
};
static struct si_wait_trace child_binding_trace, bt_discovery_trace, bt_launch_trace;
static void wait_trace(struct si_wait_trace *trace, const char *scope, const char *stage,
                       uint32_t id, int error) {
    uint64_t epoch = bt_present ? bt_offer.source.epoch : 0;
    uint64_t generation = bt_present ? bt_offer.source.generation : 0;
    if (trace->stage && !strcmp(trace->stage, stage) && trace->epoch == epoch &&
        trace->generation == generation && trace->id == id && trace->error == error)
        return;
    trace->stage = stage;
    trace->epoch = epoch;
    trace->generation = generation;
    trace->id = id;
    trace->error = error;
    cp_log_printf("[si-%s] startup stage=%s errno=%d id=%u bt_present=%u callback_mode=%u "
                  "child_phase=%u epoch=%llu generation=%llu\n",
                  scope, stage, error, id, bt_present, (unsigned)callbacks.mode,
                  (unsigned)child.phase, (unsigned long long)epoch, (unsigned long long)generation);
}
static uint32_t word(const void *object, size_t offset) {
    uint32_t value;
    memcpy(&value, (const unsigned char *)object + offset, sizeof(value));
    return value;
}
static void *pointer(const void *object, size_t offset) {
    return (void *)(uintptr_t)word(object, offset);
}
static int bound(void) {
    int result;
    pthread_mutex_lock(&snapshot_mutex);
    result = snapshot.bound && !snapshot.stopping;
    pthread_mutex_unlock(&snapshot_mutex);
    return result;
}
static int closing(void) {
    unsigned result;
    pthread_mutex_lock(&snapshot_mutex);
    result = snapshot.closing || snapshot.fault;
    pthread_mutex_unlock(&snapshot_mutex);
    return result;
}
static int on_si(void) {
    return bound() && pthread_equal(boundary.event_thread, pthread_self());
}
static void fault(const char *operation) {
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.fault = 1;
    pthread_mutex_unlock(&snapshot_mutex);
    cp_log_printf("[si-wireless] refusing unsafe operation: %s\n", operation);
}
static int string_copy(const void *string, unsigned char *bytes, size_t capacity, size_t *size) {
    return si_native_string_utf8_copy(&support.strings, string, bytes, capacity, size);
}
static void assign_address(void *string, const char *address) {
    if (!si_native_string_address(&support.strings, string, address))
        fault("canonical address assignment");
}
/* Native strings are copied once per row. Comparisons below use owned bytes;
 * no additional firmware calls run inside the pairwise comparison loop. */
enum { SI_IDENTITY_TRACE_ROWS = 32, SI_IDENTITY_TRACE_ADDRESS_BYTES = 128 };
struct si_identity_trace_value {
    uint32_t id, connection, method;
    unsigned serial_read, address_read, canonical;
    size_t serial_size, address_size;
    unsigned char serial[CP_BT_SERIAL_MAX_BYTES], address[SI_IDENTITY_TRACE_ADDRESS_BYTES];
};
static struct si_identity_trace_value published_identity[SI_IDENTITY_TRACE_ROWS];
static struct si_identity_trace_value publication_rows[SI_IDENTITY_TRACE_ROWS];
static unsigned published_identity_next, identity_publication_busy;
static uint64_t diagnostic_monotonic_ms(void);
static void identity_trace_read(struct si_identity_trace_value *value, uint32_t id,
                                const struct si_native_payload *payload) {
    char digest[SI_MD5_ADDRESS_BYTES + 1];
    memset(value, 0, sizeof(*value));
    value->id = id;
    value->connection = payload->connection;
    value->method = payload->method;
    value->serial_read = identity.api.utf8_copy(payload->serial, value->serial,
                                                sizeof(value->serial), &value->serial_size);
    value->address_read = identity.api.utf8_copy(payload->address, value->address,
                                                 sizeof(value->address), &value->address_size);
    value->canonical =
        value->serial_read && value->serial_size && value->address_read &&
        value->address_size == SI_MD5_ADDRESS_BYTES &&
        si_md5_address(&identity.api.md5, value->serial, value->serial_size, digest) &&
        !memcmp(value->address, digest, SI_MD5_ADDRESS_BYTES);
}
static int identity_serial_equal(const struct si_identity_trace_value *a,
                                 const struct si_identity_trace_value *b) {
    return a->serial_read && b->serial_read && a->serial_size && a->serial_size == b->serial_size &&
           !memcmp(a->serial, b->serial, a->serial_size);
}
static int identity_address_equal(const struct si_identity_trace_value *a,
                                  const struct si_identity_trace_value *b) {
    return a->address_read && b->address_read && a->address_size &&
           a->address_size == b->address_size && !memcmp(a->address, b->address, a->address_size);
}
static void identity_trace_resolved(const struct si_identity_trace_value *before, uint32_t id,
                                    const struct si_native_payload *payload) {
    struct si_identity_trace_value value, row;
    const struct si_identity_resolution *trace = &identity.resolution;
    const struct si_native_record *record = records.api.find(records.proxy, id);
    identity_trace_read(&value, id, payload);
    memset(&row, 0, sizeof(row));
    if (record) {
        identity_trace_read(&row, record->id, &record->payload);
    }
    cp_log_printf(
        "[si-wireless] identity_resolve source=%s reason=%s id=%u connection=%u method=0x%x "
        "hash_called=%u hash_canonical=%u lookup_seen=%u lookup_id=%u "
        "native_attached_called=%u attached_result=%u serial_read=%u serial_bytes=%u "
        "key_read=%u key_bytes=%u key_canonical=%u input_key_read=%u input_key_bytes=%u "
        "input_key_same=%u row_present=%u row_serial_same=%u row_key_same=%u mono_ms=%llu\n",
        trace->canonical ? "canonical" : "stock", trace->reason, id, value.connection, value.method,
        trace->hash_called, trace->hash_canonical, trace->lookup_seen, trace->lookup_id,
        trace->native_attached_called, trace->attached_result, value.serial_read,
        (unsigned)value.serial_size, value.address_read, (unsigned)value.address_size,
        value.canonical, before->address_read, (unsigned)before->address_size,
        identity_address_equal(before, &value), record != NULL, identity_serial_equal(&value, &row),
        identity_address_equal(&value, &row), (unsigned long long)diagnostic_monotonic_ms());
}
/* Called at the complete native DSI publication entry, including stock USB
 * producers. Its vector/count offsets are relative to DataProxy's list object. */
static void identity_trace_publication(const void *list, unsigned validity) {
    unsigned count = word(list, SI_RUNTIME_ROW_COUNT_OFFSET - SI_RUNTIME_DISCOVERED_LIST_OFFSET);
    unsigned capacity =
        word(list, SI_RUNTIME_ROW_CAPACITY_OFFSET - SI_RUNTIME_DISCOVERED_LIST_OFFSET);
    const void *rows =
        pointer(list, SI_RUNTIME_ROW_POINTER_OFFSET - SI_RUNTIME_DISCOVERED_LIST_OFFSET);
    unsigned scan = count < SI_IDENTITY_TRACE_ROWS ? count : SI_IDENTITY_TRACE_ROWS;
    cp_log_printf("[si-wireless] identity_list rows=%u validity=%u scan_limit=%u mono_ms=%llu\n",
                  count, validity, SI_IDENTITY_TRACE_ROWS,
                  (unsigned long long)diagnostic_monotonic_ms());
    if (count > capacity || (count && !rows)) {
        cp_log_puts("[si-wireless] identity_list stage=unreadable_vector\n");
        return;
    }
    memset(publication_rows, 0, sizeof(publication_rows));
    for (unsigned i = 0; i < scan; ++i) {
        const struct si_native_record *record = pointer(rows, i * sizeof(uint32_t));
        if (record) {
            identity_trace_read(&publication_rows[i], record->id, &record->payload);
        }
    }
    for (unsigned i = 0; i < scan; ++i) {
        struct si_identity_trace_value *value = &publication_rows[i], *previous = NULL;
        unsigned same_serial = 0, same_key = 0, id_seen = 0, id_serial_same = 0;
        for (unsigned j = 0; j < scan; ++j) {
            if (i != j) {
                same_serial += identity_serial_equal(value, &publication_rows[j]);
                same_key += identity_address_equal(value, &publication_rows[j]);
            }
        }
        for (unsigned j = 0; j < SI_IDENTITY_TRACE_ROWS; ++j) {
            struct si_identity_trace_value *known = &published_identity[j];
            if (known->serial_read && known->id == value->id) {
                id_seen = 1;
                id_serial_same |= identity_serial_equal(value, known);
            }
            if (identity_serial_equal(value, known)) {
                previous = known;
            }
        }
        cp_log_printf("[si-wireless] identity_publish id=%u connection=%u method=0x%x "
                      "serial_read=%u serial_bytes=%u key_read=%u key_bytes=%u key_canonical=%u "
                      "same_serial_rows=%u same_key_rows=%u previous_present=%u previous_id=%u "
                      "previous_connection=%u previous_key_same=%u previous_key_comparable=%u "
                      "id_seen=%u id_serial_same=%u\n",
                      value->id, value->connection, value->method, value->serial_read,
                      (unsigned)value->serial_size, value->address_read,
                      (unsigned)value->address_size, value->canonical, same_serial, same_key,
                      previous != NULL, previous ? previous->id : 0,
                      previous ? previous->connection : 0,
                      previous && identity_address_equal(value, previous),
                      previous && previous->address_read && value->address_read &&
                          previous->address_size && value->address_size,
                      id_seen, id_serial_same);
    }
    /* Update history after the complete list has been compared, so two rows in
     * this publication cannot masquerade as an earlier publication. */
    for (unsigned i = 0; i < scan; ++i) {
        struct si_identity_trace_value *value = &publication_rows[i], *previous = NULL;
        for (unsigned j = 0; j < SI_IDENTITY_TRACE_ROWS; ++j) {
            if (identity_serial_equal(value, &published_identity[j])) {
                previous = &published_identity[j];
            }
        }
        if (value->serial_read && value->serial_size && value->address_read &&
            value->address_size) {
            if (!previous) {
                previous = &published_identity[published_identity_next];
                published_identity_next = (published_identity_next + 1) % SI_IDENTITY_TRACE_ROWS;
            }
            *previous = *value;
        }
    }
    memset(publication_rows, 0, sizeof(publication_rows));
}
static void hook_publish_list(void *publisher, const void *list, unsigned validity) {
    if (on_si() && !identity_publication_busy &&
        publisher == pointer(owner_context.controller, SI_RUNTIME_CONTROLLER_PUBLISHER_OFFSET) &&
        list == (unsigned char *)records.proxy + SI_RUNTIME_DISCOVERED_LIST_OFFSET) {
        identity_publication_busy = 1;
        identity_trace_publication(list, validity);
        identity_publication_busy = 0;
    }
    ((void (*)(void *, const void *, unsigned))(uintptr_t)original[SI_INTERCEPT_PUBLISH_LIST])(
        publisher, list, validity);
}

static int make_payload(void *context, struct si_native_payload *payload,
                        const struct si_wireless_identity *phone) {
    (void)context;
    return si_wireless_payload_make(&support, payload, phone);
}
static void destroy_payload(void *context, struct si_native_payload *payload) {
    (void)context;
    si_wireless_payload_destroy(&support, payload);
}
static int resolve_payload(void *context, struct si_native_payload *payload, uint32_t *id) {
    (void)context;
    struct si_identity_trace_value before;
    identity_trace_read(&before, 0, payload);
    int resolved = si_canonical_resolve(&identity, records.proxy, payload, 1, id);
    if (resolved) {
        identity_trace_resolved(&before, *id, payload);
    }
    return resolved;
}
static int same_row(void *context, uint32_t id, const struct si_wireless_identity *session) {
    const struct si_native_record *row = records.api.find(records.proxy, id);
    unsigned char serial[CP_BT_SERIAL_MAX_BYTES], address[SI_MD5_ADDRESS_BYTES];
    char expected[SI_MD5_ADDRESS_BYTES + 1];
    size_t serial_size, address_size;
    (void)context;
    return row && (row->payload.method & SI_NATIVE_METHOD_CARPLAY) &&
           string_copy(row->payload.serial, serial, sizeof(serial), &serial_size) &&
           serial_size == session->serial_size && !memcmp(serial, session->serial, serial_size) &&
           si_md5_address(&support.md5, serial, serial_size, expected) &&
           string_copy(row->payload.address, address, sizeof(address), &address_size) &&
           address_size == SI_MD5_ADDRESS_BYTES && !memcmp(address, expected, address_size);
}
static void publish_list(void *context) {
    (void)context;
    ((void (*)(void *, const void *, unsigned))SI_RUNTIME_PUBLISH_LIST_ADDRESS)(
        pointer(owner_context.controller, SI_RUNTIME_CONTROLLER_PUBLISHER_OFFSET),
        (unsigned char *)records.proxy + SI_RUNTIME_DISCOVERED_LIST_OFFSET, SI_RUNTIME_LIST_VALID);
}
static int wake(void *context) {
    (void)context;
    return si_native_scheduler_wake(&scheduler);
}
static void sync_snapshot(void) {
    unsigned i;
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.revision = callbacks.revision;
    snapshot.current_id = callbacks.mode == SI_CALLBACK_OWNER_SI_CHILD
                              ? child.selection.device
                              : word(records.proxy, SI_OWNER_DEVICE_OFFSET);
    for (i = 0; i < SI_RUNTIME_NATIVE_STATE_COUNT; i++)
        snapshot.states[i] = pointer(owner_context.controller,
                                     SI_RUNTIME_CONTROLLER_STATES_OFFSET + i * sizeof(uint32_t));
    pthread_mutex_unlock(&snapshot_mutex);
}
static int wireless_running(void);
static uint32_t running_wireless_id(void);
static int keep_running_wireless(const char *operation, uint32_t incoming_id);
static uint64_t diagnostic_monotonic_ms(void);
static void autoconnect_intent(unsigned blocked, const char *reason, uint32_t id) {
    pending_connect_at = 0;
    if (autostart_inhibited != blocked) {
        cp_log_printf(
            "[si-wireless] autoconnect_intent blocked=%u reason=%s device=%u mono_ms=%llu\n",
            blocked, reason, id, (unsigned long long)diagnostic_monotonic_ms());
    }
    autostart_inhibited = blocked;
}
/* Before stock takes native ownership (USB connect, USB CarPlay row, factory/
 * finalize/update job), invalidate ordinary callbacks captured under the
 * previous revision and republish the current device for foreign callers. */
static int native_handover(void) {
    if (!si_callback_gate_advance_mode(&callbacks, SI_CALLBACK_OWNER_NATIVE, UINT32_MAX)) {
        fault("native handover");
        return 0;
    }
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.revision = callbacks.revision;
    snapshot.current_id = word(records.proxy, SI_OWNER_DEVICE_OFFSET);
    pthread_mutex_unlock(&snapshot_mutex);
    return 1;
}
static uint64_t diagnostic_monotonic_ms(void);
static const char *child_command_name(enum si_callback_kind kind) {
    switch (kind) {
    case SI_CALLBACK_MMI_CONNECT:
        return "mmi_connect";
    case SI_CALLBACK_MMI_DISCONNECT:
        return "mmi_disconnect";
    case SI_CALLBACK_MMI_DISCONNECT_CURRENT:
        return "mmi_disconnect_current";
    case SI_CALLBACK_FACTORY_REQUEST:
        return "factory_request";
    case SI_CALLBACK_FACTORY_JOB:
        return "factory_job";
    case SI_CALLBACK_FINALIZE_JOB:
        return "finalize_job";
    case SI_CALLBACK_UPDATE_JOB:
        return "update_job";
    case SI_CALLBACK_REMOVE_ROW:
        return "remove_row";
    case SI_CALLBACK_UPSERT_ROW:
        return "upsert_row";
    case SI_CALLBACK_DEVICE_CHANGE:
        return "device_change";
    default:
        return "none";
    }
}
static int child_stop_request(const char *reason, enum si_callback_kind kind, uint32_t first,
                              uint32_t second) {
    if (!child.stop_sent && child.phase != SI_CHILD_IDLE && child.phase != SI_CHILD_CLEANUP) {
        cp_log_printf(
            "[si-child] stop cause reason=%s kind=%s first=%u second=%u "
            "launch=%llu revision=%llu phase=%u session_phase=%u queued=%u mono_ms=%llu\n",
            reason, child_command_name(kind), first, second,
            (unsigned long long)child.identity.launch, (unsigned long long)child.identity.revision,
            (unsigned)child.phase, (unsigned)child_session.phase, child_command_count,
            (unsigned long long)diagnostic_monotonic_ms());
    }
    return si_child_session_stop(&child_session);
}
/* New connect is admission only. Existing ownership is ended by a separate
 * disconnect/teardown, never by a request to connect a different device. */
static int child_connect_held(void) {
    return child_session_initialized && child_session.phase != SI_CHILD_SESSION_IDLE &&
           child_session.phase != SI_CHILD_SESSION_CLEANUP;
}
static int keep_connect_owner(uint32_t id, uint32_t app) {
    if (!child_connect_held()) {
        return 0;
    }
    uint32_t active = child.selection.device;
    cp_log_printf(
        "[si-wireless] connect_request action=ignored reason=owner_held "
        "incoming_id=%u app=%u active_id=%u child_phase=%u session_phase=%u mono_ms=%llu\n",
        id, app, active, (unsigned)child.phase, (unsigned)child_session.phase,
        (unsigned long long)diagnostic_monotonic_ms());
    return 1;
}
static void stock_callback(void *context, enum si_callback_kind kind, uint32_t first,
                           uint32_t second) {
    void *controller = owner_context.controller;
    (void)context;
    if (kind == SI_CALLBACK_MMI_CONNECT || kind == SI_CALLBACK_MMI_DISCONNECT ||
        kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT) {
        pending_connect_at = 0;
    }
    if (kind == SI_CALLBACK_MMI_CONNECT && keep_connect_owner(first, second)) {
        return;
    }
    if (kind == SI_CALLBACK_MMI_CONNECT || kind == SI_CALLBACK_MMI_DISCONNECT ||
        kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT || kind == SI_CALLBACK_FACTORY_REQUEST ||
        kind == SI_CALLBACK_FACTORY_JOB || kind == SI_CALLBACK_FINALIZE_JOB ||
        kind == SI_CALLBACK_UPDATE_JOB || kind == SI_CALLBACK_DEVICE_CHANGE) {
        const char *name = child_command_name(kind);
        cp_log_printf("[si-wireless] native_command kind=%s first=%u second=%u current_id=%u "
                      "child_phase=%u mono_ms=%llu\n",
                      name, first, second, word(records.proxy, SI_OWNER_DEVICE_OFFSET),
                      (unsigned)child.phase, (unsigned long long)diagnostic_monotonic_ms());
    }
    if (kind == SI_CALLBACK_MMI_CONNECT || kind == SI_CALLBACK_MMI_DISCONNECT ||
        kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT) {
        if (kind == SI_CALLBACK_MMI_CONNECT) {
            const struct si_native_record *selected = records.api.find(records.proxy, first);
            if (!selected && second == SI_OWNER_APP_CARPLAY) {
                cp_log_printf("[si-wireless] connect_request stage=no_live_row requested_id=%u "
                              "bt_present=%u autostart_inhibited=%u\n",
                              first, bt_present, autostart_inhibited);
                pending_connect_id = first;
                pending_connect_at = diagnostic_monotonic_ms();
                return; /* Match only this requested ID after authenticated discovery. */
            }
            if (selected && second <= SI_RUNTIME_NATIVE_APP_MAX) {
                autoconnect_intent(0, "mmi_connect", first);
            }
            if (selected && second == SI_OWNER_APP_CARPLAY) {
                ((call2)SI_RUNTIME_FLAGS_CLEAR_ADDRESS)(records.proxy, first,
                                                        SI_RUNTIME_FLAG_DEACTIVATED);
            }
        } else if (first && first == word(records.proxy, SI_OWNER_DEVICE_OFFSET)) {
            autoconnect_intent(1, "mmi_disconnect", first);
        }
        if (bt_discovery_initialized && si_bt_discovery_owns(&bt_discovery, first)) {
            if (kind == SI_CALLBACK_MMI_CONNECT) {
                if (second == SI_OWNER_APP_CARPLAY) {
                    ((call2)SI_RUNTIME_FLAGS_CLEAR_ADDRESS)(records.proxy, first,
                                                            SI_RUNTIME_FLAG_DEACTIVATED);
                    bt_launch(first, 1);
                }
            } else {
                ((call2)SI_RUNTIME_FLAGS_SET_ADDRESS)(records.proxy, first,
                                                      SI_RUNTIME_FLAG_DEACTIVATED);
            }
            publish_list(NULL);
            return; /* Managed WLAN never falls through to stock DIO launch. */
        }
        if (kind == SI_CALLBACK_MMI_CONNECT) {
            if (second > SI_RUNTIME_NATIVE_APP_MAX || !native_handover()) {
                return;
            }
            ((call2)(uintptr_t)original[SI_INTERCEPT_MMI_CONNECT])(controller, first, second);
        } else if (kind == SI_CALLBACK_MMI_DISCONNECT) {
            ((call1)(uintptr_t)original[SI_INTERCEPT_MMI_DISCONNECT])(controller, first);
        } else if (word(records.proxy, SI_OWNER_DEVICE_OFFSET) == first) {
            ((call0)(uintptr_t)original[SI_INTERCEPT_MMI_DISCONNECT_CURRENT])(controller);
        }
        return;
    }
    if (kind == SI_CALLBACK_FACTORY_REQUEST || kind == SI_CALLBACK_FACTORY_JOB ||
        kind == SI_CALLBACK_FINALIZE_JOB || kind == SI_CALLBACK_UPDATE_JOB) {
        if (kind == SI_CALLBACK_FACTORY_REQUEST && (int32_t)first <= 0)
            return; /* Same no-op condition as the original front door. */
        unsigned slot = kind == SI_CALLBACK_FACTORY_REQUEST ? SI_INTERCEPT_FACTORY_REQUEST
                        : kind == SI_CALLBACK_FACTORY_JOB   ? SI_INTERCEPT_FACTORY_JOB
                        : kind == SI_CALLBACK_FINALIZE_JOB  ? SI_INTERCEPT_FINALIZE_JOB
                                                            : SI_INTERCEPT_UPDATE_JOB;
        if (!native_handover()) {
            return;
        }
        ((call1)(uintptr_t)original[slot])(controller, first);
        return;
    }
    switch (kind) {
    case SI_CALLBACK_TIMER:
        ((void (*)(void *, const uint32_t *, const uint32_t *))(
            uintptr_t)original[SI_INTERCEPT_TIMER])(controller, &first, &second);
        break;
    case SI_CALLBACK_WATCHDOG:
        ((void (*)(void *, uint32_t, const uint32_t *))(uintptr_t)original[SI_INTERCEPT_WATCHDOG])(
            controller, first, &second);
        break;
    case SI_CALLBACK_APP_STATE:
        /* P5092 Running::onEvent_appState(0x186af0) invokes launch at
         * 0x186e84 for PREPARED without first storing that event in core state.
         * Admit PREPARING only within this real, synchronous delivery. */
        child_backend.usb_prepared_delivery = first == SI_RUNTIME_APP_PREPARED;
        ((void (*)(void *, const uint32_t *))(uintptr_t)original[SI_INTERCEPT_APP_STATE])(
            controller, &first);
        child_backend.usb_prepared_delivery = 0;
        break;
    case SI_CALLBACK_PROCESS_DEAD:
        ((call1)(uintptr_t)original[SI_INTERCEPT_PROCESS_DEAD])(controller, first);
        break;
    case SI_CALLBACK_SERVICE_JOB:
        ((call0)(uintptr_t)original[SI_INTERCEPT_SERVICE_JOB])(controller);
        break;
    case SI_CALLBACK_LOGS_WRITTEN:
        if (first < SI_RUNTIME_NATIVE_STATE_COUNT) {
            void *state =
                pointer(controller, SI_RUNTIME_CONTROLLER_STATES_OFFSET + first * sizeof(uint32_t));
            if (state)
                ((call0)(uintptr_t)original[SI_INTERCEPT_LOGS_WRITTEN])(state);
        }
        break;
    case SI_CALLBACK_APP_RUN_MODE:
        ((call1)(uintptr_t)original[SI_INTERCEPT_APP_RUN_MODE])(controller, first);
        break;
    case SI_CALLBACK_SET_STATE:
        ((call1)(uintptr_t)original[SI_INTERCEPT_SET_STATE])(controller, first);
        break;
    case SI_CALLBACK_DEVICE_CHANGE:
        ((call2)(uintptr_t)original[SI_INTERCEPT_DEVICE_CHANGE])(controller, first, second);
        break;
    default:
        fault("unknown native callback");
        break;
    }
}
static void child_bind_session(void);
static void child_enqueue(enum si_callback_kind kind, uint32_t first, uint32_t second,
                          const struct si_native_payload *payload) {
    if (!on_si() || !child_session_initialized) {
        fault("child control owner");
        return;
    }
    if (kind == SI_CALLBACK_MMI_CONNECT) {
        if (keep_connect_owner(first, second)) {
            return;
        }
        /* At most one next target belongs to this cleanup. A burst must not
         * leave delayed connects that stop or revive a later session. */
        for (unsigned i = 0; i < child_command_count; i++) {
            unsigned at = (child_command_head + i) % SI_CALLBACK_QUEUE_CAPACITY;
            if (child_commands[at].kind == SI_CALLBACK_MMI_CONNECT) {
                cp_log_puts("[si-wireless] connect_request action=ignored reason=target_pending\n");
                return;
            }
        }
    }
    if (kind == SI_CALLBACK_DEVICE_CHANGE && keep_running_wireless("device_change", first)) {
        return;
    }
    if (kind == SI_CALLBACK_DEVICE_CHANGE && child_connect_held() &&
        first != child.selection.device) {
        return;
    }
    if ((kind == SI_CALLBACK_MMI_DISCONNECT || kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT) &&
        child_connect_held() && first != child.selection.device) {
        const struct si_native_record *foreign = records.api.find(records.proxy, first);
        if (foreign && foreign->payload.connection == SI_NATIVE_CONNECTION_USB) {
            ((call2)SI_RUNTIME_FLAGS_SET_ADDRESS)(records.proxy, first,
                                                  SI_RUNTIME_FLAG_DEACTIVATED);
            publish_list(NULL);
        }
        return; /* HMI auto-activation may deactivate the newly discovered phone. */
    }
    if ((kind == SI_CALLBACK_MMI_DISCONNECT || kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT) &&
        first == child.selection.device) {
        autoconnect_intent(1, "mmi_disconnect", first);
    }
    if (child_command_count == SI_CALLBACK_QUEUE_CAPACITY) {
        if (kind == SI_CALLBACK_MMI_CONNECT) {
            cp_log_puts("[si-wireless] connect_request action=ignored reason=control_queue_full\n");
            return;
        }
        child_stop_request("control_queue_full", kind, first, second);
        fault("child control queue");
        return;
    }
    if (kind == SI_CALLBACK_FACTORY_REQUEST && (int32_t)first <= 0)
        return;
    unsigned index = (child_command_head + child_command_count) % SI_CALLBACK_QUEUE_CAPACITY;
    struct si_callback_command *command = &child_commands[index];
    if (payload) {
        struct si_native_payload *copy = &child_payloads[index];
        memset(copy, 0, sizeof(*copy)); /* Fresh or fully destroyed slot only. */
        support.string_construct(copy->name);
        support.string_construct(copy->serial);
        support.string_construct(copy->address);
        support.string_construct(copy->app_address);
        records.api.copy_payload(copy, payload);
    }
    command->kind = kind;
    command->first = first;
    command->second = second;
    ++child_command_count;
    if (!child_stop_request("control_command", kind, first, second)) {
        fault("child control stop");
    }
}
static void child_control(void *context, enum si_callback_kind kind, uint32_t first,
                          uint32_t second) {
    (void)context;
    child_enqueue(kind, first, second, NULL);
}
static void child_replay(void) {
    if (closing() || !child_command_count || callbacks.mode != SI_CALLBACK_OWNER_NATIVE ||
        child.phase != SI_CHILD_IDLE || child_session.phase != SI_CHILD_SESSION_IDLE)
        return;
    const struct si_callback_command command = child_commands[child_command_head];
    cp_log_printf("[si-child] replay kind=%s first=%u second=%u queued=%u mono_ms=%llu\n",
                  child_command_name(command.kind), command.first, command.second,
                  child_command_count, (unsigned long long)diagnostic_monotonic_ms());
    if (command.kind == SI_CALLBACK_UPSERT_ROW) {
        struct si_native_payload *payload = &child_payloads[child_command_head];
        if (si_records_upsert(&records, command.first, payload, 0) == SI_RECORD_FAILED)
            fault("deferred USB row upsert");
        si_wireless_payload_destroy(&support, payload);
    }
    child_command_head = (child_command_head + 1) % SI_CALLBACK_QUEUE_CAPACITY;
    --child_command_count;
    if (command.kind == SI_CALLBACK_MMI_CONNECT) {
        usb_observation_restore(command.first);
    }
    if (command.kind == SI_CALLBACK_REMOVE_ROW)
        records.api.remove(records.proxy, command.first);
    else if (command.kind != SI_CALLBACK_UPSERT_ROW)
        stock_callback(NULL, command.kind, command.first, command.second);
    if (child_command_count && !wake(NULL))
        fault("child control replay wake");
}
/* SI-only owned bootstrap retention. Discovery requires an accepted offer;
 * every CBT1 offer is SI-owned. */
static int child_wifi_owned(void) {
    return child_session_initialized && child_session.phase == SI_CHILD_SESSION_ACTIVE &&
           child.selection.transport == SI_CHILD_WLAN && child.phase == SI_CHILD_RUNNING;
}
static int wireless_running(void) {
    return child_wifi_owned();
}
static uint32_t running_wireless_id(void) {
    return child_wifi_owned() ? child.selection.device : UINT32_MAX;
}
static int keep_running_wireless(const char *operation, uint32_t incoming_id) {
    if (!wireless_running()) {
        return 0;
    }
    uint32_t active_id = running_wireless_id();
    cp_log_printf("[si-wireless] transport_request action=ignored reason=wireless_running "
                  "operation=%s incoming_id=%u active_id=%u mono_ms=%llu\n",
                  operation, incoming_id, active_id, (unsigned long long)diagnostic_monotonic_ms());
    return 1;
}
/* Physical inventory is independent of the projection row. Stock removal
 * retires this detection ID even when our active WLAN row has another ID. */
static int usb_detection_present(uint64_t detection) {
    void *module = (unsigned char *)owner_context.controller + SI_RUNTIME_USB_DISCOVERY_OFFSET;
    if (pointer(module, SI_RUNTIME_USB_DISCOVERY_PROXY_OFFSET) != records.proxy) {
        return -1;
    }
    unsigned count = word(module, SI_RUNTIME_USB_DISCOVERY_COUNT_OFFSET);
    void **rows = pointer(module, SI_RUNTIME_USB_DISCOVERY_ROWS_OFFSET);
    if (count > SI_RUNTIME_USB_DISCOVERY_LIMIT || (count && !rows)) {
        return -1;
    }
    for (unsigned i = 0; i < count; i++) {
        uint64_t current;
        if (!rows[i]) {
            return -1;
        }
        memcpy(&current, rows[i], sizeof(current));
        if (current == detection) {
            return 1;
        }
    }
    return 0;
}
static void usb_observation_clear(void) {
    if (!usb_observation_valid) {
        return;
    }
    si_wireless_payload_destroy(&support, &usb_observation);
    usb_observation_valid = 0;
}
static void usb_observation_save(uint32_t id, const struct si_native_payload *payload) {
    usb_observation_clear();
    memset(&usb_observation, 0, sizeof(usb_observation));
    support.string_construct(usb_observation.name);
    support.string_construct(usb_observation.serial);
    support.string_construct(usb_observation.address);
    support.string_construct(usb_observation.app_address);
    records.api.copy_payload(&usb_observation, payload);
    usb_observation_id = id;
    usb_observation_valid = 1;
    cp_log_printf("[si-wireless] usb_observation action=retained device=%u\n", id);
}
static void usb_observation_prune(void) {
    if (usb_observation_valid && usb_detection_present(usb_observation.detection_id) == 0) {
        cp_log_printf("[si-wireless] usb_observation action=removed device=%u reason=detached\n",
                      usb_observation_id);
        usb_observation_clear();
    }
}
static void usb_observation_restore(uint32_t requested) {
    if (!usb_observation_valid || callbacks.mode != SI_CALLBACK_OWNER_NATIVE ||
        child.phase != SI_CHILD_IDLE || child_session.phase != SI_CHILD_SESSION_IDLE ||
        (requested != UINT32_MAX && requested != usb_observation_id)) {
        return;
    }
    int present = usb_detection_present(usb_observation.detection_id);
    if (present <= 0) {
        if (!present) {
            usb_observation_clear();
        }
        return;
    }
    if (si_records_upsert(&records, usb_observation_id, &usb_observation, 0) == SI_RECORD_FAILED) {
        fault("USB observation restore");
        return;
    }
    cp_log_printf("[si-wireless] usb_observation action=materialized device=%u\n",
                  usb_observation_id);
    usb_observation_clear();
    publish_list(NULL);
}
static void bt_release_offer(void) {
    /* A validated STARTED may already be queued by the owned COMM reply.
     * Consume it before deciding whether bootstrap loss aborts startup. */
    si_callback_gate_drain(&callbacks);
    if (child_wifi_owned()) {
        cp_log_printf(
            "[si-child] BT bootstrap released reason=wifi_owned launch=%llu revision=%llu\n",
            (unsigned long long)child.identity.launch, (unsigned long long)child.identity.revision);
    }
    bt_present = 0;
    memset(&bt_offer, 0, sizeof(bt_offer));
    if (child_session_initialized && child.selection.transport == SI_CHILD_WLAN &&
        child.phase != SI_CHILD_IDLE && !child_wifi_owned() &&
        !child_stop_request("bt_source_lost", SI_CALLBACK_COUNT, 0, 0)) {
        fault("BT bootstrap loss stop");
    }
}
static void bt_drain(void) {
    if (!bt_bootstrap)
        return;
    if (bt_present && !si_bt_bootstrap_current(bt_bootstrap, &bt_offer.source)) {
        bt_release_offer();
    }
    struct si_bt_event event;
    while (si_bt_bootstrap_take(bt_bootstrap, &event)) {
        if (event.kind == SI_BT_OFFER && !closing() &&
            si_bt_bootstrap_current(bt_bootstrap, &event.source)) {
            if (bt_present) {
                si_callback_gate_drain(&callbacks);
            }
            if (bt_present && child_session_initialized &&
                child.selection.transport == SI_CHILD_WLAN && child.phase != SI_CHILD_IDLE &&
                !child_wifi_owned() &&
                !child_stop_request("bt_source_replaced", SI_CALLBACK_COUNT, 0, 0)) {
                fault("BT bootstrap replacement stop");
                continue;
            }
            bt_offer = event;
            bt_present = 1;
            /* Worker revalidates before ACK; native WLAN code must also check
             * accepted/current at use time, not trust this cached flag. */
            si_bt_bootstrap_accept(bt_bootstrap, &event.source);
            cp_log_printf("[si-bt] bootstrap retained peer_pid=%ld epoch=%llu generation=%llu\n",
                          (long)event.source.process.peer.pid,
                          (unsigned long long)event.source.epoch,
                          (unsigned long long)event.source.generation);
        } else if (event.kind == SI_BT_LOST && bt_present &&
                   event.source.epoch == bt_offer.source.epoch) {
            bt_release_offer();
        }
    }
}
static int bt_source_live(void *context, const struct si_bt_source *source) {
    (void)context;
    return bt_bootstrap && !closing() && si_bt_bootstrap_current(bt_bootstrap, source) &&
           si_bt_bootstrap_accepted(bt_bootstrap, source);
}
static void bt_reconcile(void) {
    if (!bt_discovery_initialized)
        return;
    unsigned mutable =
        !closing() && callbacks.mode == SI_CALLBACK_OWNER_NATIVE && child.phase == SI_CHILD_IDLE;
    if (!si_bt_discovery_update(&bt_discovery, bt_present ? &bt_offer : NULL) ||
        !si_bt_discovery_poll(&bt_discovery, mutable))
        fault("BT discovery row reconciliation");
    if (bt_present) {
        const char *stage = !bt_source_live(NULL, &bt_offer.source)
                                ? "discovery_bootstrap_not_accepted"
                            : !mutable                   ? "discovery_owner_busy"
                            : !bt_discovery.materialized ? "discovery_no_wlan_row"
                                                         : "discovery_ready";
        wait_trace(&bt_discovery_trace, "bt", stage, bt_discovery.id, 0);
    }
}
static void bt_reverse(void) {
    if (!bt_present || !bt_source_live(NULL, &bt_offer.source)) {
        memset(&bt_announced, 0, sizeof(bt_announced));
        bt_announced_ready = 0;
        return;
    }
    if (bt_announced.launch &&
        (bt_announced_source.epoch != bt_offer.source.epoch ||
         bt_announced_source.generation != bt_offer.source.generation ||
         !cp_process_identity_same(&bt_announced_source.process, &bt_offer.source.process))) {
        memset(&bt_announced, 0, sizeof(bt_announced));
        bt_announced_ready = 0;
    }
    struct cp_bt_listener listener;
    unsigned ready = 0;
    int available =
        child_session_initialized && child_transport &&
        child_session.phase == SI_CHILD_SESSION_ACTIVE &&
        child.selection.transport == SI_CHILD_WLAN &&
        (child.phase == SI_CHILD_INITIALIZED || child.phase == SI_CHILD_RUNNING) &&
        child.selection.epoch == bt_offer.source.epoch &&
        child.selection.generation == bt_offer.source.generation &&
        si_child_transport_listener(child_transport, &child.identity, &listener, &ready);
    if (!available) {
        if (!bt_announced.launch || !bt_announced_ready)
            return;
        listener = bt_announced;
        listener.port = 0;
        memset(listener.public_key, 0, sizeof(listener.public_key));
    }
    if (bt_announced.launch && bt_announced_ready == ready &&
        cp_bt_listener_same(&bt_announced, &listener))
        return;
    if (!si_bt_bootstrap_listener(bt_bootstrap, &bt_offer.source, &listener, ready)) {
        /* A concurrent source loss is expected; other refusal must not leave
         * Bluetooth using a ready endpoint while its SI session is stopping. */
        if (bt_source_live(NULL, &bt_offer.source))
            fault("BT reverse listener status");
        return;
    }
    bt_announced_source = bt_offer.source;
    bt_announced = listener;
    bt_announced_ready = ready;
    cp_log_printf("[si-bt] manager_listener peer_pid=%lu launch=%llu ready=%u\n",
                  (unsigned long)listener.pid, (unsigned long long)listener.launch, ready);
}
static void drain(void *context) {
    (void)context;
    if (!on_si()) {
        fault("drain outside SI");
        return;
    }
    bt_drain();
    usb_observation_prune();
    si_callback_gate_drain(&callbacks);
    child_bind_session();
    if (child_session_initialized) {
        if (child_command_count && child_session.phase != SI_CHILD_SESSION_IDLE &&
            !child_stop_request("pending_control", child_commands[child_command_head].kind,
                                child_commands[child_command_head].first,
                                child_commands[child_command_head].second)) {
            fault("pending child control stop");
        }
        if (!si_child_session_poll(&child_session))
            fault("managed child session");
        child_replay();
        if (!child_command_count) {
            usb_observation_restore(UINT32_MAX);
        }
    }
    bt_reconcile();
    bt_reverse();
}
static void before(void *context) {
    drain(context);
}
static void after(void *context, int stock_result) {
    (void)stock_result;
    drain(context);
    if (pending_connect_at) {
        uint64_t now = diagnostic_monotonic_ms();
        if (now < pending_connect_at || now - pending_connect_at >= SI_EXPLICIT_DISCOVERY_WAIT_MS ||
            child_connect_held()) {
            cp_log_printf("[si-wireless] connect_request stage=pending_cancelled requested_id=%u "
                          "mono_ms=%llu\n",
                          pending_connect_id, (unsigned long long)now);
            pending_connect_at = 0;
        } else if (!closing() && bt_discovery_initialized &&
                   si_bt_discovery_owns(&bt_discovery, pending_connect_id)) {
            uint32_t id = pending_connect_id;
            ((call2)SI_RUNTIME_FLAGS_CLEAR_ADDRESS)(records.proxy, id, SI_RUNTIME_FLAG_DEACTIVATED);
            if (bt_launch(id, 1)) {
                autoconnect_intent(0, "pending_mmi_connect", id);
                cp_log_printf("[si-wireless] connect_request stage=pending_ready requested_id=%u "
                              "mono_ms=%llu\n",
                              id, (unsigned long long)now);
            }
        }
    }
    if (!closing() && bt_discovery_initialized && !pending_connect_at) {
        bt_launch(bt_discovery.id, 0);
    }
    sync_snapshot();
}
/* Lazy native binding is read-only until an admitted SI launch request enters
 * the actor. Stock USB selection remains unchanged without the managed profile. */
static int child_policy_check(const struct si_child_selection *selection, const char **stage) {
#define POLICY_REQUIRE(condition, reason)                                                          \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            if (stage)                                                                             \
                *stage = reason;                                                                   \
            return 0;                                                                              \
        }                                                                                          \
    } while (0)
    POLICY_REQUIRE(on_si(), "policy_not_si_thread");
    POLICY_REQUIRE(!closing(), "policy_closing");
    if (selection->transport == SI_CHILD_WLAN) {
        struct si_child_selection current;
        struct cp_session_bootstrap grant;
        POLICY_REQUIRE(bt_discovery_initialized, "policy_discovery_unbound");
        POLICY_REQUIRE(si_bt_discovery_select(&bt_discovery, selection->device, &current, &grant),
                       "policy_selection_not_current");
        POLICY_REQUIRE(current.epoch == selection->epoch &&
                           current.generation == selection->generation,
                       "policy_selection_generation");
    } else
        POLICY_REQUIRE(selection->transport == SI_CHILD_USB, "policy_transport");
    POLICY_REQUIRE(((unsigned (*)(void *, unsigned, uint32_t))SI_RUNTIME_CODING_ADDRESS)(
                       records.proxy, SI_OWNER_APP_CARPLAY, selection->device),
                   "policy_coding");
    POLICY_REQUIRE(((unsigned (*)(void *, unsigned))SI_RUNTIME_FEC_ADDRESS)(records.proxy,
                                                                            SI_OWNER_APP_CARPLAY),
                   "policy_fec");
    POLICY_REQUIRE(((unsigned (*)(void *, uint32_t, unsigned))SI_RUNTIME_METHOD_ADDRESS)(
                       records.proxy, selection->device, SI_OWNER_APP_CARPLAY),
                   "policy_method");
    POLICY_REQUIRE(!((unsigned (*)(void *, uint32_t, unsigned))SI_RUNTIME_FLAGS_TEST_ADDRESS)(
                       records.proxy, selection->device, SI_RUNTIME_FLAG_DEACTIVATED),
                   "policy_deactivated");
#undef POLICY_REQUIRE
    if (stage)
        *stage = NULL;
    return 1;
}
static int child_policy_ready(void *context, const struct si_child_selection *selection) {
    (void)context;
    return child_policy_check(selection, NULL);
}
static int child_cancel_producers(void *context, const struct si_callback_source *identity) {
    (void)context;
    if (!on_si())
        return 0;
    if (!timer_source_ready())
        return 1;
    return (identity && identity->launch && si_child_timer_retire_source(&child_timer, identity)) ||
           si_child_timer_drained(&child_timer);
}
static int child_producers_drained(void *context) {
    (void)context;
    return on_si() && (!timer_source_ready() || si_child_timer_drained(&child_timer));
}
static int child_contract_ready(void *context, const struct si_child_selection *selection) {
    (void)context;
    if (!child_session_initialized)
        return 0;
    struct si_p5092_child_contract contract = si_child_session_contract(&child_session);
    return contract.ready(contract.context, selection);
}
static int child_register_service(void *context, const struct si_callback_source *identity) {
    (void)context;
    if (!child_session_initialized)
        return 0;
    struct si_p5092_child_contract contract = si_child_session_contract(&child_session);
    return contract.register_service(contract.context, identity);
}
static int child_teardown(void *context, const struct si_callback_source *identity) {
    (void)context;
    if (!child_session_initialized)
        return 0;
    struct si_p5092_child_contract contract = si_child_session_contract(&child_session);
    return contract.teardown(contract.context, identity);
}
static int child_drained(void *context, const struct si_callback_source *identity) {
    (void)context;
    if (!child_session_initialized)
        return 0;
    struct si_p5092_child_contract contract = si_child_session_contract(&child_session);
    return contract.drained(contract.context, identity);
}
static int child_finalization_drained(void *context, const struct si_callback_source *identity) {
    (void)context;
    if (!child_session_initialized) {
        return 0;
    }
    struct si_p5092_child_contract contract = si_child_session_contract(&child_session);
    return contract.finalization_drained(contract.context, identity);
}
static void child_bind_session(void) {
    if (!managed_usb || closing() || child_session_initialized || !on_si())
        return;
    const char *stage = callbacks.mode != SI_CALLBACK_OWNER_NATIVE ? "binding_callback_owner"
                        : callbacks.source                         ? "binding_callback_source"
                        : child.phase != SI_CHILD_IDLE             ? "binding_child_busy"
                                                                   : NULL;
    if (stage) {
        wait_trace(&child_binding_trace, "child", stage, UINT32_MAX, 0);
        return;
    }
    struct si_child_session_api api;
    memset(&api, 0, sizeof(api));
    api.admit = child_policy_ready;
    api.cancel_producers = child_cancel_producers;
    api.producers_drained = child_producers_drained;
    if (!si_p5092_child_registration_bind_diagnostic(&api, owner_context.controller, libraries[2],
                                                     &stage)) {
        wait_trace(&child_binding_trace, "child", stage, UINT32_MAX, 0);
        return; /* A first Creator event may precede registry construction. */
    }
    if (!child_transport)
        child_transport =
            si_child_transport_start_diagnostic(&callbacks, CP_SESSION_SOCKET_PATH, &stage);
    if (!child_transport) {
        wait_trace(&child_binding_trace, "child", stage, UINT32_MAX, errno);
        return;
    }
    if (!si_child_session_init(&child_session, &child, &callbacks, &scheduler, child_transport,
                               &api)) {
        fault("child session binding");
        return;
    }
    const struct si_p5092_child_channel channel = si_child_session_channel(&child_session);
    if (!si_p5092_child_set_channel(&child_backend, &channel)) {
        fault("child channel binding");
        return;
    }
    child_session_initialized = 1;
    memset(&child_binding_trace, 0, sizeof(child_binding_trace));
    cp_log_puts(
        "[si-child] actor bound to actual factory/registry; managed USB launch available\n");
}
static int bt_launch(uint32_t id, unsigned explicit_request) {
    struct si_child_selection selection;
    struct cp_session_bootstrap grant;
    if (!managed_usb || closing() || !on_si() || !bt_discovery_initialized)
        return 0;
    if (!explicit_request && autostart_inhibited) {
        if (bt_present) {
            wait_trace(&bt_launch_trace, "bt", "launch_user_ended", id, 0);
        }
        return 0;
    }
    const char *stage = callbacks.mode != SI_CALLBACK_OWNER_NATIVE     ? "launch_callback_owner"
                        : child.phase != SI_CHILD_IDLE                 ? "launch_child_busy"
                        : child_session.phase != SI_CHILD_SESSION_IDLE ? "launch_session_busy"
                        : child_command_count                          ? "launch_control_pending"
                                                                       : NULL;
    if (!stage && !si_bt_discovery_select(&bt_discovery, id, &selection, &grant))
        stage = "launch_selection_not_ready";
    if (stage) {
        if (bt_present)
            wait_trace(&bt_launch_trace, "bt", stage, id, 0);
        return 0;
    }
    const struct si_bt_source *source = &bt_discovery.row_source;
    if (!explicit_request && bt_attempted.epoch == source->epoch &&
        bt_attempted.generation == source->generation &&
        cp_process_identity_same(&bt_attempted.process, &source->process))
        return 0;
    child_bind_session();
    if (!child_session_initialized) {
        wait_trace(&bt_launch_trace, "bt", "launch_actor_unbound", id, 0);
        return 0;
    }
    if (!child_policy_check(&selection, &stage)) {
        wait_trace(&bt_launch_trace, "bt", stage, id, 0);
        return 0;
    }
    int accepted = si_child_session_start_bootstrap(&child_session, &selection, &grant);
    wait_trace(&bt_launch_trace, "bt",
               accepted ? "launch_reserved" : "launch_reservation_not_ready", id, 0);
    if (accepted || child_session.phase != SI_CHILD_SESSION_IDLE)
        bt_attempted = *source;
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.revision = callbacks.revision;
    snapshot.current_id = callbacks.mode == SI_CALLBACK_OWNER_SI_CHILD
                              ? child.selection.device
                              : word(records.proxy, SI_OWNER_DEVICE_OFFSET);
    pthread_mutex_unlock(&snapshot_mutex);
    if (!accepted && child_session.phase == SI_CHILD_SESSION_FAULT)
        fault("managed WLAN launch reservation");
    if (accepted && !wake(NULL))
        fault("managed WLAN launch wake");
    return accepted;
}
static int child_registration_valid(void *context, const struct si_callback_source *identity,
                                    enum si_callback_kind kind, uint64_t registration) {
    (void)context;
    if (kind == SI_CALLBACK_TIMER)
        return timer_source_ready() &&
               si_child_timer_validate(&child_timer, identity, kind, registration);
    return child_session_initialized &&
           si_child_session_validate(&child_session, identity, kind, registration);
}
static int bind_runtime(void *creator) {
    struct si_canonical_api canonical;
    const struct si_callback_api callback_api = {stock_callback, wake, NULL};
    const struct si_p5092_child_contract child_contract = {
        child_contract_ready, child_register_service,     child_teardown,
        child_drained,        child_finalization_drained, NULL};
    struct si_dispatch_api dispatch_api;
    void *controller = pointer((const void *)SI_RUNTIME_SINGLETON, 0);
    if (!controller || word(creator, 0) != SI_RUNTIME_CREATOR_VPTR ||
        word(creator, SI_RUNTIME_CREATOR_ID_OFFSET) != SI_CONTROLLER_QUEUE_ID ||
        pointer(creator, SI_RUNTIME_CREATOR_CONTROLLER_OFFSET) != controller ||
        ((unsigned (*)(void))SI_RUNTIME_CURRENT_AO_ADDRESS)() != SI_CONTROLLER_QUEUE_ID)
        return 0;
    if (!si_p5092_records_bind_prepared(&records, &prepared.records) ||
        !si_p5092_owner_context_bind(&owner_context, &prepared)) {
        return 0;
    }
    memset(&canonical, 0, sizeof(canonical));
    canonical.queries = support.queries;
    canonical.md5 = support.md5;
    canonical.utf8_copy = string_copy;
    canonical.assign_address = assign_address;
    canonical.resolve =
        (uint32_t(*)(void *, struct si_native_payload *))(uintptr_t)original[SI_INTERCEPT_RESOLVE];
    canonical.hash = (void (*)(void *, unsigned, unsigned, const void *, void *))(
        uintptr_t)original[SI_INTERCEPT_HASH];
    canonical.attached = (unsigned (*)(void *, uint32_t))(uintptr_t)original[SI_INTERCEPT_ATTACHED];
    canonical.find = records.api.find;
    dispatch_api.stock = (int (*)(void *, const void *))(uintptr_t)original[SI_INTERCEPT_DISPATCH];
    dispatch_api.before = before;
    dispatch_api.after = after;
    if (!si_canonical_init(&identity, &canonical) ||
        !si_native_scheduler_init(&scheduler, (si_native_enqueue)SI_RUNTIME_ENQUEUE_ADDRESS, drain,
                                  NULL) ||
        !si_callback_gate_init(&callbacks, &callback_api) ||
        !si_dispatch_init(&boundary, creator, &dispatch_api, NULL) ||
        !si_p5092_child_bind(&child_backend, &child, &callbacks, &owner_context, &support,
                             &child_native, &child_contract) ||
        !si_callback_gate_set_registration_validator(&callbacks, child_registration_valid, NULL) ||
        !si_callback_gate_set_control(&callbacks, child_control, NULL)) {
        fault("runtime binding");
        return 0;
    }
    autoconnect_intent(0, "si_start", 0);
    if (managed_usb) {
        const struct si_bt_discovery_api discovery_api = {
            bt_source_live, make_payload, destroy_payload, resolve_payload, same_row,
            publish_list,   NULL};
        if (!si_bt_discovery_init(&bt_discovery, &records, &discovery_api)) {
            fault("BT discovery binding");
            return 0;
        }
        bt_discovery_initialized = 1;
        bt_bootstrap = si_bt_bootstrap_start(CP_BT_SOCKET_PATH, geteuid(), wake, NULL);
        if (!bt_bootstrap)
            cp_log_printf("[si-bt] WLAN bootstrap listener unavailable errno=%d\n", errno);
    }
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.controller = controller;
    snapshot.current_id = word(records.proxy, SI_OWNER_DEVICE_OFFSET);
    snapshot.revision = callbacks.revision;
    snapshot.bound = 1;
    pthread_mutex_unlock(&snapshot_mutex);
    sync_snapshot();
    cp_log_puts("[si-wireless] P5092 runtime bound on SI event thread\n");
    return 1;
}
static int hook_dispatch(void *creator, const void *event) {
    unsigned failed;
    if (!bound()) {
        pthread_mutex_lock(&snapshot_mutex);
        failed = snapshot.fault || snapshot.stopping;
        pthread_mutex_unlock(&snapshot_mutex);
        if (failed || !bind_runtime(creator))
            return ((int (*)(void *, const void *))(uintptr_t)original[SI_INTERCEPT_DISPATCH])(
                creator, event);
    }
    return si_dispatch_call(&boundary, creator, event);
}
/* Native callers treat nonzero as an accepted launch request and record
 * STARTING themselves. PID/readiness still come exclusively from real spawn
 * and authenticated ACK. Backend uses the trampoline to avoid this gateway. */
static int hook_child_launch(void *state) {
    if (!managed_usb)
        return ((int (*)(void *))(uintptr_t)original[SI_INTERCEPT_CHILD_LAUNCH])(state);
    if (!on_si() || closing())
        return 0;
    if (keep_running_wireless("usb_launch", word(records.proxy, SI_OWNER_DEVICE_OFFSET))) {
        return 0;
    }
    if (pointer(state, SI_RUNTIME_STATE_PROXY_OFFSET) != records.proxy ||
        word(records.proxy, SI_OWNER_APP_OFFSET) != SI_OWNER_APP_CARPLAY)
        return ((int (*)(void *))(uintptr_t)original[SI_INTERCEPT_CHILD_LAUNCH])(state);
    child_bind_session();
    if (!child_session_initialized || child_requests == UINT64_MAX ||
        callbacks.mode != SI_CALLBACK_OWNER_NATIVE || child.phase != SI_CHILD_IDLE ||
        state != pointer(owner_context.controller, SI_RUNTIME_CONTROLLER_STATES_OFFSET +
                                                       SI_RUNTIME_RUNNING_STATE * sizeof(uint32_t)))
        return 0;
    const struct si_child_selection selection = {SI_CHILD_USB,
                                                 word(records.proxy, SI_OWNER_DEVICE_OFFSET),
                                                 callbacks.revision, ++child_requests};
    int accepted = si_child_session_start(&child_session, &selection);
    cp_log_printf("[si-child] USB launch accepted=%u device=%u core=%u prepared_delivery=%u "
                  "child_phase=%u session_phase=%u\n",
                  accepted, selection.device, word(records.proxy, SI_OWNER_CORE_STATE_OFFSET),
                  child_backend.usb_prepared_delivery, (unsigned)child.phase,
                  (unsigned)child_session.phase);
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.revision = callbacks.revision;
    snapshot.current_id = word(records.proxy, SI_OWNER_DEVICE_OFFSET);
    pthread_mutex_unlock(&snapshot_mutex);
    if (!accepted && child_session.phase == SI_CHILD_SESSION_FAULT)
        fault("managed launch reservation");
    if (accepted && !wake(NULL))
        fault("managed launch wake");
    return accepted;
}
/* Discovery boundaries contain topology/state only. Native strings include
 * serials and phone addresses and must never enter diagnostic output. */
static void log_native_row(const char *operation, uint32_t id,
                           const struct si_native_payload *payload) {
    cp_log_printf(
        "[si-wireless] native_row operation=%s id=%u connection=%u method=0x%x "
        "vendor=0x%x product=0x%x device=%u upstream_port=%u upstream_device=%u "
        "tier=%u usb_slot=%ld test_state=%u reset=%u owner=%u child_phase=%u "
        "queued=%u current_id=%u rows=%u mono_ms=%llu\n",
        operation, id, payload->connection, payload->method, (unsigned)payload->vendor,
        (unsigned)payload->product, (unsigned)payload->device, (unsigned)payload->upstream_port,
        (unsigned)payload->upstream_device, (unsigned)payload->tier, (long)payload->usb_stack_index,
        payload->test_state, (unsigned)payload->reset_triggered, (unsigned)callbacks.mode,
        (unsigned)child.phase, child_command_count, word(records.proxy, SI_OWNER_DEVICE_OFFSET),
        word(records.proxy, SI_RUNTIME_ROW_COUNT_OFFSET),
        (unsigned long long)diagnostic_monotonic_ms());
}
/* Compare native metadata to the retained, validated launch bootstrap. Only
 * equality/read-result bits and lengths leave this function, never identities. */
static void live_identity_trace(const char *stage, const struct si_native_payload *input) {
    if (!child_wifi_owned() || !child_session.has_bootstrap) {
        return;
    }
    const struct cp_bt_bootstrap *b = &child_session.bootstrap.bootstrap;
    const struct si_native_record *row = records.api.find(records.proxy, child.selection.device);
    unsigned char serial[CP_BT_SERIAL_MAX_BYTES], address[SI_MD5_ADDRESS_BYTES];
    unsigned char incoming[CP_BT_SERIAL_MAX_BYTES];
    char digest[SI_MD5_ADDRESS_BYTES + 1];
    size_t serial_size = 0, address_size = 0, input_size = 0;
    unsigned serial_read =
        row && identity.api.utf8_copy(row->payload.serial, serial, sizeof(serial), &serial_size);
    unsigned address_read = row && identity.api.utf8_copy(row->payload.address, address,
                                                          sizeof(address), &address_size);
    unsigned input_read =
        input && identity.api.utf8_copy(input->serial, incoming, sizeof(incoming), &input_size);
    unsigned digest_ok = si_md5_address(&identity.api.md5, b->serial, b->serial_size, digest);
    cp_log_printf(
        "[si-wireless] live_identity stage=%s active_id=%u row_present=%u "
        "row_connection=%u row_method=0x%x serial_read=%u serial_bytes=%u "
        "serial_session_match=%u address_read=%u address_bytes=%u "
        "address_session_match=%u input_present=%u input_read=%u input_bytes=%u "
        "input_session_match=%u mono_ms=%llu\n",
        stage, child.selection.device, row != NULL, row ? row->payload.connection : 0,
        row ? row->payload.method : 0, serial_read, (unsigned)serial_size,
        serial_read && serial_size == b->serial_size && !memcmp(serial, b->serial, serial_size),
        address_read, (unsigned)address_size,
        address_read && digest_ok && address_size == SI_MD5_ADDRESS_BYTES &&
            !memcmp(address, digest, address_size),
        input != NULL, input_read, (unsigned)input_size,
        input_read && input_size == b->serial_size && !memcmp(incoming, b->serial, input_size),
        (unsigned long long)diagnostic_monotonic_ms());
}
static uint32_t hook_resolve(void *proxy, struct si_native_payload *payload) {
    uint32_t id;
    if (!bound())
        return ((uint32_t(*)(void *, struct si_native_payload *))(
            uintptr_t)original[SI_INTERCEPT_RESOLVE])(proxy, payload);
    if (on_si() && proxy == records.proxy && payload->connection == SI_NATIVE_CONNECTION_USB) {
        if (usb_observed_valid && usb_observed_detection == payload->detection_id) {
            usb_observed_valid = 0;
        }
        id = running_wireless_id();
        const char *reason = "no_running_wlan";
        unsigned matched = wireless_running() && si_canonical_usb_observation_diagnostic(
                                                     &identity, proxy, payload, id, &reason);
        if (wireless_running()) {
            cp_log_printf("[si-wireless] usb_identity matched=%u reason=%s active_id=%u\n", matched,
                          reason, id);
            live_identity_trace("usb_resolve", payload);
        }
        if (matched) {
            usb_observed_device = id;
            usb_observed_detection = payload->detection_id;
            usb_observed_valid = 1;
            log_native_row("resolved_running_wlan", id, payload);
            return id; /* No persisted collision counter/name changes for this owner. */
        }
    }
    struct si_identity_trace_value before;
    if (on_si()) {
        identity_trace_read(&before, 0, payload);
    }
    if (!on_si() || !si_canonical_resolve(&identity, proxy, payload, 0, &id)) {
        fault("USB canonical identity");
        return UINT32_MAX;
    }
    identity_trace_resolved(&before, id, payload);
    if (payload->connection == SI_NATIVE_CONNECTION_USB) {
        log_native_row("resolved", id, payload);
    }
    return id;
}
static void hook_hash(void *proxy, unsigned vendor, unsigned product, const void *serial,
                      void *address) {
    if (on_si())
        si_canonical_hash(&identity, proxy, vendor, product, serial, address);
    else
        ((void (*)(void *, unsigned, unsigned, const void *, void *))(
            uintptr_t)original[SI_INTERCEPT_HASH])(proxy, vendor, product, serial, address);
}
static unsigned hook_attached(void *proxy, uint32_t id) {
    unsigned attached = on_si() ? si_canonical_attached(&identity, proxy, id)
                                : ((unsigned (*)(void *, uint32_t))(
                                      uintptr_t)original[SI_INTERCEPT_ATTACHED])(proxy, id);
    if (on_si()) {
        cp_log_printf("[si-wireless] native_attached id=%u result=%u owner=%u child_phase=%u "
                      "mono_ms=%llu\n",
                      id, attached, (unsigned)callbacks.mode, (unsigned)child.phase,
                      (unsigned long long)diagnostic_monotonic_ms());
    }
    return attached;
}
static void hook_add(void *proxy, uint32_t id, const struct si_native_payload *payload) {
    if (!bound()) {
        ((void (*)(void *, uint32_t, const struct si_native_payload *))(
            uintptr_t)original[SI_INTERCEPT_ADD])(proxy, id, payload);
        return;
    }
    if (!on_si() || proxy != records.proxy || id == UINT32_MAX) {
        fault("native row insertion outside SI");
        return;
    }
    log_native_row("add", id, payload);
    if (payload->connection == SI_NATIVE_CONNECTION_USB) {
        const struct si_native_record *previous = records.api.find(proxy, id);
        unsigned fresh = !previous || previous->payload.connection != SI_NATIVE_CONNECTION_USB ||
                         previous->payload.detection_id != payload->detection_id;
        if (usb_observation_valid && usb_observation_id == id &&
            usb_observation.detection_id == payload->detection_id) {
            fresh = 0;
        }
        if (fresh) {
            autoconnect_intent(0, "usb_attach", id);
        }
        if (wireless_running() || child_connect_held()) {
            uint32_t active = child_connect_held() ? child.selection.device : running_wireless_id();
            if (id == active) {
                if (!child_connect_held() || child.selection.transport == SI_CHILD_WLAN) {
                    usb_observation_save(id, payload);
                }
            } else {
                if (si_records_upsert(&records, id, payload, 0) == SI_RECORD_FAILED) {
                    fault("USB discovery while WLAN running");
                    return;
                }
                publish_list(NULL);
            }
            cp_log_printf("[si-wireless] usb_discovery action=published_without_takeover device=%u "
                          "active_id=%u\n",
                          id, active);
            return;
        }
        if (usb_observation_valid && usb_observation_id == id) {
            usb_observation_clear();
        }
    }
    if (callbacks.mode == SI_CALLBACK_OWNER_SI_CHILD) {
        child_enqueue(SI_CALLBACK_UPSERT_ROW, id, 0, payload);
        return;
    }
    if (payload->connection == SI_NATIVE_CONNECTION_USB &&
        (payload->method & SI_NATIVE_METHOD_CARPLAY)) {
        if (!native_handover()) {
            return;
        }
        if (si_records_upsert(&records, id, payload, 0) == SI_RECORD_FAILED)
            fault("USB row upsert");
    } else {
        records.api.add(proxy, id, payload);
    }
}
static void hook_remove(void *proxy, uint32_t id) {
    if (!bound()) {
        ((call1)(uintptr_t)original[SI_INTERCEPT_REMOVE])(proxy, id);
        return;
    }
    if (!on_si() || proxy != records.proxy) {
        fault("native row removal outside SI");
        return;
    }
    cp_log_printf("[si-wireless] native_row operation=remove id=%u owner=%u child_phase=%u "
                  "selected_id=%u queued=%u current_id=%u rows=%u mono_ms=%llu\n",
                  id, (unsigned)callbacks.mode, (unsigned)child.phase, child.selection.device,
                  child_command_count, word(records.proxy, SI_OWNER_DEVICE_OFFSET),
                  word(records.proxy, SI_RUNTIME_ROW_COUNT_OFFSET),
                  (unsigned long long)diagnostic_monotonic_ms());
    if (child_session_initialized && child.selection.transport == SI_CHILD_USB &&
        child.phase != SI_CHILD_IDLE && id == child.selection.device) {
        autoconnect_intent(1, "usb_unplug", id);
    }
    /* Native USB removal must not delete a canonical row currently owned by
     * WLAN. Wireless loss and MMI disconnect use their own lifetime sources. */
    const struct si_native_record *row = records.api.find(proxy, id);
    if (row && row->payload.connection == SI_NATIVE_CONNECTION_WLAN && child_wifi_owned() &&
        id == child.selection.device && keep_running_wireless("usb_remove", id)) {
        return;
    }
    if (callbacks.mode == SI_CALLBACK_OWNER_SI_CHILD && id == child.selection.device)
        child_control(NULL, SI_CALLBACK_REMOVE_ROW, id, 0);
    else {
        records.api.remove(proxy, id);
    }
}
/* Stock USB removal emits a separate internal event after removing the row.
 * Protecting the DataProxy row alone does not prevent Running from tearing down
 * the selected application on that event. Leave physical inventory cleanup in
 * stock; suppress only this USB producer's notification for the active WLAN ID. */
static void hook_usb_removal_event(void *source, uint32_t id, uint32_t value) {
    if (bound() && source == (unsigned char *)owner_context.controller +
                                 SI_RUNTIME_USB_DISCOVERY_OFFSET +
                                 SI_RUNTIME_USB_REMOVAL_EVENT_OFFSET) {
        if (!on_si()) {
            fault("USB removal event outside SI");
            return;
        }
        if (id == running_wireless_id() && keep_running_wireless("usb_removal_event", id)) {
            return;
        }
    }
    ((call2)(uintptr_t)original[SI_INTERCEPT_USB_REMOVAL_EVENT])(source, id, value);
}
/* Stock insertion overwrites the resolved row's detection ID and methods
 * before testing USB. An observation of the WLAN owner must stop here. */
static void hook_usb_device_inserted(void *source, uint32_t detector, uint32_t port,
                                     uint32_t upstream, uint64_t detection, const void *info) {
    const unsigned char *usb = info;
    if (bound() && on_si() && detector && usb && wireless_running() &&
        source == (unsigned char *)owner_context.controller + SI_RUNTIME_USB_DISCOVERY_OFFSET) {
        uint16_t vendor;
        char digest[SI_MD5_ADDRESS_BYTES + 1];
        const char *reason = "vendor";
        uint32_t id = running_wireless_id();
        memcpy(&vendor, usb + SI_RUNTIME_USB_INFO_VENDOR_OFFSET, sizeof(vendor));
        unsigned matched = vendor == SI_NATIVE_VENDOR_APPLE &&
                           si_canonical_usb_serial_matches(&identity, records.proxy,
                                                           usb + SI_RUNTIME_USB_INFO_SERIAL_OFFSET,
                                                           id, digest, &reason);
        cp_log_printf("[si-wireless] usb_insert_identity matched=%u reason=%s active_id=%u "
                      "mono_ms=%llu\n",
                      matched, reason, id, (unsigned long long)diagnostic_monotonic_ms());
        if (matched) {
            usb_observed_device = id;
            usb_observed_detection = detection;
            usb_observed_valid = 1;
            keep_running_wireless("usb_device_inserted", id);
            return;
        }
    }
    ((void (*)(void *, uint32_t, uint32_t, uint32_t, uint64_t, const void *))(
        uintptr_t)original[SI_INTERCEPT_USB_DEVICE_INSERTED])(source, detector, port, upstream,
                                                              detection, info);
}

/* Enter before stock deviceRemoved can classify the retained WLAN row as a
 * physical removal of the selected app or alter its native process context. */
static void hook_usb_device_removed(void *source, uint32_t detector, uint32_t low, uint32_t high) {
    uint32_t words[] = {low, high};
    uint64_t detection;
    memcpy(&detection, words, sizeof(detection));
    if (bound() &&
        source == (unsigned char *)owner_context.controller + SI_RUNTIME_USB_DISCOVERY_OFFSET) {
        if (!on_si()) {
            fault("USB device removal outside SI");
            return;
        }
        cp_log_printf("[si-wireless] usb_detach_scope observed=%u detection_match=%u "
                      "observed_device=%u active_device=%u mono_ms=%llu\n",
                      usb_observed_valid, usb_observed_valid && usb_observed_detection == detection,
                      usb_observed_device, running_wireless_id(),
                      (unsigned long long)diagnostic_monotonic_ms());
        if (usb_observed_valid && usb_observed_detection == detection) {
            usb_observed_valid = 0;
            if (usb_observed_device == running_wireless_id() && wireless_running()) {
                live_identity_trace("before_usb_clear", NULL);
                ((call3)SI_RUNTIME_USB_DETECTION_CLEAR_ADDRESS)(records.proxy, detector, low, high);
                live_identity_trace("after_usb_clear", NULL);
                ((call3)SI_RUNTIME_USB_INVENTORY_REMOVE_ADDRESS)(source, detector, low, high);
                live_identity_trace("after_usb_inventory", NULL);
                usb_observation_prune();
                keep_running_wireless("usb_device_removed", usb_observed_device);
                return;
            }
        }
    }
    ((call3)(uintptr_t)original[SI_INTERCEPT_USB_DEVICE_REMOVED])(source, detector, low, high);
}
static void submit(void *controller, enum si_callback_kind kind, uint32_t first, uint32_t second) {
    unsigned matches;
    pthread_mutex_lock(&snapshot_mutex);
    matches = controller == snapshot.controller;
    pthread_mutex_unlock(&snapshot_mutex);
    if (!matches || si_callback_gate_submit(&callbacks, kind, first, second) == SI_CALLBACK_FAILED)
        fault("native callback queue");
}
static void submit_mmi(void *controller, enum si_callback_kind kind, uint32_t first,
                       uint32_t second, unsigned current) {
    uint64_t revision;
    unsigned matches;
    pthread_mutex_lock(&snapshot_mutex);
    matches = controller == snapshot.controller;
    revision = snapshot.revision;
    if (current)
        first = snapshot.current_id;
    pthread_mutex_unlock(&snapshot_mutex);
    /* Connect targets a device, not the captured old owner. Stamp admission
     * against the gate now, avoiding the old snapshot after cleanup advanced
     * ownership. Already queued commands retain ordinary revision rejection. */
    int result = !matches ? SI_CALLBACK_FAILED
                 : kind == SI_CALLBACK_MMI_CONNECT
                     ? si_callback_gate_submit(&callbacks, kind, first, second)
                     : si_callback_gate_submit_captured(&callbacks, kind, first, second, revision);
    if (result == SI_CALLBACK_BUSY) {
        cp_log_puts("[si-wireless] connect_request action=ignored reason=callback_queue_full\n");
    }
    if (result == SI_CALLBACK_FAILED) {
        fault("MMI command queue");
    }
}
static void hook_timer(void *c, const uint32_t *app, const uint32_t *type) {
    if (!bound())
        ((void (*)(void *, const uint32_t *, const uint32_t *))(
            uintptr_t)original[SI_INTERCEPT_TIMER])(c, app, type);
    else if (app && type)
        submit(c, SI_CALLBACK_TIMER, *app, *type);
    else
        fault("timer references");
}
static int managed_timer(void *controller, uint32_t app) {
    unsigned managed;
    if (!bound() || app != SI_OWNER_APP_CARPLAY)
        return 0;
    pthread_mutex_lock(&callbacks.mutex);
    managed = callbacks.mode == SI_CALLBACK_OWNER_SI_CHILD;
    pthread_mutex_unlock(&callbacks.mutex);
    return managed && controller == (unsigned char *)owner_context.controller +
                                        SI_RUNTIME_TIMER_CONTROLLER_OFFSET;
}
static void hook_timer_cancel(void *controller, uint32_t app) {
    if (managed_timer(controller, app)) {
        if (!on_si()) {
            fault("managed timer cancel outside SI");
            return;
        }
        if (timer_source_ready())
            si_child_timer_cancel(&child_timer);
    }
    /* Retire any old native registration too; existing AO events are consumed
     * by the untagged SI_CHILD front-door guard, never assigned a current token. */
    ((call1)(uintptr_t)original[SI_INTERCEPT_TIMER_CANCEL])(controller, app);
}
static void hook_timer_arm(void *controller, uint32_t app, uint32_t type) {
    struct si_callback_source identity;
    uint32_t timeout;
    if (!managed_timer(controller, app)) {
        ((call2)(uintptr_t)original[SI_INTERCEPT_TIMER_ARM])(controller, app, type);
        return;
    }
    if (!on_si()) {
        fault("managed timer arm outside SI");
        return;
    }
    hook_timer_cancel(controller, app);
    if (!child_backend.info ||
        !si_callback_gate_capture_source(
            &callbacks, (uintptr_t)pointer(child_backend.info, SI_CHILD_NATIVE_CALLBACK_OFFSET),
            &identity)) {
        fault("timer arm without process source");
        return;
    }
    switch (type) {
    case SI_RUNTIME_TIMER_TYPE_WATCHDOG:
        timeout = word(child_backend.info, SI_RUNTIME_TIMER_WATCHDOG_TIMEOUT_OFFSET);
        if ((int32_t)timeout <= 0)
            timeout = SI_RUNTIME_TIMER_WATCHDOG_DEFAULT_TIMEOUT_MS;
        break;
    case SI_RUNTIME_TIMER_TYPE_STARTUP:
        timeout = word(child_backend.info, SI_RUNTIME_TIMER_STARTUP_TIMEOUT_OFFSET);
        break;
    case SI_RUNTIME_TIMER_TYPE_STOP:
        timeout = word(child_backend.info, SI_RUNTIME_TIMER_STOP_TIMEOUT_OFFSET);
        break;
    case SI_RUNTIME_TIMER_TYPE_DUMP:
        timeout = word(child_backend.info, SI_RUNTIME_TIMER_DUMP_TIMEOUT_OFFSET);
        break;
    default:
        fault("unsupported managed timer type");
        return;
    }
    if (!timeout && type != SI_RUNTIME_TIMER_TYPE_DUMP)
        return;
    if (!timer_source_ready()) {
        if (!si_child_timer_init(&child_timer, &callbacks)) {
            fault("managed timer producer startup");
            return;
        }
        pthread_mutex_lock(&snapshot_mutex);
        child_timer_initialized = 1;
        pthread_mutex_unlock(&snapshot_mutex);
    }
    if (!si_child_timer_arm(&child_timer, &identity, type, timeout))
        fault("managed timer registration");
}
static void hook_watchdog(void *c, uint32_t cookie, const uint32_t *report) {
    if (!bound())
        ((void (*)(void *, uint32_t, const uint32_t *))(uintptr_t)original[SI_INTERCEPT_WATCHDOG])(
            c, cookie, report);
    else if (report)
        submit(c, SI_CALLBACK_WATCHDOG, cookie, *report);
    else
        fault("watchdog reference");
}
static void hook_app_state(void *c, const uint32_t *report) {
    if (!bound())
        ((void (*)(void *, const uint32_t *))(uintptr_t)original[SI_INTERCEPT_APP_STATE])(c,
                                                                                          report);
    else if (report)
        submit(c, SI_CALLBACK_APP_STATE, *report, 0);
    else
        fault("app-state reference");
}
#define SI_SCALAR_GATEWAY(name, slot, kind)                                                        \
    static void name(void *c, uint32_t value) {                                                    \
        if (!bound())                                                                              \
            ((call1)(uintptr_t)original[slot])(c, value);                                          \
        else                                                                                       \
            submit(c, kind, value, 0);                                                             \
    }
SI_SCALAR_GATEWAY(hook_process_dead, SI_INTERCEPT_PROCESS_DEAD, SI_CALLBACK_PROCESS_DEAD)
SI_SCALAR_GATEWAY(hook_set_state, SI_INTERCEPT_SET_STATE, SI_CALLBACK_SET_STATE)
SI_SCALAR_GATEWAY(hook_app_run_mode, SI_INTERCEPT_APP_RUN_MODE, SI_CALLBACK_APP_RUN_MODE)
static uint64_t diagnostic_monotonic_ms(void) {
    struct timespec time;
    int saved_error = errno;
    int result = clock_gettime(CLOCK_MONOTONIC, &time);
    errno = saved_error;
    return result ? 0 : (uint64_t)time.tv_sec * 1000u + (unsigned)time.tv_nsec / 1000000u;
}
static void *hook_process_callback_construct(void *callback, uint32_t app) {
    void *result = ((void *(*)(void *, uint32_t))(
        uintptr_t)original[SI_INTERCEPT_PROCESS_CALLBACK_CONSTRUCT])(callback, app);
    if (bound() && app == SI_OWNER_APP_CARPLAY &&
        !si_callback_gate_bind_source(&callbacks, (uintptr_t)callback, app))
        fault("process callback launch binding");
    return result;
}
static void hook_process_callback(void *callback, const unsigned char *status) {
    struct si_callback_source captured;
    if (!bound() ||
        word(callback, SI_RUNTIME_PROCESS_CALLBACK_APP_OFFSET) != SI_OWNER_APP_CARPLAY) {
        ((void (*)(void *, const unsigned char *))(
            uintptr_t)original[SI_INTERCEPT_PROCESS_CALLBACK])(callback, status);
        return;
    }
    /* Capture before queueing; never recover identity from the current app/PID
     * at the later controller front door. Native callback must still be alive. */
    if (!si_callback_gate_capture_source(&callbacks, (uintptr_t)callback, &captured)) {
        cp_log_puts("[si-wireless] ignoring retired/unbound CarPlay process callback\n");
        return;
    }
    if (!status) {
        fault("process callback status");
        return;
    }
    if (!status[SI_RUNTIME_PROCESS_STATUS_EXITED_OFFSET]) {
        return;
    }
    if (timer_source_ready())
        si_child_timer_retire_source(&child_timer, &captured);
    uint32_t process = word(status, SI_RUNTIME_PROCESS_STATUS_PROCESS_OFFSET);
    int32_t pid =
        process ? (int32_t)word((void *)(uintptr_t)process, SI_RUNTIME_PROCESS_LAST_PID_OFFSET)
                : -1;
    unsigned signaled = status[SI_RUNTIME_PROCESS_STATUS_SIGNALED_OFFSET];
    int32_t value = (int32_t)word(status, SI_RUNTIME_PROCESS_STATUS_VALUE_OFFSET);
    cp_log_printf("[si-wireless] process exit app=%u launch=%llu revision=%llu pid=%ld "
                  "kind=%s value=%ld signaled=%u mono_ms=%llu\n",
                  captured.app, (unsigned long long)captured.launch,
                  (unsigned long long)captured.revision, (long)pid,
                  signaled ? "signal" : "exit_code", (long)value, signaled,
                  (unsigned long long)diagnostic_monotonic_ms());
    if (si_callback_gate_submit_source(&callbacks, &captured) == SI_CALLBACK_FAILED)
        fault("process callback delivery");
}
static void *hook_process_callback_delete(void *callback) {
    if (bound()) {
        struct si_callback_source captured;
        if (timer_source_ready() &&
            si_callback_gate_capture_source(&callbacks, (uintptr_t)callback, &captured))
            si_child_timer_retire_source(&child_timer, &captured);
        si_callback_gate_retire_source(&callbacks, (uintptr_t)callback);
    }
    return ((void *(*)(void *))(uintptr_t)original[SI_INTERCEPT_PROCESS_CALLBACK_DELETE])(callback);
}
/* Native jobs are captured like MMI requests: a native handover or SI child
 * cleanup between capture and delivery makes them stale. */
#define SI_JOB_GATEWAY(name, slot, kind)                                                           \
    static void name(void *c, uint32_t value) {                                                    \
        if (!bound())                                                                              \
            ((call1)(uintptr_t)original[slot])(c, value);                                          \
        else                                                                                       \
            submit_mmi(c, kind, value, 0, 0);                                                      \
    }
SI_JOB_GATEWAY(hook_factory_request, SI_INTERCEPT_FACTORY_REQUEST, SI_CALLBACK_FACTORY_REQUEST)
SI_JOB_GATEWAY(hook_factory_job, SI_INTERCEPT_FACTORY_JOB, SI_CALLBACK_FACTORY_JOB)
SI_JOB_GATEWAY(hook_finalize_job, SI_INTERCEPT_FINALIZE_JOB, SI_CALLBACK_FINALIZE_JOB)
SI_JOB_GATEWAY(hook_update_job, SI_INTERCEPT_UPDATE_JOB, SI_CALLBACK_UPDATE_JOB)
static void hook_mmi_disconnect(void *c, uint32_t id) {
    if (!bound())
        ((call1)(uintptr_t)original[SI_INTERCEPT_MMI_DISCONNECT])(c, id);
    else
        submit_mmi(c, SI_CALLBACK_MMI_DISCONNECT, id, 0, 0);
}
static void hook_service_job(void *c) {
    if (!bound())
        ((call0)(uintptr_t)original[SI_INTERCEPT_SERVICE_JOB])(c);
    else
        submit(c, SI_CALLBACK_SERVICE_JOB, 0, 0);
}
static void hook_device_change(void *c, uint32_t id, uint32_t change) {
    if (!bound())
        ((call2)(uintptr_t)original[SI_INTERCEPT_DEVICE_CHANGE])(c, id, change);
    else
        submit(c, SI_CALLBACK_DEVICE_CHANGE, id, change);
}
static void hook_mmi_connect(void *c, uint32_t id, uint32_t app) {
    if (!bound())
        ((call2)(uintptr_t)original[SI_INTERCEPT_MMI_CONNECT])(c, id, app);
    else
        submit_mmi(c, SI_CALLBACK_MMI_CONNECT, id, app, 0);
}
static void hook_mmi_current(void *c) {
    if (!bound()) {
        ((call0)(uintptr_t)original[SI_INTERCEPT_MMI_DISCONNECT_CURRENT])(c);
        return;
    }
    submit_mmi(c, SI_CALLBACK_MMI_DISCONNECT_CURRENT, 0, 0, 1);
}
static void hook_logs_written(void *state) {
    unsigned i;
    if (!bound()) {
        ((call0)(uintptr_t)original[SI_INTERCEPT_LOGS_WRITTEN])(state);
        return;
    }
    if (on_si())
        sync_snapshot();
    pthread_mutex_lock(&snapshot_mutex);
    for (i = 0; i < SI_RUNTIME_NATIVE_STATE_COUNT; i++)
        if (snapshot.states[i] == state)
            break;
    pthread_mutex_unlock(&snapshot_mutex);
    if (i == SI_RUNTIME_NATIVE_STATE_COUNT ||
        si_callback_gate_submit(&callbacks, SI_CALLBACK_LOGS_WRITTEN, i, 0) == SI_CALLBACK_FAILED)
        fault("logs-written state scope");
}
static int fingerprint(void) {
    size_t i;
    for (i = 0; i < sizeof(si_runtime_checks) / sizeof(si_runtime_checks[0]); i++) {
        uintptr_t symbol =
            (uintptr_t)dlsym(libraries[si_runtime_checks[i].library], si_runtime_checks[i].symbol);
        uintptr_t base;
        if (!symbol || symbol < si_runtime_checks[i].anchor)
            return 0;
        base = symbol - si_runtime_checks[i].anchor;
        if ((!si_runtime_checks[i].library && base) ||
            memcmp((const void *)(base + si_runtime_checks[i].offset), si_runtime_checks[i].bytes,
                   si_runtime_checks[i].size))
            return 0;
        /* Drop loader-declared write permission immediately after SI's image
         * passes its gate, including when another library is later refused. */
        if (!si_runtime_checks[i].library &&
            !si_p5092_host_readonly((uint32_t)si_runtime_checks[i].offset,
                                    si_runtime_checks[i].size))
            return 0;
    }
    return 1;
}
__attribute__((constructor)) static void runtime_start(void) {
    uint32_t targets[SI_INTERCEPT_COUNT];
    int result;
    /* An inherited LD_PRELOAD in a child must do nothing before this identity
     * check: no log/socket/thread/native accesses in non-SI executables. */
    if ((uintptr_t)dlsym(RTLD_DEFAULT,
                         "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE") !=
        SI_RUNTIME_SINGLETON)
        return;
    logger_fd = open("/tmp/carplay-si-hook.log", O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (logger_fd < 0 || cp_log_start(logger_fd, "si-wireless") != 0) {
        if (logger_fd >= 0)
            close(logger_fd);
        logger_fd = -1;
        return;
    }
    libraries[0] = RTLD_DEFAULT;
    libraries[1] = dlopen("libutil.so", RTLD_NOW);
    libraries[2] = dlopen("libcomm.so", RTLD_NOW);
    if (!libraries[1] || !libraries[2] || !fingerprint() ||
        !si_p5092_support_prepare(&support, libraries[1]) || !si_p5092_owner_prepare(&prepared) ||
        !si_p5092_child_prepare(&child_native)) {
        cp_log_puts("[si-wireless] unsupported loaded firmware; no entries changed\n");
        return;
    }
#define TARGET(slot, function) targets[slot] = (uint32_t)(uintptr_t)function
    TARGET(SI_INTERCEPT_DISPATCH, hook_dispatch);
    TARGET(SI_INTERCEPT_RESOLVE, hook_resolve);
    TARGET(SI_INTERCEPT_HASH, hook_hash);
    TARGET(SI_INTERCEPT_ATTACHED, hook_attached);
    TARGET(SI_INTERCEPT_ADD, hook_add);
    TARGET(SI_INTERCEPT_MMI_DISCONNECT, hook_mmi_disconnect);
    TARGET(SI_INTERCEPT_MMI_CONNECT, hook_mmi_connect);
    TARGET(SI_INTERCEPT_MMI_DISCONNECT_CURRENT, hook_mmi_current);
    TARGET(SI_INTERCEPT_TIMER, hook_timer);
    TARGET(SI_INTERCEPT_WATCHDOG, hook_watchdog);
    TARGET(SI_INTERCEPT_APP_STATE, hook_app_state);
    TARGET(SI_INTERCEPT_PROCESS_DEAD, hook_process_dead);
    TARGET(SI_INTERCEPT_SERVICE_JOB, hook_service_job);
    TARGET(SI_INTERCEPT_LOGS_WRITTEN, hook_logs_written);
    TARGET(SI_INTERCEPT_SET_STATE, hook_set_state);
    TARGET(SI_INTERCEPT_APP_RUN_MODE, hook_app_run_mode);
    TARGET(SI_INTERCEPT_REMOVE, hook_remove);
    TARGET(SI_INTERCEPT_DEVICE_CHANGE, hook_device_change);
    TARGET(SI_INTERCEPT_FACTORY_REQUEST, hook_factory_request);
    TARGET(SI_INTERCEPT_FACTORY_JOB, hook_factory_job);
    TARGET(SI_INTERCEPT_FINALIZE_JOB, hook_finalize_job);
    TARGET(SI_INTERCEPT_UPDATE_JOB, hook_update_job);
    TARGET(SI_INTERCEPT_PROCESS_CALLBACK_CONSTRUCT, hook_process_callback_construct);
    TARGET(SI_INTERCEPT_PROCESS_CALLBACK, hook_process_callback);
    TARGET(SI_INTERCEPT_PROCESS_CALLBACK_DELETE, hook_process_callback_delete);
    TARGET(SI_INTERCEPT_TIMER_ARM, hook_timer_arm);
    TARGET(SI_INTERCEPT_TIMER_CANCEL, hook_timer_cancel);
    TARGET(SI_INTERCEPT_CHILD_LAUNCH, hook_child_launch);
    TARGET(SI_INTERCEPT_USB_REMOVAL_EVENT, hook_usb_removal_event);
    TARGET(SI_INTERCEPT_USB_DEVICE_REMOVED, hook_usb_device_removed);
    TARGET(SI_INTERCEPT_USB_DEVICE_INSERTED, hook_usb_device_inserted);
    TARGET(SI_INTERCEPT_PUBLISH_LIST, hook_publish_list);
#undef TARGET
    result = si_p5092_intercepts_install(targets, original);
    if (result == SI_ARM_PATCH_FATAL) {
        cp_log_puts("[si-wireless] entry rollback failed; terminating before SI main\n");
        cp_log_stop();
        close(logger_fd);
        _exit(EXIT_FAILURE);
    }
    if (result != SI_ARM_PATCH_APPLIED) {
        cp_log_puts("[si-wireless] entry installation rejected; wireless disabled\n");
        return;
    }
    prepared.records.add = (void (*)(void *, uint32_t, const struct si_native_payload *))(
        uintptr_t)original[SI_INTERCEPT_ADD];
    prepared.records.remove = (call1)(uintptr_t)original[SI_INTERCEPT_REMOVE];
    prepared.set_state = (call1)(uintptr_t)original[SI_INTERCEPT_SET_STATE];
    child_native.launch = (int (*)(void *))(uintptr_t)original[SI_INTERCEPT_CHILD_LAUNCH];
    managed_usb = si_managed_profile_matches(SI_MANAGED_PROFILE_PATH);
    installed = 1;
    cp_log_printf("[si-child] reviewed managed USB profile=%u\n", managed_usb);
    cp_log_printf("[si-wireless] %u P5092 gateways installed; waiting for SI Creator\n",
                  (unsigned)SI_INTERCEPT_COUNT);
}
__attribute__((destructor)) static void runtime_stop(void) {
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.closing = 1;
    pthread_mutex_unlock(&snapshot_mutex);
    if (bt_bootstrap)
        si_bt_bootstrap_stop(bt_bootstrap);
    if (installed && on_si()) {
        if (child_session_initialized)
            child_stop_request("runtime_shutdown", SI_CALLBACK_COUNT, 0, 0);
        drain(NULL);
    }
    if (timer_source_ready())
        si_child_timer_shutdown(&child_timer);
    if (child_transport)
        si_child_transport_shutdown(child_transport);
    pthread_mutex_lock(&snapshot_mutex);
    snapshot.stopping = 1;
    pthread_mutex_unlock(&snapshot_mutex);
    /* Intercepts, scheduler and library handles have process lifetime. COMM
     * may retain an event: never free its context or unmap a live trampoline. */
    if (logger_fd >= 0) {
        cp_log_stop();
        close(logger_fd);
        logger_fd = -1;
    }
}
#ifdef SI_RUNTIME_ORACLE
/* Only the separate uninstalled oracle exports constructor/status entrypoints.
 * The production hook starts exclusively through its native ELF constructor. */
void si_runtime_oracle_start(void) {
    runtime_start();
}
void si_runtime_oracle_status(uint32_t *out) {
    out[0] = installed;
    out[1] = bound();
    pthread_mutex_lock(&snapshot_mutex);
    out[2] = snapshot.fault;
    pthread_mutex_unlock(&snapshot_mutex);
}
void si_runtime_oracle_bt_status(uint32_t *out) {
    out[0] = bt_present;
    out[1] = (uint32_t)bt_offer.source.epoch;
    out[2] = (uint32_t)bt_offer.source.generation;
    out[3] = (uint32_t)bt_offer.source.process.peer.pid;
}
/* Model a foreign-thread connect after gate cleanup but before SI refreshed
 * its published old-owner snapshot. Never exported by the installed hook. */
int si_runtime_oracle_stale_mmi_snapshot(void) {
    if (!on_si()) {
        return 0;
    }
    pthread_mutex_lock(&snapshot_mutex);
    unsigned valid = snapshot.revision > 1;
    if (valid) {
        --snapshot.revision;
    }
    pthread_mutex_unlock(&snapshot_mutex);
    return valid;
}
int si_runtime_oracle_wake(void) {
    return wake(NULL);
}
int si_runtime_oracle_fence(uint64_t *ticket) {
    return si_native_scheduler_fence(&scheduler, ticket);
}
unsigned si_runtime_oracle_fence_status(const uint64_t *ticket) {
    return si_native_scheduler_fence_status(&scheduler, *ticket);
}
/* Isolated timer gateway fixture: no launch, transport proof or real COMM
 * registration. Never exported by the installed hook. */
int si_runtime_oracle_timer_mode(void *info, uintptr_t source) {
    if (!on_si() || !info || !source ||
        !si_callback_gate_advance_mode(&callbacks, SI_CALLBACK_OWNER_SI_CHILD, UINT32_MAX) ||
        !si_callback_gate_bind_source(&callbacks, source, SI_OWNER_APP_CARPLAY))
        return 0;
    child_backend.info = info;
    return 1;
}
void si_runtime_oracle_timer_status(uint32_t *out) {
    out[0] = child_timer_initialized;
    out[1] = child_timer.registration;
    out[2] = child_timer.registration >> 32;
    out[3] = child_timer.deadline_ms;
    out[4] = child_timer.deadline_ms >> 32;
    out[5] = child_timer.type;
    out[6] = child_timer.active;
    out[7] = child_timer.stopped;
}
int si_runtime_oracle_timer_close(void) {
    if (!on_si())
        return 0;
    if (child_timer_initialized && !si_child_timer_stop(&child_timer))
        return 0;
    si_callback_gate_retire_source(&callbacks, callbacks.source);
    return si_callback_gate_advance_mode(&callbacks, SI_CALLBACK_OWNER_NATIVE, UINT32_MAX);
}
#endif
#endif
