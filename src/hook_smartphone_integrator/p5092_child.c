#include "p5092_child.h"
#include "p5092_runtime_abi.h"
#include "../common/smartphone_app_protocol.h"
#include "../common/async_log.h"
#include <string.h>
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include "p5092_child_fingerprint.h"
#endif
enum {
    CHILD_PROXY = 0x108,
    CHILD_STATE = 0x11d0,
    CHILD_STATES = 0x11d8,
    CHILD_INITIALIZED = 1,
    CHILD_RUNNING = 2,
    CHILD_RUNNING_VPTR = 0x1c1888,
    CHILD_STATE_PROXY = 0x60,
    CHILD_INIT_INFO = 0x24,
    CHILD_ENDPOINT = 0x34,
    CHILD_SERVICE = 0xcc8,
    CHILD_SERVICE_PROXY = CHILD_SERVICE + sizeof(uint32_t),
    CHILD_PENDING_DUMP = 0x20,
    CHILD_DEFAULT_INFO = 0x420,
    CHILD_INFO_COUNT = 0x4c8,
    CHILD_INFO_CAPACITY = 0x4cc,
    CHILD_INFO_ROWS = 0x4d0,
    CHILD_INFO_PAYLOAD = 8,
    CHILD_INFO_LIMIT = 4,
    CHILD_CALLBACK = SI_CHILD_NATIVE_CALLBACK_OFFSET,
    CHILD_PROCESS = SI_CHILD_NATIVE_PROCESS_OFFSET,
    CHILD_STARTING = 1,
    CHILD_PROXY_STARTED = 2,
    CHILD_INITIALIZING = 4,
    CHILD_ERROR_SETUP = SI_OWNER_CORE_ERROR_SETUP,
    CHILD_ERROR_RUNTIME = SI_OWNER_CORE_ERROR_RUNTIME,
    CHILD_USB_INDEX_LIMIT = 3,
    CHILD_CONNECTOR = 0x3d4,
    CHILD_LAUNCH_ADDRESS = 0x184b60,
    CHILD_STOP_ADDRESS = 0x18adb0,
    CHILD_FREE_ADDRESS = 0x16a5f0,
    CHILD_SERVICE_ADDRESS = 0x170e90,
    CHILD_SELECT_ADDRESS = 0x17454c,
    CHILD_BUILD_ADDRESS = 0x16e2dc,
    CHILD_INIT_ADDRESS = 0x174acc,
    CHILD_SETUP_ADDRESS = 0x174828,
    CHILD_WATCHDOG_ADDRESS = 0x17445c,
    CHILD_PUBLISHER = 0xcc4,
    CHILD_PUBLISH_VALID = 1,
    CHILD_USB_FINALIZE_STARTED = 1,
    CHILD_USB_FINALIZE_COMPLETE = 2
};
static uint32_t word(const void *object, size_t offset) {
    uint32_t value;
    memcpy(&value, (const unsigned char *)object + offset, sizeof(value));
    return value;
}
static void put(void *object, size_t offset, uint32_t value) {
    memcpy((unsigned char *)object + offset, &value, sizeof(value));
}
static void *pointer(const void *object, size_t offset) {
    return (void *)(uintptr_t)word(object, offset);
}
static void *proxy(struct si_p5092_child *b) {
    return (unsigned char *)b->owner->controller + CHILD_PROXY;
}
static int on_si(struct si_p5092_child *b) {
    return pthread_equal(b->event_thread, pthread_self());
}
static void publish(struct si_p5092_child *b, unsigned report) {
    b->owner->api.publish(pointer(b->owner->controller, CHILD_PUBLISHER), b->selection.device,
                          SI_OWNER_APP_CARPLAY, report, SI_OWNER_NO_TEARDOWN, CHILD_PUBLISH_VALID);
}
static int empty(const void *info) {
    return !word(info, 0) && !word(info, sizeof(uint32_t)) && !word(info, CHILD_CALLBACK) &&
           !word(info, CHILD_PROCESS);
}
static void *keyed_info(struct si_p5092_child *b, int require_empty) {
    void *p = proxy(b), *found = NULL, *rows = pointer(p, CHILD_INFO_ROWS);
    unsigned count = word(p, CHILD_INFO_COUNT), i;
    if (!count || count > CHILD_INFO_LIMIT || count > word(p, CHILD_INFO_CAPACITY) || !rows ||
        word(p, CHILD_PENDING_DUMP) || word(p, CHILD_PENDING_DUMP + sizeof(uint32_t)) ||
        !empty((unsigned char *)p + CHILD_DEFAULT_INFO))
        return NULL;
    for (i = 0; i < count; i++) {
        void *row = pointer(rows, i * sizeof(uint32_t));
        if (!row || (require_empty && !empty((unsigned char *)row + CHILD_INFO_PAYLOAD)))
            return NULL;
        if (word(row, 0) == SI_OWNER_APP_CARPLAY) {
            if (found)
                return NULL;
            found = (unsigned char *)row + CHILD_INFO_PAYLOAD;
        } else if (!empty((unsigned char *)row + CHILD_INFO_PAYLOAD)) {
            return NULL;
        }
    }
    return found;
}
static void *running(struct si_p5092_child *b) {
    void *state = pointer(b->owner->controller, CHILD_STATES + CHILD_RUNNING * sizeof(uint32_t));
    return state && word(state, 0) == CHILD_RUNNING_VPTR &&
                   pointer(state, CHILD_STATE_PROXY) == proxy(b)
               ? state
               : NULL;
}
static int context_matches(struct si_p5092_child *b) {
    const struct si_native_record *row;
    if (!b->selected || b->failed)
        return 0;
    row = b->owner->api.records.find(proxy(b), b->selection.device);
    return row && (row->payload.method & SI_NATIVE_METHOD_CARPLAY) &&
           row->payload.connection == (b->selection.transport == SI_CHILD_WLAN
                                           ? SI_NATIVE_CONNECTION_WLAN
                                           : SI_NATIVE_CONNECTION_USB) &&
           keyed_info(b, 0) == b->info && running(b) == b->running &&
           word(b->owner->controller, CHILD_STATE) == CHILD_RUNNING &&
           word(proxy(b), SI_OWNER_APP_OFFSET) == SI_OWNER_APP_CARPLAY &&
           word(proxy(b), SI_OWNER_DEVICE_OFFSET) == b->selection.device;
}
static int process_matches(struct si_p5092_child *b) {
    return context_matches(b) && !memcmp(b->info, b->process, sizeof(b->process));
}
static int admit(void *context, const struct si_child_selection *s) {
    struct si_p5092_child *b = context;
    const struct si_native_record *row;
    void *p = proxy(b);
    if (!on_si(b) || b->selected || b->failed || !b->contract.ready(b->contract.context, s) ||
        !keyed_info(b, 1))
        return 0;
    row = b->owner->api.records.find(p, s->device);
    if (!row || !(row->payload.method & SI_NATIVE_METHOD_CARPLAY))
        return 0;
    if (s->transport == SI_CHILD_WLAN)
        return row->payload.connection == SI_NATIVE_CONNECTION_WLAN &&
               si_p5092_owner_ready(b->owner);
    /* USB preparation remains SI-owned. This backend only adopts a genuinely
     * PREPARED selected USB context; it never performs USB preparation itself. */
    return row->payload.connection == SI_NATIVE_CONNECTION_USB && running(b) &&
           word(b->owner->controller, CHILD_STATE) == CHILD_RUNNING &&
           word(p, SI_OWNER_APP_OFFSET) == SI_OWNER_APP_CARPLAY &&
           (word(p, SI_OWNER_CORE_STATE_OFFSET) == SI_RUNTIME_APP_PREPARED ||
            (b->usb_prepared_delivery &&
             word(p, SI_OWNER_CORE_STATE_OFFSET) == SI_RUNTIME_APP_PREPARING)) &&
           word(p, SI_OWNER_DEVICE_OFFSET) == s->device &&
           word(p, SI_OWNER_USB_INDEX_OFFSET) < CHILD_USB_INDEX_LIMIT &&
           !((unsigned char *)p)[SI_OWNER_SERVICE_STARTED_OFFSET];
}
static int prepare(void *context, const struct si_child_selection *s) {
    struct si_p5092_child *b = context;
    void *p = proxy(b);
    if (!admit(context, s))
        return 0;
    b->saved_state = word(b->owner->controller, CHILD_STATE);
    b->saved_app = word(p, SI_OWNER_APP_OFFSET);
    b->saved_core = word(p, SI_OWNER_CORE_STATE_OFFSET);
    b->saved_device = word(p, SI_OWNER_DEVICE_OFFSET);
    b->saved_usb = word(p, SI_OWNER_USB_INDEX_OFFSET);
    b->saved_teardown = ((unsigned char *)p)[SI_OWNER_TEARDOWN_OFFSET];
    b->saved_started = ((unsigned char *)p)[SI_OWNER_SERVICE_STARTED_OFFSET];
    b->selection = *s;
    b->service_proxy = 0;
    b->watchdog_cookie = b->watchdog_pending = b->watchdog_healthy = 0;
    b->selected = 1;
    b->usb_finalize_phase = 0;
    b->info = keyed_info(b, 1);
    memset(b->process, 0, sizeof(b->process));
    b->owner->api.set_state(b->owner->controller, CHILD_RUNNING);
    b->running = running(b);
    if (!b->running || keyed_info(b, 1) != b->info ||
        word(p, SI_OWNER_APP_OFFSET) != b->saved_app ||
        word(p, SI_OWNER_CORE_STATE_OFFSET) != b->saved_core ||
        word(p, SI_OWNER_DEVICE_OFFSET) != b->saved_device ||
        word(p, SI_OWNER_USB_INDEX_OFFSET) != b->saved_usb ||
        ((unsigned char *)p)[SI_OWNER_TEARDOWN_OFFSET] != b->saved_teardown ||
        ((unsigned char *)p)[SI_OWNER_SERVICE_STARTED_OFFSET] != b->saved_started) {
        b->failed = 1;
        return 0;
    }
    put(p, SI_OWNER_APP_OFFSET, SI_OWNER_APP_CARPLAY);
    put(p, SI_OWNER_DEVICE_OFFSET, s->device);
    ((unsigned char *)p)[SI_OWNER_TEARDOWN_OFFSET] = SI_OWNER_NO_TEARDOWN;
    return 1;
}
static int launch(void *context, struct si_callback_source *identity) {
    struct si_p5092_child *b = context;
    int result;
    if (!on_si(b) || !context_matches(b) || !empty(b->info) ||
        (b->selection.transport == SI_CHILD_WLAN &&
         !b->contract.ready(b->contract.context, &b->selection)))
        return 0;
    result = b->native.launch(b->running);
    memcpy(b->process, b->info, sizeof(b->process));
    if (!result)
        return 0;
    if ((int32_t)word(b->info, 0) <= 0 || word(b->info, sizeof(uint32_t)) ||
        !word(b->info, CHILD_PROCESS) ||
        !si_callback_gate_capture_source(b->gate, (uintptr_t)pointer(b->info, CHILD_CALLBACK),
                                         &b->identity)) {
        b->failed = 1;
        return 0;
    }
    *identity = b->identity;
    if (b->channel.publish) {
        struct cp_session_descriptor descriptor;
        if (!si_p5092_child_descriptor(b, &descriptor) ||
            !b->channel.publish(b->channel.context, identity, &descriptor))
            return 0;
    }
    return word(proxy(b), SI_OWNER_CORE_STATE_OFFSET) == CHILD_STARTING;
}
static int init_setup(void *context, const struct si_callback_source *identity) {
    struct si_p5092_child *b = context;
    void *p = proxy(b), *service = (unsigned char *)b->owner->controller + CHILD_SERVICE;
    void *info = (unsigned char *)b->running + CHILD_INIT_INFO;
    uint32_t service_proxy = word(b->owner->controller, CHILD_SERVICE_PROXY);
    if (!on_si(b) || !process_matches(b) || !si_callback_gate_matches_source(b->gate, identity) ||
        word(p, SI_OWNER_CORE_STATE_OFFSET) != CHILD_STARTING || !service_proxy ||
        !b->contract.register_service(b->contract.context, identity))
        return 0;
    if (word(b->owner->controller, CHILD_SERVICE_PROXY) != service_proxy) {
        if (!b->contract.teardown(b->contract.context, identity))
            b->failed = 1;
        return 0;
    }
    /* proxyLost clears this field; the shared reply wrapper can still report.
     * This snapshot supplements producer identity, never reconstructs it. */
    b->service_proxy = service_proxy;
    /* This string is constructed by Running's native constructor at 0x18557c.
     * setString releases/replaces owned storage; no C++ object is zeroed. */
    b->support.strings.set((unsigned char *)b->running + CHILD_ENDPOINT, "",
                           SI_NATIVE_DIGEST_STRING_ENCODING, SI_NATIVE_DIGEST_STRING_INFER_COUNT,
                           SI_NATIVE_DIGEST_STRING_COPY_FLAG);
    put(p, SI_OWNER_CORE_STATE_OFFSET, CHILD_PROXY_STARTED);
    cp_log_printf("[si-child] init_setup begin launch=%llu revision=%llu pid=%u\n",
                  (unsigned long long)identity->launch, (unsigned long long)identity->revision,
                  word(b->process, 0));
    b->native.select(service, b->native.service(SI_OWNER_APP_CARPLAY));
    b->native.build_info(p, b->selection.device, info);
    cp_log_printf("[si-child] request=init stage=enter launch=%llu\n",
                  (unsigned long long)identity->launch);
    b->native.init(service, info);
    cp_log_printf("[si-child] request=init stage=returned launch=%llu\n",
                  (unsigned long long)identity->launch);
    cp_log_printf("[si-child] request=setup stage=enter launch=%llu\n",
                  (unsigned long long)identity->launch);
    b->native.setup(service);
    cp_log_printf("[si-child] request=setup stage=returned launch=%llu\n",
                  (unsigned long long)identity->launch);
    put(p, SI_OWNER_CORE_STATE_OFFSET, CHILD_INITIALIZING);
    b->initialized = 1;
    return 1; /* Requests submitted; no SETUP_COMPLETED/media ACK is invented. */
}
/* The runtime intercept binds these timer entries to the actual child source.
 * It arms type1 from keyed app-info +58 (signed <=0 defaults to 30000ms),
 * invalidating already queued prior registrations. Never call Abstract's stock
 * watchdog sender: it writes shared native cookie/state and creates untagged jobs. */
static void watchdog_cancel(struct si_p5092_child *b) {
    b->watchdog_pending = b->watchdog_healthy = 0;
    b->native.timer_cancel((unsigned char *)b->owner->controller +
                               SI_RUNTIME_TIMER_CONTROLLER_OFFSET,
                           SI_OWNER_APP_CARPLAY);
}
static int watchdog_next(struct si_p5092_child *b) {
    void *service = (unsigned char *)b->owner->controller + CHILD_SERVICE;
    /* Internal policy, stricter than stock 16-bit rollover: stop before a
     * previous cookie could match a delayed reply from this same launch. */
    if (b->watchdog_cookie >= UINT16_MAX || !b->service_proxy ||
        word(b->owner->controller, CHILD_SERVICE_PROXY) != b->service_proxy) {
        cp_log_printf("[si-child] watchdog request refused launch=%llu cookie=%u proxy=%u\n",
                      (unsigned long long)b->identity.launch, b->watchdog_cookie,
                      word(b->owner->controller, CHILD_SERVICE_PROXY));
        return 0;
    }
    b->watchdog_cookie++;
    b->watchdog_pending = 1;
    b->watchdog_healthy = 0;
    /* Preserve signed halfword ABI without implementation-defined unsigned
     * to signed narrowing at the 0x8000 boundary. */
    b->native.watchdog(service,
                       (int16_t)(b->watchdog_cookie <= INT16_MAX
                                     ? (int32_t)b->watchdog_cookie
                                     : (int32_t)b->watchdog_cookie - ((int32_t)UINT16_MAX + 1)));
    b->native.timer_arm((unsigned char *)b->owner->controller + SI_RUNTIME_TIMER_CONTROLLER_OFFSET,
                        SI_OWNER_APP_CARPLAY, SI_RUNTIME_TIMER_TYPE_WATCHDOG);
    /* Submission is not health. The native wrapper may enqueue an untagged
     * send-failure job, which SI_CHILD consumes; lack of OK fails the deadline. */
    return 1;
}
static void watchdog_start(struct si_p5092_child *b) {
    watchdog_cancel(b); /* Retire startup deadline, including queued expiry. */
    if (!word(b->info, SI_RUNTIME_WATCHDOG_DISABLED_OFFSET) && !watchdog_next(b))
        si_child_notify(b->child, &b->identity, SI_CHILD_FAILURE);
}
static void watchdog_event(struct si_p5092_child *b, enum si_callback_kind kind, uint32_t cookie,
                           uint32_t state) {
    if (!b->watchdog_pending ||
        (b->child->phase != SI_CHILD_INITIALIZED && b->child->phase != SI_CHILD_RUNNING))
        return;
    if (kind == SI_CALLBACK_TIMER) {
        if (state != SI_RUNTIME_TIMER_TYPE_WATCHDOG)
            return;
        if (!b->watchdog_healthy) {
            cp_log_printf("[si-child] watchdog timeout launch=%llu cookie=%u\n",
                          (unsigned long long)b->identity.launch, b->watchdog_cookie);
            si_child_notify(b->child, &b->identity, SI_CHILD_FAILURE);
        } else if (!watchdog_next(b))
            si_child_notify(b->child, &b->identity, SI_CHILD_FAILURE);
    } else {
        int32_t expected = b->watchdog_cookie <= INT16_MAX
                               ? (int32_t)b->watchdog_cookie
                               : (int32_t)b->watchdog_cookie - ((int32_t)UINT16_MAX + 1);
        if (cookie != (uint32_t)expected)
            return;
        switch (state) {
        case CP_SMARTPHONE_WATCHDOG_OK:
            b->watchdog_healthy = 1;
            break;
        case CP_SMARTPHONE_WATCHDOG_UNKNOWN:
            b->watchdog_healthy = 0;
            break;
        case CP_SMARTPHONE_WATCHDOG_NOK:
        case CP_SMARTPHONE_WATCHDOG_DECODER_NOK:
            cp_log_printf("[si-child] watchdog failure launch=%llu cookie=%u state=%u\n",
                          (unsigned long long)b->identity.launch, b->watchdog_cookie, state);
            si_child_notify(b->child, &b->identity, SI_CHILD_FAILURE);
            break;
        default: /* NONE and unconfirmed values do not establish health. */
            break;
        }
    }
}
static int stop(void *context) {
    struct si_p5092_child *b = context;
    int service_ok = 1;
    if (!on_si(b))
        return 0;
    if (!b->selected)
        return 1; /* Guard reserved, original registration still retiring. */
    if (!process_matches(b))
        return 0;
    watchdog_cancel(b);
    if (b->channel.retire)
        service_ok = b->channel.retire(b->channel.context, &b->identity);
    if (empty(b->info))
        return service_ok;
    if (b->initialized)
        service_ok = b->contract.teardown(b->contract.context, &b->identity) && service_ok;
    cp_log_printf("[si-child] stop requested launch=%llu revision=%llu pid=%u initialized=%u\n",
                  (unsigned long long)b->identity.launch, (unsigned long long)b->identity.revision,
                  word(b->process, 0), b->initialized);
    b->native.stop(b->info);
    return service_ok; /* Native stop helper is void, not confirmed process exit. */
}
static void dead(void *context) {
    struct si_p5092_child *b = context;
    if (!on_si(b) || !process_matches(b)) {
        b->failed = 1;
        return;
    }
    watchdog_cancel(b);
    if (b->channel.retire && !b->channel.retire(b->channel.context, &b->identity)) {
        b->failed = 1;
        return;
    }
    /* Avoid controller process-dead's automatic STOPPED/retry FSM. The core
     * owns restart admission/barrier; native freeProcess owns actual deletion. */
    b->native.free_process(proxy(b), SI_OWNER_APP_CARPLAY);
    if (!empty(b->info)) {
        b->failed = 1;
        return;
    }
    if (((unsigned char *)proxy(b))[SI_OWNER_SERVICE_STARTED_OFFSET]) {
        ((unsigned char *)proxy(b))[SI_OWNER_SERVICE_STARTED_OFFSET] = 0;
        publish(b, SI_OWNER_REPORT_SERVICE_STOPPED);
    }
    put(proxy(b), SI_OWNER_CORE_STATE_OFFSET, SI_OWNER_REPORT_STOPPED);
    publish(b, SI_OWNER_REPORT_STOPPED);
}
static int quiescent(void *context) {
    struct si_p5092_child *b = context;
    if (!on_si(b) || b->failed)
        return 0;
    if (!b->selected)
        return si_p5092_owner_ready(b->owner) && keyed_info(b, 1);
    return context_matches(b) && keyed_info(b, 1) == b->info;
}
static int usb_finalized(struct si_p5092_child *b) {
    if (!b->selected || b->selection.transport != SI_CHILD_USB) {
        return 1;
    }
    if (b->usb_finalize_phase == CHILD_USB_FINALIZE_COMPLETE) {
        return 1;
    }
    void *handler = (unsigned char *)b->owner->controller + SI_RUNTIME_MEDIA_HANDLER_OFFSET;
    if (pointer(handler, SI_RUNTIME_MEDIA_HANDLER_PROXY_OFFSET) != proxy(b)) {
        b->failed = 1;
        cp_log_puts("[si-child] USB finalize failed reason=handler_proxy; retaining ownership\n");
        return 0;
    }
    unsigned state = word(handler, SI_RUNTIME_MEDIA_HANDLER_STATE_OFFSET);
    if (!b->usb_finalize_phase) {
        if (state != SI_RUNTIME_MEDIA_IDLE) {
            b->failed = 1;
            cp_log_printf("[si-child] USB finalize failed reason=handler_busy state=%u; "
                          "retaining ownership\n",
                          state);
            return 0;
        }
        b->usb_finalize_phase = CHILD_USB_FINALIZE_STARTED;
        cp_log_printf("[si-child] USB finalize begin launch=%llu revision=%llu device=%u "
                      "usb_slot=%u source=stock_media_handler\n",
                      (unsigned long long)b->identity.launch,
                      (unsigned long long)b->identity.revision, b->selection.device, b->saved_usb);
        /* Stock finalization owns the SwitchPort job and its 64-bit job IDs.
         * Keep the selected context/row until that handler has drained; no
         * direct PPS command, port selection or synthetic completion here. */
        b->native.usb_finalize(handler, SI_RUNTIME_MEDIA_FINALIZE_NORMAL,
                               SI_RUNTIME_MEDIA_FINALIZE_NO_DEACTIVATION_FLAG);
        state = word(handler, SI_RUNTIME_MEDIA_HANDLER_STATE_OFFSET);
        cp_log_printf("[si-child] USB finalize submitted launch=%llu state=%u stage=%u "
                      "pending=%u\n",
                      (unsigned long long)b->identity.launch, state,
                      word(handler, SI_RUNTIME_MEDIA_HANDLER_STAGE_OFFSET),
                      word(handler, SI_RUNTIME_MEDIA_HANDLER_FINALIZE_PENDING_OFFSET));
    }
    if (state == SI_RUNTIME_MEDIA_FINALIZING) {
        return 0;
    }
    uint64_t switch_job, other_job, pending_job;
    memcpy(&switch_job, (unsigned char *)handler + SI_RUNTIME_MEDIA_HANDLER_SWITCH_JOB_OFFSET,
           sizeof(switch_job));
    memcpy(&other_job, (unsigned char *)handler + SI_RUNTIME_MEDIA_HANDLER_OTHER_JOB_OFFSET,
           sizeof(other_job));
    memcpy(&pending_job, (unsigned char *)handler + SI_RUNTIME_MEDIA_HANDLER_PENDING_JOB_OFFSET,
           sizeof(pending_job));
    if (state != SI_RUNTIME_MEDIA_IDLE || switch_job != SI_RUNTIME_MEDIA_NO_JOB ||
        other_job != SI_RUNTIME_MEDIA_NO_JOB || pending_job != SI_RUNTIME_MEDIA_NO_JOB ||
        word(handler, SI_RUNTIME_MEDIA_HANDLER_STAGE_OFFSET) != SI_RUNTIME_MEDIA_NO_STAGE ||
        word(handler, SI_RUNTIME_MEDIA_HANDLER_FINALIZE_PENDING_OFFSET)) {
        b->failed = 1;
        cp_log_printf("[si-child] USB finalize failed reason=undrained_handler state=%u "
                      "stage=%u pending=%u switch_pending=%u other_pending=%u "
                      "retained_pending=%u; retaining ownership\n",
                      state, word(handler, SI_RUNTIME_MEDIA_HANDLER_STAGE_OFFSET),
                      word(handler, SI_RUNTIME_MEDIA_HANDLER_FINALIZE_PENDING_OFFSET),
                      switch_job != SI_RUNTIME_MEDIA_NO_JOB, other_job != SI_RUNTIME_MEDIA_NO_JOB,
                      pending_job != SI_RUNTIME_MEDIA_NO_JOB);
        return 0;
    }
    cp_log_printf("[si-child] USB finalize complete launch=%llu revision=%llu "
                  "source=stock_media_handler\n",
                  (unsigned long long)b->identity.launch, (unsigned long long)b->identity.revision);
    b->usb_finalize_phase = CHILD_USB_FINALIZE_COMPLETE;
    return 1;
}
static int barrier(void *context) {
    struct si_p5092_child *b = context;
    return on_si(b) && (!b->channel.drained || b->channel.drained(b->channel.context)) &&
           b->contract.drained(b->contract.context, &b->identity) && usb_finalized(b) &&
           (!b->selected || b->selection.transport != SI_CHILD_USB ||
            b->contract.finalization_drained(b->contract.context, &b->identity));
}
static int restore(void *context) {
    struct si_p5092_child *b = context;
    void *p = proxy(b);
    if (!quiescent(context)) {
        return 0;
    }
    if (!b->selected) {
        return 1;
    }
    /* USB preparation belongs to this completed attempt, not to an idle
     * context we temporarily borrowed. Restoring its PREPARING/PREPARED
     * snapshot leaves CarPlay selected after process deletion: stock Running
     * connect tests app != NONE and refuses the next connection as still busy.
     * Only release these fields after quiescence and the lifecycle barrier;
     * USB detection, preparation and physical port ownership remain stock. */
    const unsigned usb = b->selection.transport == SI_CHILD_USB;
    const uint32_t app = usb ? SI_OWNER_APP_NONE : b->saved_app;
    const uint32_t core = usb ? SI_OWNER_CORE_UNKNOWN : b->saved_core;
    const uint32_t device = usb ? SI_OWNER_DEVICE_NONE : b->saved_device;
    const uint32_t slot = usb ? SI_OWNER_USB_NONE : b->saved_usb;
    put(p, SI_OWNER_APP_OFFSET, app);
    put(p, SI_OWNER_CORE_STATE_OFFSET, core);
    put(p, SI_OWNER_DEVICE_OFFSET, device);
    put(p, SI_OWNER_USB_INDEX_OFFSET, slot);
    ((unsigned char *)p)[SI_OWNER_TEARDOWN_OFFSET] = usb ? SI_OWNER_NO_TEARDOWN : b->saved_teardown;
    ((unsigned char *)p)[SI_OWNER_SERVICE_STARTED_OFFSET] = usb ? 0 : b->saved_started;
    b->owner->api.set_state(b->owner->controller, b->saved_state);
    if (word(b->owner->controller, CHILD_STATE) != b->saved_state ||
        word(p, SI_OWNER_APP_OFFSET) != app || word(p, SI_OWNER_CORE_STATE_OFFSET) != core ||
        word(p, SI_OWNER_DEVICE_OFFSET) != device || word(p, SI_OWNER_USB_INDEX_OFFSET) != slot ||
        keyed_info(b, 1) != b->info) {
        b->failed = 1;
        cp_log_puts("[si-child] native restore conflict; retaining ownership\n");
        return 0;
    }
    cp_log_printf("[si-child] native release transport=%s launch=%llu revision=%llu "
                  "selected_device=%u saved_core=%u app=%u core=%u device=%u usb_slot=%u\n",
                  usb ? "usb" : "wlan", (unsigned long long)b->identity.launch,
                  (unsigned long long)b->identity.revision, b->selection.device, b->saved_core, app,
                  core, device, slot);
    b->selected = b->initialized = 0;
    b->service_proxy = 0;
    return 1;
}
static void event_stop_trace(struct si_p5092_child *b, const struct si_callback_source *identity,
                             const char *reason, enum si_callback_kind kind, uint32_t first,
                             uint32_t second) {
    if (!b->child->stop_sent) {
        cp_log_printf("[si-child] stop event reason=%s kind=%u first=%u second=%u "
                      "launch=%llu revision=%llu phase=%u\n",
                      reason, (unsigned)kind, first, second, (unsigned long long)identity->launch,
                      (unsigned long long)identity->revision, (unsigned)b->child->phase);
    }
}
static void owned(void *context, const struct si_callback_source *identity,
                  enum si_callback_kind kind, uint32_t first, uint32_t second) {
    struct si_p5092_child *b = context;
    if (!on_si(b) || !identity || identity->launch != b->child->identity.launch ||
        identity->revision != b->child->identity.revision ||
        identity->app != b->child->identity.app)
        return;
    if (!process_matches(b)) {
        void *p = proxy(b);
        const struct si_native_record *row = b->owner->api.records.find(p, b->selection.device);
        cp_log_printf(
            "[si-child] native conflict details selected=%u row_present=%u "
            "row_connection=%u row_method=0x%x state=%u app=%u core=%u device=%u "
            "info_same=%u running_same=%u default_empty=%u dump_pending=%u\n",
            b->selection.device, row != NULL, row ? row->payload.connection : 0,
            row ? row->payload.method : 0, word(b->owner->controller, CHILD_STATE),
            word(p, SI_OWNER_APP_OFFSET), word(p, SI_OWNER_CORE_STATE_OFFSET),
            word(p, SI_OWNER_DEVICE_OFFSET), keyed_info(b, 0) == b->info, running(b) == b->running,
            empty((unsigned char *)p + CHILD_DEFAULT_INFO),
            !!(word(p, CHILD_PENDING_DUMP) || word(p, CHILD_PENDING_DUMP + sizeof(uint32_t))));
        b->failed = 1;
        cp_log_puts("[si-child] native process/context conflict; retaining ownership\n");
        return;
    }
    if ((kind == SI_CALLBACK_APP_STATE || kind == SI_CALLBACK_WATCHDOG ||
         (kind == SI_CALLBACK_TIMER && b->watchdog_pending)) &&
        b->initialized && word(b->owner->controller, CHILD_SERVICE_PROXY) != b->service_proxy) {
        cp_log_puts("[si-child] service proxy changed; stopping before accepting reply\n");
        si_child_notify(b->child, identity, SI_CHILD_FAILURE);
        return;
    }
    if (kind == SI_CALLBACK_TIMER) {
        cp_log_printf("[si-child] timer delivered launch=%llu revision=%llu type=%u phase=%u\n",
                      (unsigned long long)identity->launch, (unsigned long long)identity->revision,
                      second, (unsigned)b->child->phase);
    }
    if (kind == SI_CALLBACK_WATCHDOG ||
        (kind == SI_CALLBACK_TIMER && second == SI_RUNTIME_TIMER_TYPE_WATCHDOG))
        watchdog_event(b, kind, first, second);
    else if (kind == SI_CALLBACK_PROCESS_DEAD)
        si_child_notify(b->child, identity, SI_CHILD_PROCESS_EXIT);
    else if (kind == SI_CALLBACK_CHILD_PROXY_LOST ||
             (kind == SI_CALLBACK_CHILD_CHANNEL_LOST && b->channel.publish)) {
        event_stop_trace(b, identity,
                         kind == SI_CALLBACK_CHILD_PROXY_LOST ? "comm_proxy_lost"
                                                              : "session_channel_lost",
                         kind, first, second);
        si_child_notify(b->child, identity, SI_CHILD_FAILURE);
    } else if (kind == SI_CALLBACK_CHILD_TEARDOWN || kind == SI_CALLBACK_CHILD_RESTART) {
        event_stop_trace(b, identity,
                         kind == SI_CALLBACK_CHILD_TEARDOWN ? "service_teardown"
                                                            : "service_restart",
                         kind, first, second);
        si_child_stop(b->child);
    } else if (kind == SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED) {
        /* Parameter delivery is observable, but never a service-start trigger. */
        cp_log_printf("[si-child] parameters accepted launch=%llu revision=%llu\n",
                      (unsigned long long)identity->launch, (unsigned long long)identity->revision);
    } else if (kind == SI_CALLBACK_APP_STATE && first == CHILD_PROXY_STARTED) {
        cp_log_printf("[si-child] COMM proxy ready launch=%llu revision=%llu\n",
                      (unsigned long long)identity->launch, (unsigned long long)identity->revision);
        si_child_notify(b->child, identity, SI_CHILD_PROXY_READY);
    } else if (kind == SI_CALLBACK_APP_STATE && first == SI_OWNER_CORE_INITIALIZED &&
               b->child->phase == SI_CHILD_INITIALIZING) {
        put(proxy(b), SI_OWNER_CORE_STATE_OFFSET, SI_OWNER_CORE_INITIALIZED);
        si_child_notify(b->child, identity, SI_CHILD_SETUP_COMPLETE);
        publish(b, SI_OWNER_CORE_INITIALIZED);
        watchdog_start(b);
    } else if (kind == SI_CALLBACK_APP_STATE && first == SI_OWNER_REPORT_SERVICE_STARTED &&
               b->child->phase == SI_CHILD_INITIALIZED) {
        si_child_notify(b->child, identity, SI_CHILD_MEDIA_STARTED);
        ((unsigned char *)proxy(b))[SI_OWNER_SERVICE_STARTED_OFFSET] = 1;
        publish(b, SI_OWNER_REPORT_SERVICE_STARTED);
    } else if ((kind == SI_CALLBACK_APP_STATE &&
                (first == CHILD_ERROR_SETUP || first == CHILD_ERROR_RUNTIME)) ||
               (kind == SI_CALLBACK_TIMER && second == SI_RUNTIME_TIMER_TYPE_STARTUP &&
                b->child->phase == SI_CHILD_STARTING)) {
        event_stop_trace(b, identity,
                         kind == SI_CALLBACK_TIMER ? "startup_timeout" : "service_error", kind,
                         first, second);
        si_child_notify(b->child, identity, SI_CHILD_FAILURE);
    } else {
        cp_log_printf("[si-child] callback ignored kind=%u value=%u phase=%u\n", (unsigned)kind,
                      first, (unsigned)b->child->phase);
    }
}
int si_p5092_child_bind(struct si_p5092_child *b, struct si_child_lifecycle *child,
                        struct si_callback_gate *gate, struct si_p5092_owner_context *owner,
                        const struct si_p5092_support *support,
                        const struct si_p5092_child_native *native,
                        const struct si_p5092_child_contract *contract) {
    const struct si_child_api api = {admit,     prepare, launch,  init_setup, stop, dead,
                                     quiescent, barrier, restore, owned,      b};
    if (!b || !child || !gate || !owner || !owner->controller || !owner->api.set_state ||
        !owner->api.records.find || !owner->api.publish || !support || !support->strings.set ||
        !native || !native->launch || !native->stop || !native->free_process || !native->service ||
        !native->select || !native->build_info || !native->init || !native->setup ||
        !native->watchdog || !native->timer_arm || !native->timer_cancel || !native->usb_finalize ||
        !contract || !contract->ready || !contract->register_service || !contract->teardown ||
        !contract->drained || !contract->finalization_drained) {
        return 0;
    }
    memset(b, 0, sizeof(*b));
    b->event_thread = pthread_self();
    b->child = child;
    b->gate = gate;
    b->owner = owner;
    b->support = *support;
    b->native = *native;
    b->contract = *contract;
    return si_child_init(child, gate, &api) == SI_CHILD_APPLIED;
}
int si_p5092_child_set_channel(struct si_p5092_child *b,
                               const struct si_p5092_child_channel *channel) {
    if (!b || !on_si(b) || !channel || !channel->publish || !channel->retire || !channel->drained ||
        b->selected || b->child->phase != SI_CHILD_IDLE || b->channel.publish ||
        b->gate->mode != SI_CALLBACK_OWNER_NATIVE)
        return 0;
    b->channel = *channel;
    return 1;
}
int si_p5092_child_descriptor(struct si_p5092_child *b, struct cp_session_descriptor *out) {
    struct cp_session_descriptor d;
    uint64_t pid;
    if (!b || !out || !on_si(b) || !process_matches(b) ||
        !si_callback_gate_matches_source(b->gate, &b->identity) ||
        b->child->phase < SI_CHILD_STARTING || b->child->phase > SI_CHILD_RUNNING)
        return 0;
    memcpy(&pid, b->process, sizeof(pid));
    if (!pid || pid > INT32_MAX)
        return 0;
    d.transport = b->selection.transport == SI_CHILD_USB ? CP_SESSION_USB : CP_SESSION_WLAN;
    d.pid = (uint32_t)pid;
    d.device = b->selection.device;
    d.connector = word(proxy(b), CHILD_CONNECTOR);
    d.usb_slot = word(proxy(b), SI_OWNER_USB_INDEX_OFFSET);
    if ((d.transport == CP_SESSION_USB && d.usb_slot >= CHILD_USB_INDEX_LIMIT) ||
        (d.transport == CP_SESSION_WLAN && d.usb_slot != CP_SESSION_NO_USB_SLOT))
        return 0;
    d.launch = b->identity.launch;
    d.revision = b->identity.revision;
    d.epoch = b->selection.epoch;
    d.generation = b->selection.generation;
    if (!cp_session_descriptor_valid(&d))
        return 0;
    *out = d;
    return 1;
}
int si_p5092_child_prepare(struct si_p5092_child_native *native) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    struct si_p5092_child_native candidate;
    size_t i;
    if (!native)
        return 0;
    for (i = 0; i < sizeof(si_child_checks) / sizeof(si_child_checks[0]); i++)
        if (memcmp((const void *)si_child_checks[i].address, si_child_checks[i].bytes,
                   si_child_checks[i].size))
            return 0;
    candidate.launch = (int (*)(void *))CHILD_LAUNCH_ADDRESS;
    candidate.stop = (void (*)(void *))CHILD_STOP_ADDRESS;
    candidate.free_process = (void (*)(void *, uint32_t))CHILD_FREE_ADDRESS;
    candidate.service = (unsigned (*)(unsigned))CHILD_SERVICE_ADDRESS;
    candidate.select = (void (*)(void *, unsigned))CHILD_SELECT_ADDRESS;
    candidate.build_info = (void (*)(void *, uint32_t, void *))CHILD_BUILD_ADDRESS;
    candidate.init = (void (*)(void *, const void *))CHILD_INIT_ADDRESS;
    candidate.setup = (void (*)(void *))CHILD_SETUP_ADDRESS;
    candidate.watchdog = (void (*)(void *, int16_t))CHILD_WATCHDOG_ADDRESS;
    candidate.timer_arm = (void (*)(void *, uint32_t, uint32_t))SI_RUNTIME_TIMER_ARM_ADDRESS;
    candidate.timer_cancel = (void (*)(void *, uint32_t))SI_RUNTIME_TIMER_CANCEL_ADDRESS;
    candidate.usb_finalize =
        (void (*)(void *, unsigned, unsigned))SI_RUNTIME_MEDIA_FINALIZE_ADDRESS;
    *native = candidate;
    return 1;
#else
    (void)native;
    return 0;
#endif
}
