#include "child_lifecycle.h"
#include "native_owner.h"
#include "../common/async_log.h"
#include <string.h>

static int on_si(const struct si_child_lifecycle *child) {
    return child && pthread_equal(child->event_thread, pthread_self()) && !child->transition;
}
int si_child_init(struct si_child_lifecycle *child, struct si_callback_gate *gate,
                  const struct si_child_api *api) {
    if (!child || !gate || !pthread_equal(gate->event_thread, pthread_self()) || !api ||
        !api->admit || !api->prepare || !api->launch || !api->init_setup || !api->stop ||
        !api->process_dead || !api->quiescent || !api->barrier || !api->restore || !api->owned ||
        !si_callback_gate_set_owned(gate, api->owned, api->context))
        return SI_CHILD_FAILED;
    memset(child, 0, sizeof(*child));
    child->event_thread = pthread_self();
    child->gate = gate;
    child->api = *api;
    return SI_CHILD_APPLIED;
}
static int stop_child(struct si_child_lifecycle *child, const char *reason) {
    enum si_child_phase previous = child->phase;
    int result = 1;
    child->phase = SI_CHILD_STOPPING;
    if (!child->stop_sent) {
        child->stop_sent = 1;
        cp_log_printf("[si-child] stop transition reason=%s launch=%llu revision=%llu "
                      "phase=%u transport=%u device=%u epoch=%llu generation=%llu\n",
                      reason, (unsigned long long)child->identity.launch,
                      (unsigned long long)child->identity.revision, (unsigned)previous,
                      (unsigned)child->selection.transport, child->selection.device,
                      (unsigned long long)child->selection.epoch,
                      (unsigned long long)child->selection.generation);
        result = child->api.stop(child->api.context);
    }
    /* Failed stop remains owned/quarantined; retry/replacement is not allowed
     * merely because the backend could not request termination. */
    return result ? SI_CHILD_APPLIED : SI_CHILD_FAILED;
}
int si_child_reserve(struct si_child_lifecycle *child, const struct si_child_selection *selection) {
    if (!on_si(child) || !selection || child->phase != SI_CHILD_IDLE ||
        (selection->transport != SI_CHILD_USB && selection->transport != SI_CHILD_WLAN) ||
        !selection->epoch || !selection->generation || !selection->device ||
        selection->device == UINT32_MAX || child->gate->mode != SI_CALLBACK_OWNER_NATIVE)
        return SI_CHILD_FAILED;
    child->transition = 1;
    child->saved_scope = child->gate->wireless_id;
    if (!child->api.admit(child->api.context, selection) ||
        !si_callback_gate_advance_mode(child->gate, SI_CALLBACK_OWNER_SI_CHILD,
                                       selection->device)) {
        child->transition = 0;
        return SI_CHILD_FAILED;
    }
    child->phase = SI_CHILD_PREPARING;
    child->selection = *selection;
    child->stop_sent = child->prepared = 0;
    memset(&child->identity, 0, sizeof(child->identity));
    child->transition = 0;
    return SI_CHILD_APPLIED;
}
int si_child_prepare_reserved(struct si_child_lifecycle *child) {
    if (!on_si(child) || child->phase != SI_CHILD_PREPARING ||
        child->gate->mode != SI_CALLBACK_OWNER_SI_CHILD || child->gate->source)
        return SI_CHILD_FAILED;
    if (child->prepared)
        return SI_CHILD_APPLIED;
    child->transition = 1;
    if (!child->api.prepare(child->api.context, &child->selection)) {
        stop_child(child, "prepare_failed");
        child->transition = 0;
        return SI_CHILD_FAILED;
    }
    child->prepared = 1;
    child->transition = 0;
    return SI_CHILD_APPLIED;
}
int si_child_launch_reserved(struct si_child_lifecycle *child) {
    int launched;
    if (si_child_prepare_reserved(child) != SI_CHILD_APPLIED)
        return SI_CHILD_FAILED;
    child->transition = 1;
    child->phase = SI_CHILD_STARTING;
    launched = child->api.launch(child->api.context, &child->identity);
    if (!launched || child->identity.app != SI_OWNER_APP_CARPLAY ||
        !si_callback_gate_matches_source(child->gate, &child->identity) ||
        child->identity.launch <= child->last_launch) {
        stop_child(child, "launch_failed");
        child->transition = 0;
        return SI_CHILD_FAILED;
    }
    child->last_launch = child->identity.launch;
    child->transition = 0;
    return SI_CHILD_APPLIED;
}
int si_child_start(struct si_child_lifecycle *child, const struct si_child_selection *selection) {
    return si_child_reserve(child, selection) == SI_CHILD_APPLIED ? si_child_launch_reserved(child)
                                                                  : SI_CHILD_FAILED;
}
int si_child_stop(struct si_child_lifecycle *child) {
    int result;
    if (!on_si(child))
        return SI_CHILD_FAILED;
    if (child->phase == SI_CHILD_IDLE || child->phase == SI_CHILD_CLEANUP)
        return SI_CHILD_IGNORED;
    child->transition = 1;
    result = stop_child(child, "explicit_request");
    child->transition = 0;
    return result;
}
int si_child_notify(struct si_child_lifecycle *child, const struct si_callback_source *identity,
                    enum si_child_event event) {
    int result = SI_CHILD_IGNORED;
    if (!on_si(child) || !identity || event < SI_CHILD_PROXY_READY || event > SI_CHILD_PROCESS_EXIT)
        return SI_CHILD_FAILED;
    if (child->phase == SI_CHILD_IDLE || child->phase == SI_CHILD_CLEANUP || !identity->launch ||
        identity->launch != child->identity.launch ||
        identity->revision != child->identity.revision || identity->app != child->identity.app)
        return SI_CHILD_IGNORED;
    child->transition = 1;
    if (event == SI_CHILD_PROCESS_EXIT) {
        child->phase = SI_CHILD_CLEANUP;
        child->api.process_dead(child->api.context);
        result = SI_CHILD_APPLIED;
    } else if (event == SI_CHILD_FAILURE) {
        result = stop_child(child, "failure_event");
    } else if (event == SI_CHILD_PROXY_READY && child->phase == SI_CHILD_STARTING) {
        child->phase = SI_CHILD_INITIALIZING;
        result = child->api.init_setup(child->api.context, &child->identity) ? SI_CHILD_APPLIED
                                                                             : SI_CHILD_FAILED;
        if (result == SI_CHILD_FAILED)
            stop_child(child, "init_setup_failed");
    } else if (event == SI_CHILD_SETUP_COMPLETE && child->phase == SI_CHILD_INITIALIZING) {
        child->phase = SI_CHILD_INITIALIZED;
        result = SI_CHILD_APPLIED;
    } else if (event == SI_CHILD_MEDIA_STARTED && child->phase == SI_CHILD_INITIALIZED) {
        child->phase = SI_CHILD_RUNNING;
        result = SI_CHILD_APPLIED;
    }
    child->transition = 0;
    return result;
}
int si_child_poll_cleanup(struct si_child_lifecycle *child) {
    int result = SI_CHILD_IGNORED;
    if (!on_si(child))
        return SI_CHILD_FAILED;
    if (child->phase != SI_CHILD_STOPPING && child->phase != SI_CHILD_CLEANUP)
        return SI_CHILD_IGNORED;
    child->transition = 1;
    if (child->api.quiescent(child->api.context) && child->api.barrier(child->api.context) &&
        si_callback_gate_child_drained(child->gate) && child->api.restore(child->api.context)) {
        /* Mode transition also refuses a still-bound callback source. */
        if (si_callback_gate_advance_mode(child->gate, SI_CALLBACK_OWNER_NATIVE,
                                          child->saved_scope)) {
            child->phase = SI_CHILD_IDLE;
            result = SI_CHILD_APPLIED;
        }
    }
    child->transition = 0;
    return result;
}
