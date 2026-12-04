/* Uninstalled fixture: actor/transport are explicit boundaries for the runtime
 * launch/control routing oracle. Actual actor/native/socket behavior is covered
 * separately. No PID, native registration or real process is created here. */
#include "../src/hook_smartphone_integrator/child_session.h"
#include <string.h>
static struct si_child_session *active;
static unsigned cleaned, starts, stops;
int si_runtime_child_accept(struct si_child_session *s,
                            const struct si_child_selection *selection) {
    if (selection->transport != SI_CHILD_USB || !selection->device || !selection->epoch ||
        !selection->generation || s->phase != SI_CHILD_SESSION_IDLE ||
        !si_callback_gate_advance_mode(s->gate, SI_CALLBACK_OWNER_SI_CHILD, selection->device))
        return 0;
    active = s;
    ++starts;
    s->child->selection = *selection;
    s->child->phase = SI_CHILD_PREPARING;
    s->phase = SI_CHILD_SESSION_ORIGINAL_RETIRING;
    return 1;
}
int si_runtime_child_accept_bootstrap(struct si_child_session *s,
                                      const struct si_child_selection *selection,
                                      const struct cp_session_bootstrap *grant) {
    if (selection->transport != SI_CHILD_WLAN ||
        !((selection->epoch == 2 && selection->generation == 5) ||
          (selection->epoch == 3 && selection->generation == 6)) ||
        grant->owner_pid != 4242 || grant->owner_birth != 77 ||
        s->phase != SI_CHILD_SESSION_IDLE ||
        !si_callback_gate_advance_mode(s->gate, SI_CALLBACK_OWNER_SI_CHILD, selection->device)) {
        return 0;
    }
    active = s;
    ++starts;
    s->bootstrap = *grant;
    s->has_bootstrap = 1;
    s->child->selection = *selection;
    s->child->phase = SI_CHILD_PREPARING;
    s->phase = SI_CHILD_SESSION_ORIGINAL_RETIRING;
    return 1;
}
int si_runtime_child_stop(struct si_child_session *s) {
    if (s->phase != SI_CHILD_SESSION_IDLE) {
        ++stops;
        s->phase = SI_CHILD_SESSION_CLEANUP;
        s->child->phase = SI_CHILD_STOPPING;
    }
    return 1;
}
int si_runtime_child_poll(struct si_child_session *s) {
    if (cleaned && s->phase == SI_CHILD_SESSION_CLEANUP) {
        if (!si_callback_gate_advance_mode(s->gate, SI_CALLBACK_OWNER_NATIVE, UINT32_MAX))
            return 0;
        s->child->phase = SI_CHILD_IDLE;
        s->phase = SI_CHILD_SESSION_IDLE;
    }
    return 1;
}
void si_runtime_child_fixture(unsigned complete, uint32_t *out) {
    cleaned = complete;
    out[0] = starts;
    out[1] = stops;
    out[2] = active ? active->gate->mode : SI_CALLBACK_OWNER_NATIVE;
    out[3] = active ? active->child->phase : SI_CHILD_IDLE;
}

/* Runtime retention/ack/loss routing boundaries; real listener has Unix tests. */
#include "../src/hook_smartphone_integrator/bt_bootstrap.h"
static unsigned bt_mode, bt_delivered, bt_acks;
void si_runtime_bt_fixture(unsigned mode) {
    bt_mode = mode;
    bt_delivered = 0;
}
int si_runtime_bt_take(struct si_bt_bootstrap *s, struct si_bt_event *out) {
    (void)s;
    if (bt_delivered ||
        (bt_mode != 1 && bt_mode != 3 && bt_mode != 4 && bt_mode != 6 && bt_mode != 7)) {
        return 0;
    }
    bt_delivered = 1;
    memset(out, 0, sizeof(*out));
    out->kind = bt_mode == 3 ? SI_BT_LOST : SI_BT_OFFER;
    out->source.epoch = bt_mode == 7 ? 4 : bt_mode == 6 ? 3 : bt_mode == 4 ? 2 : 1;
    out->source.generation = bt_mode == 7 ? 7 : bt_mode == 6 ? 6 : bt_mode == 4 ? 5 : 4;
    out->source.process.peer.pid = 4242;
    out->source.process.peer.gid = 17;
    out->source.process.birth = 77;
    memset(out->bootstrap.token, 'a', sizeof(out->bootstrap.token));
    out->bootstrap.ip[0] = 192;
    out->bootstrap.device[0] = 2;
    out->bootstrap.address[0] = 4;
    out->bootstrap.serial[0] = 'S';
    out->bootstrap.serial_size = 1;
    return 1;
}
int si_runtime_bt_current(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    (void)s;
    return ((bt_mode == 1 && source->epoch == 1 && source->generation == 4) ||
            (bt_mode == 4 && source->epoch == 2 && source->generation == 5) ||
            (bt_mode == 6 && source->epoch == 3 && source->generation == 6) ||
            (bt_mode == 7 && source->epoch == 4 && source->generation == 7)) &&
           source->process.peer.pid == 4242;
}
int si_runtime_bt_accept(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    if (!si_runtime_bt_current(s, source))
        return 0;
    ++bt_acks;
    return 1;
}
int si_runtime_bt_accepted(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    return si_runtime_bt_current(s, source) && bt_acks;
}
unsigned si_runtime_bt_acks(void) {
    return bt_acks;
}

/* Reverse runtime routing boundaries. Actual session/listener socket queues
 * are exercised separately; no real process or readiness file is fabricated. */
static unsigned listener_mode, listener_reports, listener_last_ready;
static struct cp_bt_listener listener_last;
void si_runtime_listener_fixture(unsigned mode) {
    listener_mode = mode;
    if ((mode == 2 || mode == 3) && active) {
        active->phase = SI_CHILD_SESSION_ACTIVE;
        active->child->phase = mode == 3 ? SI_CHILD_RUNNING : SI_CHILD_INITIALIZED;
    }
}
int si_runtime_transport_listener(struct si_child_channel *channel,
                                  const struct si_callback_source *source,
                                  struct cp_bt_listener *out, unsigned *ready) {
    (void)channel;
    (void)source;
    if (!listener_mode || !active || active->child->selection.transport != SI_CHILD_WLAN)
        return 0;
    memset(out, 0, sizeof(*out));
    out->pid = 4343;
    out->launch = 40 + starts;
    out->port = 7000;
    out->public_key[0] = 1;
    *ready = 1;
    return 1;
}
int si_runtime_bt_listener(struct si_bt_bootstrap *s, const struct si_bt_source *source,
                           const struct cp_bt_listener *listener, unsigned ready) {
    if (!si_runtime_bt_current(s, source) || !cp_bt_listener_valid(listener, ready))
        return 0;
    ++listener_reports;
    listener_last = *listener;
    listener_last_ready = ready;
    return 1;
}
void si_runtime_listener_report(uint32_t *out) {
    out[0] = listener_reports;
    out[1] = listener_last_ready;
    out[2] = (uint32_t)listener_last.launch;
    out[3] = listener_last.port;
}
