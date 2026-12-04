#include "child_reply.h"
#include "native_owner.h"
#include "../common/async_log.h"
#include <stddef.h>
#include <limits.h>
#include <string.h>

enum { SI_REPLY_CONTROLLER_UNKNOWN = 0, SI_REPLY_CONTROLLER_PROXY_STARTED = 2 };
static const uint32_t controller_states[CP_SMARTPHONE_SERVICE_STATE_COUNT] = {
    SI_REPLY_CONTROLLER_UNKNOWN,     SI_OWNER_CORE_INITIALIZED,     SI_OWNER_CORE_ERROR_SETUP,
    SI_OWNER_REPORT_SERVICE_STARTED, SI_OWNER_REPORT_DEINITIALIZED, SI_OWNER_REPORT_SERVICE_STOPPED,
    SI_OWNER_CORE_ERROR_RUNTIME};
/* Error/deinitialized values belong to the pinned SI controller namespace. */
static struct si_child_reply *from_reply(void *self) {
    return (struct si_child_reply *)((unsigned char *)self -
                                     offsetof(struct si_child_reply, reply));
}
static struct si_child_reply *from_lifecycle(void *self) {
    return (struct si_child_reply *)((unsigned char *)self -
                                     offsetof(struct si_child_reply, lifecycle));
}
static void emit(struct si_child_reply *source, enum si_callback_kind kind, uint32_t first,
                 uint32_t second) {
    pthread_mutex_lock(&source->mutex);
    if (source->retired) {
        if (kind == SI_CALLBACK_APP_STATE || kind == SI_CALLBACK_CHILD_PROXY_LOST) {
            cp_log_printf("[si-child] COMM queue skipped launch=%llu revision=%llu "
                          "registration=%llu kind=%u reason=retired\n",
                          (unsigned long long)source->identity.launch,
                          (unsigned long long)source->identity.revision,
                          (unsigned long long)source->registration, (unsigned)kind);
        }
        pthread_mutex_unlock(&source->mutex);
        return;
    }
    source->submitting++;
    struct si_callback_source identity = source->identity;
    uint64_t registration = source->registration;
    pthread_mutex_unlock(&source->mutex);
    int result = si_callback_gate_submit_registered(source->gate, &identity, kind, first, second,
                                                    registration);
    if (kind == SI_CALLBACK_APP_STATE || kind == SI_CALLBACK_CHILD_PROXY_LOST) {
        cp_log_printf("[si-child] COMM queue launch=%llu revision=%llu registration=%llu "
                      "kind=%u value=%u result=%d\n",
                      (unsigned long long)identity.launch, (unsigned long long)identity.revision,
                      (unsigned long long)registration, (unsigned)kind, first, result);
    }
    pthread_mutex_lock(&source->mutex);
    source->submitting--;
    if (result == SI_CALLBACK_FAILED) {
        source->fault = 1;
        cp_log_puts("[si-child] reply queue/wake failed; retaining source fault\n");
    }
    pthread_mutex_unlock(&source->mutex);
}
static void reply_state(void *self, uint32_t state) {
    struct si_child_reply *source = from_reply(self);
    if (state >= CP_SMARTPHONE_SERVICE_STATE_COUNT) {
        pthread_mutex_lock(&source->mutex);
        source->fault = 1;
        pthread_mutex_unlock(&source->mutex);
        return;
    }
    emit(source, SI_CALLBACK_APP_STATE, controller_states[state], 0);
}
static void reply_metadata(void *self, const void *shared) {
    struct si_child_reply *source = from_reply(self);
    (void)shared;
    /* No borrowed native SharedPtr enters the scalar lifecycle queue. Metadata
     * needs its separately owned payload route before it can affect HMI. */
    pthread_mutex_lock(&source->mutex);
    if (!source->retired && source->metadata_seen != UINT_MAX)
        source->metadata_seen++;
    pthread_mutex_unlock(&source->mutex);
}
static void reply_watchdog(void *self, int16_t cookie, uint32_t state) {
    emit(from_reply(self), SI_CALLBACK_WATCHDOG, (uint32_t)(int32_t)cookie, state);
}
static void reply_flush(void *self, int success) {
    emit(from_reply(self), SI_CALLBACK_LOGS_WRITTEN, !!success, 0);
}
static void reply_teardown(void *self) {
    emit(from_reply(self), SI_CALLBACK_CHILD_TEARDOWN, 0, 0);
}
static void reply_restart(void *self) {
    emit(from_reply(self), SI_CALLBACK_CHILD_RESTART, 0, 0);
}
static void lifecycle_destruct(void *self) {
    /* Borrowed listener: owner/native closure proof controls disposal. */
    si_child_reply_retire(from_lifecycle(self));
}
static void reply_noop(void *self) {
    (void)self;
}
static void reply_destruct(void *self) {
    si_child_reply_retire(from_reply(self));
}
static void lifecycle_event(struct si_child_reply *source, void *lifecycle, unsigned alive) {
    unsigned accepted;
    pthread_mutex_lock(&source->mutex);
    unsigned retired = source->retired;
    unsigned bound = source->native_lifecycle != 0;
    unsigned native_matches =
        !source->native_lifecycle || source->native_lifecycle == (uintptr_t)lifecycle;
    unsigned observed_matches =
        !source->observed_lifecycle || source->observed_lifecycle == (uintptr_t)lifecycle;
    struct si_callback_source identity = source->identity;
    uint64_t registration = source->registration;
    accepted = !retired && lifecycle && native_matches && observed_matches;
    if (accepted) {
        source->observed_lifecycle = (uintptr_t)lifecycle;
        source->alive = alive;
    }
    pthread_mutex_unlock(&source->mutex);
    cp_log_printf("[si-child] COMM lifecycle event=%s launch=%llu revision=%llu registration=%llu "
                  "accepted=%u retired=%u present=%u bound=%u native_match=%u observed_match=%u\n",
                  alive ? "alive" : "lost", (unsigned long long)identity.launch,
                  (unsigned long long)identity.revision, (unsigned long long)registration, accepted,
                  retired, lifecycle != NULL, bound, native_matches, observed_matches);
    if (accepted) {
        emit(source, alive ? SI_CALLBACK_APP_STATE : SI_CALLBACK_CHILD_PROXY_LOST,
             alive ? SI_REPLY_CONTROLLER_PROXY_STARTED : 0, 0);
    }
}
static void lifecycle_alive(void *self, void *lifecycle, const void *event) {
    (void)event;
    lifecycle_event(from_lifecycle(self), lifecycle, 1);
}
static void lifecycle_lost(void *self, void *lifecycle, const void *event) {
    (void)event;
    lifecycle_event(from_lifecycle(self), lifecycle, 0);
}
static const struct si_child_reply_vtable reply_vtable = {
    reply_state,   reply_metadata, reply_watchdog, reply_flush,    reply_teardown,
    reply_restart, reply_noop,     reply_noop,     reply_destruct, reply_destruct};
static const struct si_child_lifecycle_vtable lifecycle_vtable = {
    lifecycle_destruct, lifecycle_destruct, lifecycle_alive, lifecycle_lost};
int si_child_reply_init(struct si_child_reply *source, struct si_callback_gate *gate,
                        const struct si_callback_source *identity, uint64_t registration) {
    if (!source || !gate || !identity || !registration ||
        !pthread_equal(gate->event_thread, pthread_self()) ||
        gate->mode != SI_CALLBACK_OWNER_SI_CHILD ||
        !si_callback_gate_matches_source(gate, identity))
        return 0;
    memset(source, 0, sizeof(*source));
    if (pthread_mutex_init(&source->mutex, NULL))
        return 0;
    source->reply.vtable = &reply_vtable;
    source->lifecycle.vtable = &lifecycle_vtable;
    source->gate = gate;
    source->identity = *identity;
    source->registration = registration;
    return 1;
}
int si_child_reply_bind(struct si_child_reply *source, uintptr_t lifecycle) {
    int ok;
    if (!source || !lifecycle || !pthread_equal(source->gate->event_thread, pthread_self()))
        return 0;
    pthread_mutex_lock(&source->mutex);
    ok = !source->retired && !source->native_lifecycle &&
         (!source->observed_lifecycle || source->observed_lifecycle == lifecycle);
    if (ok)
        source->native_lifecycle = lifecycle;
    pthread_mutex_unlock(&source->mutex);
    return ok;
}
int si_child_reply_validate(void *opaque, const struct si_callback_source *identity,
                            enum si_callback_kind kind, uint64_t registration) {
    struct si_child_reply *source = opaque;
    int valid;
    if (!source || !identity || !pthread_equal(source->gate->event_thread, pthread_self()))
        return 0;
    pthread_mutex_lock(&source->mutex);
    valid = !source->retired && source->native_lifecycle && registration == source->registration &&
            identity->launch == source->identity.launch &&
            identity->revision == source->identity.revision &&
            identity->app == source->identity.app &&
            (kind != SI_CALLBACK_APP_STATE || source->alive);
    if (kind == SI_CALLBACK_APP_STATE || kind == SI_CALLBACK_CHILD_PROXY_LOST) {
        cp_log_printf("[si-child] COMM validate launch=%llu revision=%llu registration=%llu "
                      "kind=%u accepted=%u retired=%u bound=%u alive=%u registration_match=%u "
                      "identity_match=%u\n",
                      (unsigned long long)identity->launch, (unsigned long long)identity->revision,
                      (unsigned long long)registration, (unsigned)kind, !!valid, source->retired,
                      source->native_lifecycle != 0, source->alive,
                      registration == source->registration,
                      identity->launch == source->identity.launch &&
                          identity->revision == source->identity.revision &&
                          identity->app == source->identity.app);
    }
    pthread_mutex_unlock(&source->mutex);
    return valid;
}
void si_child_reply_retire(struct si_child_reply *source) {
    if (!source)
        return;
    pthread_mutex_lock(&source->mutex);
    source->retired = 1;
    source->alive = 0;
    pthread_mutex_unlock(&source->mutex);
}
int si_child_reply_drained(struct si_child_reply *source) {
    int drained;
    if (!source || !pthread_equal(source->gate->event_thread, pthread_self()))
        return 0;
    pthread_mutex_lock(&source->mutex);
    drained = source->retired && !source->submitting && !source->fault;
    pthread_mutex_unlock(&source->mutex);
    return drained;
}
