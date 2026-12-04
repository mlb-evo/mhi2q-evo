#define _POSIX_C_SOURCE 200809L
#include "shared_services.h"
#include "carplay_manager.h"
#include "dsicarplay/dsicarplay_provider.h"
#include "../common/async_log.h"
#include <errno.h>
#include <stdlib.h>
#include <time.h>

struct cm_shared_services {
    struct cm_manager *manager;
    struct dsicarplay_provider *provider;
};
static void start_failed(void *context) {
    struct cm_shared_services *s = context;
    pthread_mutex_lock(&s->manager->mutex);
    s->manager->start_failed = 1;
    pthread_cond_signal(&s->manager->condition);
    pthread_mutex_unlock(&s->manager->mutex);
    cp_log_puts("carplay_manager=shared_services_start_failed source=native_provider");
}
static int attach(void *context, void *agent) {
    struct cm_shared_services *s = context;
    if (cm_native_attach(s->manager, agent))
        return 1;
    pthread_mutex_lock(&s->manager->mutex);
    s->manager->start_failed = 1;
    pthread_cond_signal(&s->manager->condition);
    pthread_mutex_unlock(&s->manager->mutex);
    return 0;
}
static void withdraw(void *context) {
    struct cm_shared_services *s = context;
    cm_native_withdraw(s->manager);
}
static int detached(void *context) {
    struct cm_shared_services *s = context;
    return cm_native_detach(s->manager);
}
struct dsicarplay_provider *cm_shared_services_provider(const struct cm_shared_services *s) {
    return s ? s->provider : NULL;
}
int cm_shared_services_stop(struct cm_shared_services **slot) {
    if (!slot)
        return 0;
    struct cm_shared_services *s = *slot;
    if (!s)
        return 1;
    if (!dsicarplay_close(s->provider)) {
        cp_log_puts("carplay_manager=shared_services_retained");
        return 0;
    }
    free(s);
    *slot = NULL;
    return 1;
}
int cm_shared_services_start(struct cm_manager *m, int active, struct cm_shared_services **out) {
    if (!m || !out || *out)
        return 0;
    pthread_mutex_lock(&m->mutex);
    int allowed = !m->native && !m->started && !m->start_failed && !m->stop;
    pthread_mutex_unlock(&m->mutex);
    if (!allowed)
        return 0;
    struct cm_shared_services *s = calloc(1, sizeof(*s));
    if (!s)
        return 0;
    s->manager = m;
    const struct dsicarplay_extension extension = {attach, withdraw, detached, s, start_failed};
    s->provider = dsicarplay_start_extended(DSICARPLAY_STOCK_FRAMEWORK, active, &extension);
    if (!s->provider) {
        free(s);
        return 0;
    }
    *out = s;
    struct timespec until;
    int ready = 0;
    if (!clock_gettime(CLOCK_REALTIME, &until)) {
        until.tv_sec += CM_SHARED_SERVICES_START_TIMEOUT_SECONDS;
        pthread_mutex_lock(&m->mutex);
        while (!m->started && !m->start_failed && !m->stop) {
            int error = pthread_cond_timedwait(&m->condition, &m->mutex, &until);
            if (error) {
                cp_log_printf("carplay_manager=shared_services_wait_failed error=%d\n", error);
                break;
            }
        }
        ready = m->started && !m->start_failed && !m->stop;
        pthread_mutex_unlock(&m->mutex);
    } else
        cp_log_printf("carplay_manager=shared_services_clock_failed errno=%d\n", errno);
    ready = ready && !dsicarplay_failed(s->provider);
    if (!ready) {
        (void)cm_shared_services_stop(out);
        return 0;
    }
    cp_log_puts("carplay_manager=shared_services_ready agent_count=1");
    return 1;
}
