#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/shared_services.h"
#include "../src/carplay_manager/carplay_manager.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Native provider boundary mocks; real bridge, mutex/condition and allocation. */
struct dsicarplay_provider {
    struct dsicarplay_extension extension;
    unsigned withdrawn, shutdown, thread_started, attached;
    pthread_t thread;
};
static struct cm_manager *manager;
static unsigned attaches, withdrawals, detaches, starts, shutdowns;
static int fail_start, fail_attach, fail_detach, fail_provider, delayed_attach, fail_before_attach;
int cm_native_attach(struct cm_manager *m, void *agent) {
    assert(m == manager && agent);
    ++attaches;
    m->native = agent;
    pthread_mutex_lock(&m->mutex);
    m->started = !fail_attach;
    pthread_cond_signal(&m->condition);
    pthread_mutex_unlock(&m->mutex);
    return !fail_attach;
}
void cm_native_withdraw(struct cm_manager *m) {
    assert(m == manager && m->native);
    ++withdrawals;
}
int cm_native_detach(struct cm_manager *m) {
    assert(m == manager && withdrawals && shutdowns);
    ++detaches;
    if (fail_detach)
        return 0;
    m->native = NULL;
    m->stop = 1;
    return 1;
}
static void *delayed(void *context) {
    struct dsicarplay_provider *d = context;
    struct timespec delay = {0, 10000000L};
    nanosleep(&delay, NULL);
    if (fail_before_attach) {
        d->extension.start_failed(d->extension.context);
    } else {
        d->attached = 1;
        (void)d->extension.attach(d->extension.context, d);
    }
    return NULL;
}
struct dsicarplay_provider *
dsicarplay_start_extended(const char *framework, int active,
                          const struct dsicarplay_extension *extension) {
    assert(!strcmp(framework, DSICARPLAY_STOCK_FRAMEWORK) && active && extension);
    ++starts;
    if (fail_start)
        return NULL;
    struct dsicarplay_provider *d = calloc(1, sizeof(*d));
    assert(d);
    d->extension = *extension;
    if (delayed_attach) {
        assert(!pthread_create(&d->thread, NULL, delayed, d));
        d->thread_started = 1;
    } else if (fail_before_attach) {
        d->extension.start_failed(d->extension.context);
    } else {
        d->attached = 1;
        (void)d->extension.attach(d->extension.context, d);
    }
    return d;
}
int dsicarplay_close(struct dsicarplay_provider *d) {
    if (d->thread_started) {
        assert(!pthread_join(d->thread, NULL));
        d->thread_started = 0;
    }
    if (d->attached && !d->withdrawn) {
        d->extension.withdraw(d->extension.context);
        d->withdrawn = 1;
    }
    if (!d->shutdown) {
        ++shutdowns;
        d->shutdown = 1;
    }
    if (d->attached && !d->extension.detached(d->extension.context)) {
        return 0;
    }
    free(d);
    return 1;
}
int dsicarplay_failed(struct dsicarplay_provider *d) {
    assert(d);
    return fail_provider;
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "shared-services-test"));
    for (unsigned scenario = 0; scenario < 10; ++scenario) {
        struct cm_manager m = {0};
        struct cm_shared_services *services = NULL;
        assert(!pthread_mutex_init(&m.mutex, NULL) && !pthread_cond_init(&m.condition, NULL));
        manager = &m;
        attaches = withdrawals = detaches = starts = shutdowns = 0;
        fail_start = scenario == 1;
        fail_attach = scenario == 2 || scenario == 5;
        fail_detach = scenario == 3 || scenario == 5;
        fail_provider = scenario == 4;
        delayed_attach = scenario == 7 || scenario == 9;
        fail_before_attach = scenario == 8 || scenario == 9;
        if (scenario == 6) {
            m.native = &m;
            assert(!cm_shared_services_start(&m, 1, &services));
            assert(!starts && !services && m.native == &m && !m.stop);
            m.native = NULL;
            assert(!pthread_cond_destroy(&m.condition) && !pthread_mutex_destroy(&m.mutex));
            continue;
        }
        struct timespec before, after;
        assert(!clock_gettime(CLOCK_MONOTONIC, &before));
        assert(cm_shared_services_start(&m, 1, &services) ==
               (!fail_start && !fail_attach && !fail_provider && !fail_before_attach));
        assert(!clock_gettime(CLOCK_MONOTONIC, &after));
        if (fail_before_attach) {
            assert(after.tv_sec - before.tv_sec < 2);
            assert(m.start_failed && !services && !m.native && !attaches && !withdrawals &&
                   !detaches);
        }
        assert(starts == 1);
        if (fail_before_attach) {
            assert(shutdowns == 1);
        } else if (fail_start) {
            assert(!services && !attaches && !m.native);
        } else if (fail_attach && fail_detach) {
            assert(services && m.native && withdrawals == 1 && shutdowns == 1 && detaches == 1);
            fail_detach = 0; /* Test-only provider cleanup after checking retention. */
            assert(cm_shared_services_stop(&services) && !services && !m.native);
        } else if (fail_attach || fail_provider) {
            assert(!services && attaches == 1 && withdrawals == 1 && shutdowns == 1 &&
                   detaches == 1);
        } else {
            assert(services && cm_shared_services_provider(services));
            struct cm_shared_services *original = services;
            assert(!cm_shared_services_start(&m, 1, &services) && starts == 1 &&
                   services == original);
            assert(cm_shared_services_stop(&services) == !fail_detach);
            if (fail_detach) {
                assert(services == original && m.native);
                /* Test-only close-result change: verify bridge kept its context.
                 * Real coordinator retention is terminal, tested separately. */
                fail_detach = 0;
                assert(cm_shared_services_stop(&services));
            }
            assert(!services && !m.native && withdrawals == 1 && shutdowns == 1);
            assert(cm_shared_services_stop(&services));
        }
        assert(!pthread_cond_destroy(&m.condition) && !pthread_mutex_destroy(&m.mutex));
    }
    cp_log_stop();
    return 0;
}
