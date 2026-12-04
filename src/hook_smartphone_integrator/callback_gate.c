#include "callback_gate.h"
#include <string.h>

static int event_thread(const struct si_callback_gate *gate) {
    return gate && pthread_equal(gate->event_thread, pthread_self());
}
int si_callback_gate_init(struct si_callback_gate *gate, const struct si_callback_api *api) {
    if (!gate || !api || !api->stock || !api->wake)
        return 0;
    memset(gate, 0, sizeof(*gate));
    if (pthread_mutex_init(&gate->mutex, NULL))
        return 0;
    gate->event_thread = pthread_self();
    gate->api = *api;
    gate->revision = 1;
    gate->wireless_id = UINT32_MAX;
    return 1;
}
int si_callback_gate_advance_mode(struct si_callback_gate *gate, enum si_callback_owner_mode mode,
                                  uint32_t wireless_id) {
    if (!event_thread(gate) ||
        (mode != SI_CALLBACK_OWNER_NATIVE && mode != SI_CALLBACK_OWNER_SI_CHILD)) {
        return 0;
    }
    pthread_mutex_lock(&gate->mutex);
    if (gate->revision == UINT64_MAX || (mode == SI_CALLBACK_OWNER_SI_CHILD && !gate->owned) ||
        (mode != gate->mode &&
         (mode == SI_CALLBACK_OWNER_SI_CHILD || gate->mode == SI_CALLBACK_OWNER_SI_CHILD) &&
         gate->source)) {
        pthread_mutex_unlock(&gate->mutex);
        return 0;
    }
    gate->revision++;
    gate->mode = mode;
    gate->wireless_id = wireless_id;
    pthread_mutex_unlock(&gate->mutex);
    return 1;
}
static int child_control(const struct si_callback_gate *gate, enum si_callback_kind kind) {
    return gate->mode == SI_CALLBACK_OWNER_SI_CHILD && gate->control &&
           (kind == SI_CALLBACK_DEVICE_CHANGE || kind == SI_CALLBACK_MMI_CONNECT ||
            kind == SI_CALLBACK_MMI_DISCONNECT || kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT ||
            kind == SI_CALLBACK_FACTORY_REQUEST || kind == SI_CALLBACK_FACTORY_JOB ||
            kind == SI_CALLBACK_FINALIZE_JOB || kind == SI_CALLBACK_UPDATE_JOB ||
            kind == SI_CALLBACK_REMOVE_ROW);
}
int si_callback_gate_set_control(struct si_callback_gate *gate,
                                 void (*control)(void *, enum si_callback_kind, uint32_t, uint32_t),
                                 void *context) {
    if (!event_thread(gate) || !control)
        return 0;
    pthread_mutex_lock(&gate->mutex);
    if (gate->mode != SI_CALLBACK_OWNER_NATIVE || gate->source || gate->count) {
        pthread_mutex_unlock(&gate->mutex);
        return 0;
    }
    gate->control = control;
    gate->control_context = context;
    pthread_mutex_unlock(&gate->mutex);
    return 1;
}
static int consume(const struct si_callback_gate *gate, enum si_callback_kind kind, uint32_t first,
                   uint64_t launch) {
    if (!launch && child_control(gate, kind))
        return 0;
    if (kind == SI_CALLBACK_DEVICE_CHANGE)
        return gate->wireless_id != UINT32_MAX && first == gate->wireless_id;
    if (kind == SI_CALLBACK_MMI_CONNECT || kind == SI_CALLBACK_MMI_DISCONNECT ||
        kind == SI_CALLBACK_MMI_DISCONNECT_CURRENT || kind == SI_CALLBACK_FACTORY_REQUEST ||
        kind == SI_CALLBACK_FACTORY_JOB || kind == SI_CALLBACK_FINALIZE_JOB ||
        kind == SI_CALLBACK_UPDATE_JOB)
        /* SI_CHILD driver must stop/drain before forwarding native takeover. */
        return gate->mode == SI_CALLBACK_OWNER_SI_CHILD;
    return gate->mode == SI_CALLBACK_OWNER_SI_CHILD && !launch;
}
static int submit(struct si_callback_gate *gate, enum si_callback_kind kind, uint32_t first,
                  uint32_t second, uint64_t revision, unsigned deferred,
                  const struct si_callback_source *source, uint64_t registration) {
    struct si_callback_command command;
    unsigned direct;
    if (!gate || kind < SI_CALLBACK_TIMER || kind >= SI_CALLBACK_COUNT)
        return SI_CALLBACK_FAILED;
    direct = event_thread(gate) && !deferred;
    pthread_mutex_lock(&gate->mutex);
    command.launch = 0;
    command.source_revision = 0;
    command.source_app = 0;
    command.registration = registration;
    /* After the first managed launch, the app-ID-only front door cannot prove
     * which child exited. Only producer-tagged commands may reach stock. */
    if (!source && kind == SI_CALLBACK_PROCESS_DEAD && gate->launch_counter &&
        first == gate->source_app) {
        pthread_mutex_unlock(&gate->mutex);
        return SI_CALLBACK_CONSUMED;
    }
    if (source) {
        if (kind != SI_CALLBACK_PROCESS_DEAD && gate->mode != SI_CALLBACK_OWNER_SI_CHILD) {
            pthread_mutex_unlock(&gate->mutex);
            return SI_CALLBACK_CONSUMED;
        }
        if (!source->launch || source->launch != gate->source_launch ||
            source->revision != gate->source_revision || source->app != gate->source_app) {
            pthread_mutex_unlock(&gate->mutex);
            return SI_CALLBACK_CONSUMED;
        }
        command.launch = source->launch;
        command.source_revision = source->revision;
        command.source_app = source->app;
        revision = source->revision;
    }
    if ((!source && revision && revision != gate->revision) ||
        consume(gate, kind, first, command.launch)) {
        pthread_mutex_unlock(&gate->mutex);
        return SI_CALLBACK_CONSUMED;
    }
    command.revision = gate->revision;
    command.kind = kind;
    command.first = first;
    command.second = second;
    if (!direct) {
        if (gate->count == SI_CALLBACK_QUEUE_CAPACITY) {
            pthread_mutex_unlock(&gate->mutex);
            return kind == SI_CALLBACK_MMI_CONNECT ? SI_CALLBACK_BUSY : SI_CALLBACK_FAILED;
        }
        gate->queue[(gate->head + gate->count) % SI_CALLBACK_QUEUE_CAPACITY] = command;
        gate->count++;
    }
    pthread_mutex_unlock(&gate->mutex);
    if (direct) {
        if (!command.launch && child_control(gate, kind))
            gate->control(gate->control_context, kind, first, second);
        else
            gate->api.stock(gate->api.context, kind, first, second);
        return SI_CALLBACK_EXECUTED;
    }
    return gate->api.wake(gate->api.context) ? SI_CALLBACK_QUEUED : SI_CALLBACK_FAILED;
}
int si_callback_gate_submit(struct si_callback_gate *gate, enum si_callback_kind kind,
                            uint32_t first, uint32_t second) {
    return submit(gate, kind, first, second, 0, 0, 0, 0);
}
int si_callback_gate_submit_captured(struct si_callback_gate *gate, enum si_callback_kind kind,
                                     uint32_t first, uint32_t second, uint64_t revision) {
    if (!revision) {
        return SI_CALLBACK_FAILED;
    }
    return submit(gate, kind, first, second, revision, 0, 0, 0);
}
int si_callback_gate_bind_source(struct si_callback_gate *gate, uintptr_t source, uint32_t app) {
    if (!event_thread(gate) || !source)
        return 0;
    pthread_mutex_lock(&gate->mutex);
    if (gate->source || gate->launch_counter == UINT64_MAX) {
        pthread_mutex_unlock(&gate->mutex);
        return 0;
    }
    gate->source = source;
    gate->source_app = app;
    gate->source_launch = ++gate->launch_counter;
    gate->source_revision = gate->revision;
    pthread_mutex_unlock(&gate->mutex);
    return 1;
}
void si_callback_gate_retire_source(struct si_callback_gate *gate, uintptr_t source) {
    if (!gate || !source)
        return;
    pthread_mutex_lock(&gate->mutex);
    if (gate->source == source) {
        gate->source = 0;
        gate->source_launch = 0;
        gate->source_revision = 0;
    }
    pthread_mutex_unlock(&gate->mutex);
}
int si_callback_gate_capture_source(struct si_callback_gate *gate, uintptr_t source,
                                    struct si_callback_source *captured) {
    if (!gate || !source || !captured)
        return 0;
    pthread_mutex_lock(&gate->mutex);
    if (source != gate->source || !gate->source_launch) {
        pthread_mutex_unlock(&gate->mutex);
        return 0;
    }
    captured->launch = gate->source_launch;
    captured->revision = gate->source_revision;
    captured->app = gate->source_app;
    pthread_mutex_unlock(&gate->mutex);
    return 1;
}
int si_callback_gate_submit_source(struct si_callback_gate *gate,
                                   const struct si_callback_source *captured) {
    if (!captured || !captured->launch)
        return SI_CALLBACK_FAILED;
    return submit(gate, SI_CALLBACK_PROCESS_DEAD, captured->app, 0, 0, 1, captured, 0);
}
int si_callback_gate_submit_owned(struct si_callback_gate *gate,
                                  const struct si_callback_source *captured,
                                  enum si_callback_kind kind, uint32_t first, uint32_t second) {
    if (!captured || !captured->launch || (kind == SI_CALLBACK_TIMER && first != captured->app) ||
        (kind != SI_CALLBACK_TIMER && kind != SI_CALLBACK_WATCHDOG &&
         kind != SI_CALLBACK_APP_STATE && kind != SI_CALLBACK_SERVICE_JOB &&
         kind != SI_CALLBACK_LOGS_WRITTEN && kind != SI_CALLBACK_CHILD_PROXY_LOST &&
         kind != SI_CALLBACK_CHILD_TEARDOWN && kind != SI_CALLBACK_CHILD_RESTART))
        return SI_CALLBACK_FAILED;
    return submit(gate, kind, first, second, 0, 1, captured, 0);
}
int si_callback_gate_submit_registered(struct si_callback_gate *gate,
                                       const struct si_callback_source *captured,
                                       enum si_callback_kind kind, uint32_t first, uint32_t second,
                                       uint64_t registration) {
    if (!registration || !captured || !captured->launch ||
        (kind == SI_CALLBACK_TIMER && first != captured->app) ||
        (kind != SI_CALLBACK_TIMER && kind != SI_CALLBACK_WATCHDOG &&
         kind != SI_CALLBACK_APP_STATE && kind != SI_CALLBACK_SERVICE_JOB &&
         kind != SI_CALLBACK_LOGS_WRITTEN && kind != SI_CALLBACK_CHILD_PROXY_LOST &&
         kind != SI_CALLBACK_CHILD_TEARDOWN && kind != SI_CALLBACK_CHILD_RESTART &&
         kind != SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED && kind != SI_CALLBACK_CHILD_CHANNEL_LOST)) {
        return SI_CALLBACK_FAILED;
    }
    return submit(gate, kind, first, second, 0, 1, captured, registration);
}
int si_callback_gate_set_registration_validator(struct si_callback_gate *gate,
                                                int (*validate)(void *,
                                                                const struct si_callback_source *,
                                                                enum si_callback_kind, uint64_t),
                                                void *context) {
    if (!event_thread(gate) || !validate)
        return 0;
    pthread_mutex_lock(&gate->mutex);
    if (gate->mode != SI_CALLBACK_OWNER_NATIVE || gate->source || gate->count) {
        pthread_mutex_unlock(&gate->mutex);
        return 0;
    }
    gate->registration_valid = validate;
    gate->registration_context = context;
    pthread_mutex_unlock(&gate->mutex);
    return 1;
}
int si_callback_gate_set_owned(struct si_callback_gate *gate,
                               void (*owned)(void *, const struct si_callback_source *,
                                             enum si_callback_kind, uint32_t, uint32_t),
                               void *context) {
    if (!event_thread(gate) || !owned)
        return 0;
    pthread_mutex_lock(&gate->mutex);
    if (gate->mode != SI_CALLBACK_OWNER_NATIVE || gate->source) {
        pthread_mutex_unlock(&gate->mutex);
        return 0;
    }
    gate->owned = owned;
    gate->owned_context = context;
    pthread_mutex_unlock(&gate->mutex);
    return 1;
}
int si_callback_gate_matches_source(struct si_callback_gate *gate,
                                    const struct si_callback_source *identity) {
    int matches;
    if (!gate || !identity || !identity->launch)
        return 0;
    pthread_mutex_lock(&gate->mutex);
    matches = identity->launch == gate->source_launch &&
              identity->revision == gate->source_revision && identity->app == gate->source_app;
    pthread_mutex_unlock(&gate->mutex);
    return matches;
}
int si_callback_gate_child_drained(struct si_callback_gate *gate) {
    int drained;
    if (!event_thread(gate))
        return 0;
    pthread_mutex_lock(&gate->mutex);
    drained = gate->mode == SI_CALLBACK_OWNER_SI_CHILD && !gate->source && !gate->count &&
              gate->revision != UINT64_MAX;
    pthread_mutex_unlock(&gate->mutex);
    return drained;
}
int si_callback_gate_drain(struct si_callback_gate *gate) {
    unsigned remaining, execute;
    struct si_callback_command command;
    if (!event_thread(gate))
        return 0;
    /* Bound one drain to its initial population. Reentrant/worker producers
     * cannot hold the SI thread in an unbounded callback loop. */
    pthread_mutex_lock(&gate->mutex);
    remaining = gate->count;
    pthread_mutex_unlock(&gate->mutex);
    while (remaining--) {
        pthread_mutex_lock(&gate->mutex);
        if (!gate->count) {
            pthread_mutex_unlock(&gate->mutex);
            break;
        }
        command = gate->queue[gate->head];
        gate->head = (gate->head + 1) % SI_CALLBACK_QUEUE_CAPACITY;
        gate->count--;
        execute = !consume(gate, command.kind, command.first, command.launch) &&
                  (command.launch || command.revision == gate->revision) &&
                  (!command.launch || command.launch == gate->source_launch) &&
                  (command.kind != SI_CALLBACK_PROCESS_DEAD || command.launch ||
                   !gate->launch_counter || command.first != gate->source_app);
        pthread_mutex_unlock(&gate->mutex);
        if (execute) {
            if (command.launch && gate->mode == SI_CALLBACK_OWNER_SI_CHILD) {
                struct si_callback_source identity = {command.launch, command.source_revision,
                                                      command.source_app};
                if (command.registration &&
                    (!gate->registration_valid ||
                     !gate->registration_valid(gate->registration_context, &identity, command.kind,
                                               command.registration)))
                    continue;
                gate->owned(gate->owned_context, &identity, command.kind, command.first,
                            command.second);
            } else if (!command.launch && child_control(gate, command.kind)) {
                gate->control(gate->control_context, command.kind, command.first, command.second);
            } else {
                gate->api.stock(gate->api.context, command.kind, command.first, command.second);
            }
        }
    }
    return 1;
}
