#include "child_session.h"
#include "../common/async_log.h"
#include <string.h>
#include <unistd.h>

static int on_si(struct si_child_session *s) {
    return s && pthread_equal(s->owner, pthread_self());
}
static int fail(struct si_child_session *s, const char *operation) {
    s->phase = SI_CHILD_SESSION_FAULT;
    cp_log_printf("[si-child] session fault operation=%s; retaining ownership\n", operation);
    return 0;
}
static int ready(void *context, const struct si_child_selection *selection) {
    struct si_child_session *s = context;
    return on_si(s) &&
           (s->phase == SI_CHILD_SESSION_IDLE || s->phase == SI_CHILD_SESSION_LAUNCHING) &&
           s->counter < UINT64_MAX &&
           si_child_transport_ready(s->transport) == SI_CHILD_TRANSPORT_READY &&
           s->api.admit(s->api.context, selection);
}
static int register_service(void *context, const struct si_callback_source *source) {
    struct si_child_session *s = context;
    return on_si(s) && s->current.phase == SI_REGISTRATION_OPEN && !s->current.fault &&
           source->launch == s->current.reply.identity.launch &&
           source->revision == s->current.reply.identity.revision &&
           source->app == s->current.reply.identity.app &&
           *s->api.borrowed_slot == (uint32_t)(uintptr_t)s->current.wrapper;
}
static int retire(void *context, const struct si_callback_source *source) {
    struct si_child_session *s = context;
    if (!on_si(s) || s->phase == SI_CHILD_SESSION_FAULT)
        return 0;
    s->phase = SI_CHILD_SESSION_CLEANUP;
    int channel = si_child_transport_retire(s->transport, source);
    int producers = s->api.cancel_producers(s->api.context, source);
    int registration = s->current.phase == SI_REGISTRATION_EMPTY ||
                       s->current.phase == SI_REGISTRATION_DISPOSED ||
                       si_child_registration_retire(&s->current);
    return channel && producers && registration;
}
static int original_closed(struct si_child_session *s) {
    if (s->original.phase == SI_REGISTRATION_EMPTY || s->original.phase == SI_REGISTRATION_DISPOSED)
        return 1;
    return si_child_registration_poll(&s->original) && si_child_registration_dispose(&s->original);
}
static int drained(void *context, const struct si_callback_source *source) {
    struct si_child_session *s = context;
    if (!on_si(s) || !retire(s, source) || !s->api.producers_drained(s->api.context) ||
        !si_child_transport_drained(s->transport) || !original_closed(s))
        return 0;
    if (s->current.phase != SI_REGISTRATION_EMPTY && s->current.phase != SI_REGISTRATION_DISPOSED &&
        (!si_child_registration_poll(&s->current) || !si_child_registration_dispose(&s->current)))
        return 0;
    if (!si_callback_gate_child_drained(s->gate))
        return 0;
    /* Preparation can fail before any original registration is adopted. Its
     * unchanged native wrapper must not be destroyed/reconstructed on abort. */
    if (s->original.phase == SI_REGISTRATION_EMPTY)
        return 1;
    if (!s->original_restored) {
        if (!s->api.original_slot ||
            *s->api.original_slot != (uint32_t)(uintptr_t)s->original.original_wrapper)
            return fail(s, "original outer registry changed");
        if (!si_child_registration_restore_original(
                &s->original, &s->api.registration, s->api.factory,
                (void *)s->api.original_listener, (void *)s->api.original_reply))
            return 0;
        if (*s->api.original_slot != (uint32_t)(uintptr_t)s->original.original_wrapper ||
            (*s->api.borrowed_slot && *s->api.borrowed_slot != *s->api.original_slot))
            return fail(s, "original restore slot mismatch");
        s->original_restored = 1;
    }
    return 1;
}
static int publish(void *context, const struct si_callback_source *source,
                   const struct cp_session_descriptor *descriptor) {
    struct si_child_session *s = context;
    if (!on_si(s) || s->phase != SI_CHILD_SESSION_LAUNCHING ||
        s->original.phase != SI_REGISTRATION_DISPOSED || s->counter == UINT64_MAX ||
        (s->has_bootstrap && !s->api.admit(s->api.context, &s->child->selection)))
        return 0;
    if (!si_child_registration_open(&s->current, s->gate, s->scheduler, source, ++s->counter,
                                    &s->api.registration, s->api.factory, s->api.borrowed_slot))
        return 0;
    return s->has_bootstrap
               ? si_child_transport_publish_bootstrap(s->transport, source, descriptor, geteuid(),
                                                      &s->bootstrap)
               : si_child_transport_publish(s->transport, source, descriptor, geteuid());
}
static int finalization_drained(void *context, const struct si_callback_source *source) {
    struct si_child_session *s = context;
    if (!on_si(s) || !source || s->phase != SI_CHILD_SESSION_CLEANUP ||
        s->child->selection.transport != SI_CHILD_USB ||
        source->launch != s->child->identity.launch ||
        source->revision != s->child->identity.revision || source->app != s->child->identity.app ||
        !si_callback_gate_child_drained(s->gate)) {
        return 0;
    }
    /* A cancelled prepared reservation has no launched source yet (all zero).
     * This is an SI-only internal proof for the current cleanup, not an IPC
     * acknowledgement or registration grant.
     * The native handler has retired its jobs and queued FINALIZING/FINALIZED
     * on this same SI AO. Drain those old reports under managed ownership
     * before a new USB generation can reuse the selected context. */
    if (!s->finalization_fence &&
        !si_native_scheduler_fence(s->scheduler, &s->finalization_fence)) {
        return fail(s, "USB finalization fence enqueue");
    }
    enum si_native_fence_status status =
        si_native_scheduler_fence_status(s->scheduler, s->finalization_fence);
    if (status == SI_NATIVE_FENCE_FAILED) {
        return fail(s, "USB finalization fence failed");
    }
    return status == SI_NATIVE_FENCE_COMPLETE;
}
struct si_p5092_child_contract si_child_session_contract(struct si_child_session *s) {
    const struct si_p5092_child_contract contract = {ready,   register_service,     retire,
                                                     drained, finalization_drained, s};
    return contract;
}
static int channel_drained(void *context) {
    struct si_child_session *s = context;
    return on_si(s) && si_child_transport_drained(s->transport);
}
struct si_p5092_child_channel si_child_session_channel(struct si_child_session *s) {
    const struct si_p5092_child_channel channel = {publish, retire, channel_drained, s};
    return channel;
}
int si_child_session_init(struct si_child_session *s, struct si_child_lifecycle *child,
                          struct si_callback_gate *gate, struct si_native_scheduler *scheduler,
                          struct si_child_channel *transport,
                          const struct si_child_session_api *api) {
    if (!s || !child || !gate || !scheduler || !transport || !api || !api->admit ||
        !api->cancel_producers || !api->producers_drained || !api->factory ||
        !api->original_listener || !api->original_reply || !api->original_slot ||
        !api->borrowed_slot || !api->registration.construct ||
        !api->registration.unregister_service || !api->registration.connect ||
        !api->registration.disconnect || !api->registration.release ||
        !api->registration.proxy_vtable || !api->registration.service_vtable ||
        !api->copy.copy_proxy || !api->copy.empty_proxy || !api->copy.assign_reference ||
        !api->copy.destroy_proxy || !pthread_equal(gate->event_thread, pthread_self()) ||
        !pthread_equal(scheduler->event_thread, pthread_self())) {
        return 0;
    }
    memset(s, 0, sizeof(*s));
    s->owner = pthread_self();
    s->child = child;
    s->gate = gate;
    s->scheduler = scheduler;
    s->transport = transport;
    s->api = *api;
    return 1;
}
static int start(struct si_child_session *s, const struct si_child_selection *selection,
                 const struct cp_session_bootstrap *b) {
    if (!selection ||
        (b && (selection->transport != SI_CHILD_WLAN || !cp_session_bootstrap_valid(b))))
        return 0;
    if (!on_si(s) || s->phase != SI_CHILD_SESSION_IDLE ||
        si_child_reserve(s->child, selection) != SI_CHILD_APPLIED)
        return 0;
    s->has_bootstrap = b != NULL;
    s->finalization_fence = 0;
    memset(&s->bootstrap, 0, sizeof(s->bootstrap));
    if (b)
        s->bootstrap = *b;
    /* SI already prepared USB. Retain that actual context before the stock
     * launch caller records STARTING; registration retirement may take several
     * controller turns. WLAN keeps its existing preparation order. */
    if (selection->transport == SI_CHILD_USB &&
        si_child_prepare_reserved(s->child) != SI_CHILD_APPLIED) {
        s->phase = SI_CHILD_SESSION_CLEANUP;
        return 0;
    }
    s->phase = SI_CHILD_SESSION_ORIGINAL_RETIRING;
    struct si_child_registration_api original_api = s->api.registration;
    original_api.release = s->api.copy.destroy_proxy;
    if (!si_child_registration_adopt_original(
            &s->original, s->gate, s->scheduler, s->api.original_slot, s->api.borrowed_slot,
            &original_api, &s->api.copy, s->api.original_listener, s->api.original_reply) ||
        !si_child_registration_retire(&s->original))
        return fail(s, "original registration retirement");
    return 1;
}
int si_child_session_start(struct si_child_session *s, const struct si_child_selection *selection) {
    return start(s, selection, NULL);
}
int si_child_session_start_bootstrap(struct si_child_session *s,
                                     const struct si_child_selection *selection,
                                     const struct cp_session_bootstrap *b) {
    return b && start(s, selection, b);
}
int si_child_session_stop(struct si_child_session *s) {
    if (!on_si(s) || s->phase == SI_CHILD_SESSION_FAULT)
        return 0;
    if (s->phase == SI_CHILD_SESSION_IDLE)
        return 1;
    s->phase = SI_CHILD_SESSION_CLEANUP;
    return si_child_stop(s->child) != SI_CHILD_FAILED;
}
int si_child_session_poll(struct si_child_session *s) {
    if (!on_si(s) || s->phase == SI_CHILD_SESSION_FAULT)
        return 0;
    if (s->phase == SI_CHILD_SESSION_ORIGINAL_RETIRING) {
        if (!original_closed(s))
            return !s->original.fault;
        s->phase = SI_CHILD_SESSION_LAUNCHING;
        if (si_child_launch_reserved(s->child) != SI_CHILD_APPLIED)
            s->phase = SI_CHILD_SESSION_CLEANUP;
        else
            s->phase = SI_CHILD_SESSION_ACTIVE;
    }
    if (s->phase == SI_CHILD_SESSION_ACTIVE &&
        (s->child->phase == SI_CHILD_STOPPING || s->child->phase == SI_CHILD_CLEANUP))
        s->phase = SI_CHILD_SESSION_CLEANUP;
    if (s->phase == SI_CHILD_SESSION_CLEANUP &&
        si_child_poll_cleanup(s->child) == SI_CHILD_APPLIED) {
        memset(&s->original, 0, sizeof(s->original));
        memset(&s->current, 0, sizeof(s->current));
        s->original_restored = s->has_bootstrap = 0;
        s->finalization_fence = 0;
        memset(&s->bootstrap, 0, sizeof(s->bootstrap));
        s->phase = SI_CHILD_SESSION_IDLE;
    }
    return s->phase != SI_CHILD_SESSION_FAULT;
}
int si_child_session_validate(void *context, const struct si_callback_source *identity,
                              enum si_callback_kind kind, uint64_t serial) {
    struct si_child_session *s = context;
    if (!on_si(s))
        return 0;
    if (kind == SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED || kind == SI_CALLBACK_CHILD_CHANNEL_LOST) {
        return si_child_transport_validate(s->transport, identity, kind, serial);
    }
    return s->current.phase != SI_REGISTRATION_EMPTY &&
           s->current.phase != SI_REGISTRATION_DISPOSED &&
           si_child_reply_validate(&s->current.reply, identity, kind, serial);
}
