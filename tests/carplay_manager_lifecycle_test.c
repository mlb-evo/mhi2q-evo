/* Execute the actual supervisor with a spawned synthetic USB worker; native
 * replies are recorded here, not sent to a COMM broker. */
#define main cm_application_main
#include "../src/carplay_manager/carplay_manager.c"
#undef main
#include "carplay_manager_service_fixture.h"
#include <assert.h>
#include <sys/wait.h>
static enum cm_service_state states[8];
static unsigned state_count;
static unsigned network_active, network_stops, network_ticks;
static int network_result;
static int fixture_services_start(struct cm_manager *m) {
    (void)m;
    return 0;
}
static void fixture_services_stop(struct cm_manager *m) {
    (void)m;
}
int cm_usb_worker(const char *p) {
    (void)p;
    return 1;
}
int cm_usb_session_worker(const char *p, const char *i, const char *a) {
    (void)p;
    (void)i;
    (void)a;
    return 1;
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    pthread_mutex_lock(&m->mutex);
    if (epoch != m->epoch) {
        pthread_mutex_unlock(&m->mutex);
        return;
    }
    if (state == CM_TEARDOWN_COMPLETE) {
        assert(!m->child && m->child_status_fd < 0 && !network_active);
    }
    assert(state_count < sizeof(states) / sizeof(states[0]));
    states[state_count++] = state;
    pthread_mutex_unlock(&m->mutex);
}
static void *cancel_ready(void *pointer) {
    struct cm_manager *m = pointer;
    uint64_t end = cm_now_ms() + 3000;
    for (;;) {
        pthread_mutex_lock(&m->mutex);
        int ready = m->session_ready && state_count && states[0] == CM_SETUP_COMPLETED;
        if (ready) {
            ++m->epoch;
            m->cancel = 1;
        }
        pthread_mutex_unlock(&m->mutex);
        if (ready)
            return NULL;
        assert(cm_now_ms() < end);
        struct timespec pause = {0, 10000000L};
        nanosleep(&pause, NULL);
    }
}
static void *cancel(void *pointer) {
    struct cm_manager *m = pointer;
    struct timespec wait = {0, 100000000L};
    nanosleep(&wait, NULL);
    pthread_mutex_lock(&m->mutex);
    ++m->epoch;
    m->cancel = 1;
    pthread_mutex_unlock(&m->mutex);
    return NULL;
}
static void initialize(struct cm_manager *m, const char *path) {
    memset(m, 0, sizeof(*m));
    m->epoch = 1;
    m->setup = 1;
    m->executable = path;
    m->child_status_fd = -1;
    m->bootstrap_timeout = CM_ATTEMPT_TIMEOUT_MS;
    pthread_mutex_init(&m->mutex, NULL);
    pthread_cond_init(&m->condition, NULL);
    state_count = 0;
}
static void verify_reaped(struct cm_manager *m) {
    int status;
    assert(m->child == 0 && m->child_status_fd == -1);
    assert(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD);
    pthread_mutex_destroy(&m->mutex);
    pthread_cond_destroy(&m->condition);
}
static int network_authenticated(void *context, unsigned epoch) {
    struct cm_manager *m = context;
    assert(epoch == m->epoch && m->child > 0 && !network_active);
    network_active = 1;
    return 1;
}
static int network_tick(void *context, unsigned epoch) {
    struct cm_manager *m = context;
    assert(epoch == m->epoch && network_active && m->session_ready && state_count == 1 &&
           states[0] == CM_SETUP_COMPLETED);
    ++network_ticks;
    return network_result;
}
static void network_stop(void *context) {
    struct cm_manager *m = context;
    if (!network_active) {
        return;
    }
    assert(m->child > 0); /* Network ownership is revoked before worker termination. */
    network_active = 0;
    ++network_stops;
}
int main(int argc, char **argv) {
    if (argc == 5) {
#ifdef CM_NATIVE_SPAWN
        assert(getpgrp() == getpid());
        assert(fcntl(STDIN_FILENO, F_GETFD) < 0 && errno == EBADF);
        assert(fcntl(STDOUT_FILENO, F_GETFD) < 0 && errno == EBADF);
        assert(fcntl(STDERR_FILENO, F_GETFD) >= 0);
#endif
        const char *scenario = getenv("CM_TEST_SCENARIO");
        if (!strcmp(scenario, "stall")) {
            signal(SIGTERM, SIG_IGN);
            for (;;)
                pause();
        }
        unsigned char record[4] = {0, 0, 0, 1};
        if (!strcmp(scenario, "invalid")) {
            record[3] = 3;
            assert(write(3, record, sizeof(record)) == sizeof(record));
            return 1;
        }
        unsigned stage;
        unsigned last = !strcmp(scenario, "ready") ? 5 : 3;
        for (stage = 1; stage <= last; stage++) {
            record[3] = (unsigned char)stage;
            assert(write(3, record, sizeof(record)) == sizeof(record));
        }
        if (last == 5)
            for (;;)
                pause();
        return 0;
    }
    assert(argc == 1 && argv[0][0] == '/');
    assert(cp_log_start(STDERR_FILENO, "cm_lifecycle_test") == 0);
    struct cm_manager m;
    initialize(&m, argv[0]);
    struct cp_session_descriptor descriptor = {CP_SESSION_WLAN,
                                               (uint32_t)getpid(),
                                               42,
                                               CP_SESSION_CONNECTOR_NEW,
                                               CP_SESSION_NO_USB_SLOT,
                                               7,
                                               8,
                                               9,
                                               10};
    assert(!cm_bind_session(&m, &descriptor)); /* Already has a queued setup. */
    m.setup = 0;
    descriptor.pid++;
    assert(!cm_bind_session(&m, &descriptor));
    descriptor.pid--;
    assert(cm_bind_session(&m, &descriptor) && cm_bind_session(&m, &descriptor));
    descriptor.launch++;
    assert(!cm_bind_session(&m, &descriptor));
    m.setup = 1;
    assert(cm_usb_supervise(&m, &interrupted) == 1 && !m.attempts);
    assert(state_count == 1 && states[0] == CM_SETUP_FAILED);
    verify_reaped(&m);
    setenv("CM_TEST_SCENARIO", "link", 1);
    initialize(&m, argv[0]);
    assert(cm_usb_supervise(&m, &interrupted) == 1 && m.attempts == CM_ATTEMPT_LIMIT);
    assert(state_count == 1 && states[0] == CM_SETUP_FAILED);
    verify_reaped(&m);
    setenv("CM_TEST_SCENARIO", "ready", 1);
    initialize(&m, argv[0]);
    pthread_t ready_thread;
    assert(!pthread_create(&ready_thread, NULL, cancel_ready, &m));
    assert(cm_usb_supervise(&m, &interrupted) == 0);
    pthread_join(ready_thread, NULL);
    assert(state_count == 3 && states[0] == CM_SETUP_COMPLETED && states[1] == CM_STOPPED &&
           states[2] == CM_TEARDOWN_COMPLETE);
    verify_reaped(&m);
    for (unsigned clean = 0; clean < 2; clean++) {
        initialize(&m, argv[0]);
        network_active = network_stops = network_ticks = 0;
        network_result = clean ? CM_NETWORK_ENDED : CM_NETWORK_FAILED;
        m.usb_network.authenticated = network_authenticated;
        m.usb_network.tick = network_tick;
        m.usb_network.stop = network_stop;
        m.usb_network.context = &m;
        assert(cm_usb_supervise(&m, &interrupted) == (clean ? 0 : 1));
        assert(network_ticks == 1 && network_stops == 1 && !network_active);
        assert(state_count == 3 && states[0] == CM_SETUP_COMPLETED && states[1] == CM_STOPPED &&
               states[2] == (clean ? CM_TEARDOWN_COMPLETE : CM_ERROR));
        verify_reaped(&m);
    }
    setenv("CM_TEST_SCENARIO", "invalid", 1);
    initialize(&m, argv[0]);
    assert(cm_usb_supervise(&m, &interrupted) == 1 && m.attempts == CM_ATTEMPT_LIMIT);
    assert(state_count == 1 && states[0] == CM_SETUP_FAILED);
    verify_reaped(&m);
    setenv("CM_TEST_SCENARIO", "stall", 1);
    initialize(&m, argv[0]);
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, cancel, &m));
    assert(cm_usb_supervise(&m, &interrupted) == 0);
    pthread_join(thread, NULL);
    assert(state_count == 2 && states[0] == CM_STOPPED && states[1] == CM_TEARDOWN_COMPLETE);
    verify_reaped(&m);
    /* Exercise real monotonic deadlines against a worker which never reports
     * progress. No clock mock that could hide an underflow after spawn. */
    initialize(&m, argv[0]);
    assert(cm_usb_supervise(&m, &interrupted) == 1 && m.attempts == CM_ATTEMPT_LIMIT);
    assert(state_count == 1 && states[0] == CM_SETUP_FAILED);
    verify_reaped(&m);
    cp_log_stop();
    return 0;
}
