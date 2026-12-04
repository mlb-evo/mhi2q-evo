#define _POSIX_C_SOURCE 200809L
#include "child_timer.h"
#include "../common/async_log.h"
#include <string.h>
#include <time.h>

static uint64_t monotonic_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        return 0;
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / SI_CHILD_TIMER_NS_PER_MS;
}
static int on_si(struct si_child_timer *timer) {
    return timer && pthread_equal(timer->owner, pthread_self());
}
static void *produce(void *opaque) {
    struct si_child_timer *timer = opaque;
    const struct timespec pause = {0, SI_CHILD_TIMER_POLL_MS * SI_CHILD_TIMER_NS_PER_MS};
    pthread_mutex_lock(&timer->mutex);
    while (!timer->stopped) {
        if (!timer->active) {
            pthread_cond_wait(&timer->condition, &timer->mutex);
            continue;
        }
        uint64_t now = monotonic_ms();
        if (!now) {
            timer->fault = 1;
            timer->active = 0;
            timer->registration = 0;
            cp_log_puts("[si-child] timer monotonic clock unavailable\n");
            continue;
        }
        if (now < timer->deadline_ms) {
            pthread_mutex_unlock(&timer->mutex);
            nanosleep(&pause, NULL);
            pthread_mutex_lock(&timer->mutex);
            continue;
        }
        struct si_callback_source identity = timer->identity;
        uint64_t registration = timer->registration;
        uint32_t type = timer->type;
        timer->active = 0;
        timer->submitting = 1;
        pthread_mutex_unlock(&timer->mutex);
        int result = si_callback_gate_submit_registered(timer->gate, &identity, SI_CALLBACK_TIMER,
                                                        identity.app, type, registration);
        pthread_mutex_lock(&timer->mutex);
        timer->submitting = 0;
        if (result == SI_CALLBACK_FAILED) {
            timer->fault = 1;
            cp_log_puts("[si-child] timer queue/wake failed; retaining source fault\n");
        }
    }
    pthread_mutex_unlock(&timer->mutex);
    return NULL;
}
int si_child_timer_init(struct si_child_timer *timer, struct si_callback_gate *gate) {
    if (!timer || !gate || !pthread_equal(gate->event_thread, pthread_self()))
        return 0;
    memset(timer, 0, sizeof(*timer));
    timer->gate = gate;
    timer->owner = pthread_self();
    if (pthread_mutex_init(&timer->mutex, NULL))
        return 0;
    if (pthread_cond_init(&timer->condition, NULL)) {
        pthread_mutex_destroy(&timer->mutex);
        return 0;
    }
    if (pthread_create(&timer->worker, NULL, produce, timer)) {
        pthread_cond_destroy(&timer->condition);
        pthread_mutex_destroy(&timer->mutex);
        return 0;
    }
    return 1;
}
int si_child_timer_arm(struct si_child_timer *timer, const struct si_callback_source *identity,
                       uint32_t type, uint32_t timeout_ms) {
    uint64_t now;
    if (!on_si(timer) || timer->gate->mode != SI_CALLBACK_OWNER_SI_CHILD || !identity || !type ||
        !si_callback_gate_matches_source(timer->gate, identity) || !(now = monotonic_ms()))
        return 0;
    pthread_mutex_lock(&timer->mutex);
    if (timer->stopped || timer->fault || timer->counter == UINT64_MAX ||
        now > UINT64_MAX - timeout_ms) {
        pthread_mutex_unlock(&timer->mutex);
        return 0;
    }
    timer->identity = *identity;
    timer->registration = ++timer->counter;
    timer->deadline_ms = now + timeout_ms;
    timer->type = type;
    timer->active = 1;
    pthread_cond_signal(&timer->condition);
    pthread_mutex_unlock(&timer->mutex);
    return 1;
}
int si_child_timer_cancel(struct si_child_timer *timer) {
    if (!on_si(timer))
        return 0;
    pthread_mutex_lock(&timer->mutex);
    timer->active = 0;
    timer->registration = 0;
    pthread_cond_signal(&timer->condition);
    pthread_mutex_unlock(&timer->mutex);
    return 1;
}
int si_child_timer_validate(void *opaque, const struct si_callback_source *identity,
                            enum si_callback_kind kind, uint64_t registration) {
    struct si_child_timer *timer = opaque;
    int matches;
    if (!on_si(timer) || !identity || kind != SI_CALLBACK_TIMER || !registration)
        return 0;
    pthread_mutex_lock(&timer->mutex);
    matches = !timer->stopped && !timer->active && registration == timer->registration &&
              identity->launch == timer->identity.launch &&
              identity->revision == timer->identity.revision &&
              identity->app == timer->identity.app;
    if (matches)
        timer->registration = 0;
    pthread_mutex_unlock(&timer->mutex);
    return matches;
}
int si_child_timer_retire_source(struct si_child_timer *timer,
                                 const struct si_callback_source *identity) {
    int matches;
    if (!timer || !identity || !identity->launch)
        return 0;
    pthread_mutex_lock(&timer->mutex);
    matches = identity->launch == timer->identity.launch &&
              identity->revision == timer->identity.revision &&
              identity->app == timer->identity.app;
    if (matches) {
        timer->active = 0;
        timer->registration = 0;
        pthread_cond_signal(&timer->condition);
    }
    pthread_mutex_unlock(&timer->mutex);
    return matches;
}
int si_child_timer_drained(struct si_child_timer *timer) {
    int result;
    if (!on_si(timer))
        return 0;
    pthread_mutex_lock(&timer->mutex);
    result = !timer->active && !timer->submitting && !timer->registration;
    pthread_mutex_unlock(&timer->mutex);
    return result;
}
int si_child_timer_stop(struct si_child_timer *timer) {
    if (!on_si(timer))
        return 0;
    return si_child_timer_shutdown(timer);
}
int si_child_timer_shutdown(struct si_child_timer *timer) {
    if (!timer)
        return 0;
    pthread_mutex_lock(&timer->mutex);
    while (timer->joining)
        pthread_cond_wait(&timer->condition, &timer->mutex);
    if (timer->joined) {
        pthread_mutex_unlock(&timer->mutex);
        return 1;
    }
    timer->joining = 1;
    timer->stopped = 1;
    timer->active = 0;
    timer->registration = 0;
    pthread_cond_signal(&timer->condition);
    pthread_mutex_unlock(&timer->mutex);
    int result = !pthread_join(timer->worker, NULL);
    pthread_mutex_lock(&timer->mutex);
    timer->joined = result;
    timer->joining = 0;
    pthread_cond_broadcast(&timer->condition);
    pthread_mutex_unlock(&timer->mutex);
    return result;
}
