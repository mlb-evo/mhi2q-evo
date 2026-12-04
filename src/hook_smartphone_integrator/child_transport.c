#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "child_transport.h"
#include "../common/carplay_session_channel.h"
#include "../common/local_peer.h"
#include "../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum {
    SI_CHANNEL_POLL_MS = 20,
    SI_CHANNEL_EXCHANGE_TIMEOUT_MS = 15000,
    SI_CHANNEL_SELFTEST_TIMEOUT_MS = 1000
};
struct si_child_channel {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t owner, worker;
    struct si_callback_gate *gate;
    struct si_callback_source identity;
    struct cp_session_descriptor descriptor;
    struct cp_session_bootstrap bootstrap;
    unsigned has_bootstrap;
    struct cp_session_channel channel;
    uint64_t counter, registration, deadline;
    uid_t uid;
    unsigned active, acknowledged, lost, submitting, stopped, joined, joining, fault;
    enum si_child_transport_ready ready;
    int listener;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    dev_t device;
    ino_t inode;
};
static uint64_t now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static int on_si(struct si_child_channel *t) {
    return t && pthread_equal(t->owner, pthread_self());
}
static int same(const struct si_callback_source *a, const struct si_callback_source *b) {
    return a && b && a->launch == b->launch && a->revision == b->revision && a->app == b->app;
}
static int flags(int fd) {
    int f = fcntl(fd, F_GETFL, 0);
    return f >= 0 && fcntl(fd, F_SETFL, f | O_NONBLOCK) >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0;
}
static void wake(struct si_child_channel *t) {
    if (!t->gate->api.wake(t->gate->api.context)) {
        pthread_mutex_lock(&t->mutex);
        t->fault = 1;
        pthread_mutex_unlock(&t->mutex);
        cp_log_puts("[si-child] transport wake failed\n");
    }
}
static int credential_selftest(struct si_child_channel *t) {
    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, t->path, strlen(t->path) + 1);
    int client = socket(AF_UNIX, SOCK_STREAM, 0), server = -1, ok = 0;
    if (client < 0)
        return 0;
    int connected = -1;
    if (flags(client)) {
        connected = connect(client, (struct sockaddr *)&address, sizeof(address));
        if (connected < 0 && errno == EINPROGRESS) {
            struct pollfd p = {client, POLLOUT, 0};
            if (poll(&p, 1, SI_CHANNEL_SELFTEST_TIMEOUT_MS) > 0) {
                int error;
                socklen_t size = sizeof(error);
                if (getsockopt(client, SOL_SOCKET, SO_ERROR, &error, &size) >= 0 &&
                    size == sizeof(error) && !error)
                    connected = 0;
            }
        }
    }
    if (!connected) {
        server = accept(t->listener, NULL, NULL);
        ok = server >= 0 && cp_local_peer_matches(server, getpid(), geteuid()) &&
             cp_local_peer_matches(client, getpid(), geteuid());
    }
    if (server >= 0)
        close(server);
    close(client);
    return ok;
}
/* Called with mutex held; queue/wake never borrows descriptor or native data.
 * Retirement may invalidate the event while submission is in progress. */
static void submit(struct si_child_channel *t, enum si_callback_kind kind) {
    struct si_callback_source identity = t->identity;
    uint64_t serial = t->registration;
    ++t->submitting;
    pthread_mutex_unlock(&t->mutex);
    int result = si_callback_gate_submit_registered(t->gate, &identity, kind, 0, 0, serial);
    pthread_mutex_lock(&t->mutex);
    --t->submitting;
    if (result == SI_CALLBACK_FAILED)
        t->fault = 1;
}
static void close_peer(struct si_child_channel *t) {
    if (t->channel.fd >= 0) {
        close(t->channel.fd);
        t->channel.fd = -1;
    }
}
static void *produce(void *context) {
    struct si_child_channel *t = context;
    int supported = credential_selftest(t);
    pthread_mutex_lock(&t->mutex);
    t->ready = supported ? SI_CHILD_TRANSPORT_READY : SI_CHILD_TRANSPORT_FAILED;
    if (!supported)
        t->fault = 1;
    pthread_mutex_unlock(&t->mutex);
    if (!supported)
        cp_log_printf("[si-child] transport credential selftest failed errno=%d\n", errno);
    wake(t);
    if (!supported)
        return NULL;
    for (;;) {
        struct pollfd events[2];
        unsigned retired = 0, status_changed = 0;
        pthread_mutex_lock(&t->mutex);
        if (!t->active || t->stopped) {
            retired = t->channel.fd >= 0;
            close_peer(t);
        }
        unsigned stopped = t->stopped;
        events[0].fd = t->listener;
        events[0].events = t->active && !t->lost && t->channel.fd < 0 ? POLLIN : 0;
        events[0].revents = 0;
        events[1].fd = t->channel.fd;
        events[1].events = POLLIN;
        if (events[1].fd >= 0 && cp_session_channel_wants_write(&t->channel))
            events[1].events |= POLLOUT;
        events[1].revents = 0;
        pthread_mutex_unlock(&t->mutex);
        if (retired)
            wake(t);
        if (stopped)
            return NULL;
        int polled = poll(events, 2, SI_CHANNEL_POLL_MS);
        int error = polled < 0 && errno != EINTR;
        int io_error = error ? errno : 0;
        pthread_mutex_lock(&t->mutex);
        if (t->active && !t->lost && !t->stopped) {
            if (events[0].revents & POLLIN) {
                int fd = accept(t->listener, NULL, NULL);
                if (fd >= 0) {
                    struct cp_session_channel candidate;
                    int accepted =
                        t->has_bootstrap
                            ? cp_session_channel_server_bootstrap(&candidate, fd, &t->descriptor,
                                                                  t->uid, &t->bootstrap)
                            : cp_session_channel_server(&candidate, fd, &t->descriptor, t->uid);
                    if (accepted)
                        t->channel = candidate;
                    else
                        close(fd); /* Foreign peers receive no descriptor. */
                } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                    error = 1;
                    io_error = errno;
                }
            }
            uint64_t now = now_ms();
            uint64_t previous_listener_sequence = t->channel.listener_sequence;
            enum cp_session_channel_state state = t->channel.fd >= 0
                                                      ? cp_session_channel_pump(&t->channel)
                                                      : CP_SESSION_CHANNEL_EXCHANGING;
            status_changed = t->channel.listener_sequence != previous_listener_sequence;
            const char *loss = error                                                  ? "io"
                               : !now                                                 ? "clock"
                               : (events[0].revents & (POLLERR | POLLHUP | POLLNVAL)) ? "listener"
                               : state == CP_SESSION_CHANNEL_FAILED                   ? "channel"
                               : (!t->acknowledged && now >= t->deadline) ? "parameter_timeout"
                                                                          : NULL;
            if (loss) {
                cp_log_printf(
                    "[si-child] channel lost reason=%s errno=%d launch=%llu revision=%llu "
                    "registration=%llu state=%u acknowledged=%u listener_revents=%u "
                    "peer_revents=%u mono_ms=%llu\n",
                    loss,
                    error                                ? io_error
                    : state == CP_SESSION_CHANNEL_FAILED ? t->channel.error
                                                         : 0,
                    (unsigned long long)t->identity.launch,
                    (unsigned long long)t->identity.revision, (unsigned long long)t->registration,
                    (unsigned)state, t->acknowledged, (unsigned)events[0].revents,
                    (unsigned)events[1].revents, (unsigned long long)now);
                t->lost = 1;
                close_peer(t);
                submit(t, SI_CALLBACK_CHILD_CHANNEL_LOST);
            } else if (!t->acknowledged && state == CP_SESSION_CHANNEL_ACTIVE) {
                t->acknowledged = 1;
                submit(t, SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED);
            }
        }
        pthread_mutex_unlock(&t->mutex);
        if (status_changed)
            wake(t);
    }
}
static void unlink_owned(struct si_child_channel *t) {
    struct stat current;
    if (!lstat(t->path, &current) && S_ISSOCK(current.st_mode) && current.st_uid == geteuid() &&
        current.st_dev == t->device && current.st_ino == t->inode)
        unlink(t->path);
}
struct si_child_channel *si_child_transport_start_diagnostic(struct si_callback_gate *gate,
                                                             const char *path,
                                                             const char **failure_stage) {
    const char *stage = "transport_arguments";
    int error = EINVAL;
    struct sockaddr_un address;
    struct stat node;
    if (failure_stage)
        *failure_stage = stage;
    if (!gate || !path || !gate->api.wake || !pthread_equal(gate->event_thread, pthread_self()) ||
        path[0] != '/' || strlen(path) >= sizeof(address.sun_path)) {
        errno = error;
        return NULL;
    }
    if (failure_stage)
        *failure_stage = "transport_allocate";
    struct si_child_channel *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->channel.fd = t->listener = -1;
    t->owner = pthread_self();
    t->gate = gate;
    memcpy(t->path, path, strlen(path) + 1);
    int result = pthread_mutex_init(&t->mutex, NULL);
    if (result) {
        if (failure_stage)
            *failure_stage = "transport_mutex";
        free(t);
        errno = result;
        return NULL;
    }
    result = pthread_cond_init(&t->condition, NULL);
    if (result) {
        if (failure_stage)
            *failure_stage = "transport_condition";
        pthread_mutex_destroy(&t->mutex);
        free(t);
        errno = result;
        return NULL;
    }
    stage = "transport_socket";
    t->listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (t->listener < 0)
        goto failed;
    stage = "transport_flags";
    if (!flags(t->listener))
        goto failed;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path) + 1);
    stage = "transport_bind";
    if (bind(t->listener, (struct sockaddr *)&address, sizeof(address)))
        goto failed;
    stage = "transport_node_stat";
    if (lstat(path, &node))
        goto failed;
    stage = "transport_node_owner";
    if (!S_ISSOCK(node.st_mode) || node.st_uid != geteuid()) {
        errno = EACCES;
        goto failed;
    }
    t->device = node.st_dev;
    t->inode = node.st_ino;
    stage = "transport_chmod";
    if (chmod(path, 0600))
        goto failed_owned;
    stage = "transport_listen";
    if (listen(t->listener, 1))
        goto failed_owned;
    stage = "transport_worker";
    result = pthread_create(&t->worker, NULL, produce, t);
    if (result) {
        errno = result;
        goto failed_owned;
    }
    if (failure_stage)
        *failure_stage = NULL;
    return t;
failed_owned:
    error = errno;
    unlink_owned(t);
    errno = error;
failed:
    error = errno;
    if (failure_stage)
        *failure_stage = stage;
    if (t->listener >= 0)
        close(t->listener);
    pthread_cond_destroy(&t->condition);
    pthread_mutex_destroy(&t->mutex);
    free(t);
    errno = error;
    return NULL;
}
struct si_child_channel *si_child_transport_start(struct si_callback_gate *gate, const char *path) {
    return si_child_transport_start_diagnostic(gate, path, NULL);
}
enum si_child_transport_ready si_child_transport_ready(struct si_child_channel *t) {
    if (!on_si(t))
        return SI_CHILD_TRANSPORT_FAILED;
    pthread_mutex_lock(&t->mutex);
    enum si_child_transport_ready ready =
        t->fault || t->stopped ? SI_CHILD_TRANSPORT_FAILED : t->ready;
    pthread_mutex_unlock(&t->mutex);
    return ready;
}
static int publish(struct si_child_channel *t, const struct si_callback_source *identity,
                   const struct cp_session_descriptor *d, uid_t uid,
                   const struct cp_session_bootstrap *b) {
    if (!on_si(t) || t->gate->mode != SI_CALLBACK_OWNER_SI_CHILD || !identity ||
        !cp_session_descriptor_valid(d) || uid == (uid_t)-1 || d->launch != identity->launch ||
        d->revision != identity->revision || !si_callback_gate_matches_source(t->gate, identity))
        return 0;
    if (b && (d->transport != CP_SESSION_WLAN || !cp_session_bootstrap_valid(b)))
        return 0;
    uint64_t now = now_ms();
    if (!now || now > UINT64_MAX - SI_CHANNEL_EXCHANGE_TIMEOUT_MS)
        return 0;
    pthread_mutex_lock(&t->mutex);
    int ok = t->ready == SI_CHILD_TRANSPORT_READY && !t->fault && !t->stopped &&
             t->channel.fd < 0 && !t->submitting && !t->active && t->counter < UINT64_MAX;
    if (ok) {
        t->identity = *identity;
        t->descriptor = *d;
        t->has_bootstrap = b != NULL;
        memset(&t->bootstrap, 0, sizeof(t->bootstrap));
        if (b)
            t->bootstrap = *b;
        t->uid = uid;
        t->registration = ++t->counter;
        t->deadline = now + SI_CHANNEL_EXCHANGE_TIMEOUT_MS;
        t->active = 1;
        t->acknowledged = t->lost = 0;
    }
    pthread_mutex_unlock(&t->mutex);
    return ok;
}
int si_child_transport_publish(struct si_child_channel *t, const struct si_callback_source *source,
                               const struct cp_session_descriptor *d, uid_t uid) {
    return publish(t, source, d, uid, NULL);
}
int si_child_transport_publish_bootstrap(struct si_child_channel *t,
                                         const struct si_callback_source *source,
                                         const struct cp_session_descriptor *d, uid_t uid,
                                         const struct cp_session_bootstrap *b) {
    return b && publish(t, source, d, uid, b);
}
int si_child_transport_listener(struct si_child_channel *t, const struct si_callback_source *source,
                                struct cp_bt_listener *out, unsigned *ready) {
    if (!on_si(t) || !source || !out || !ready)
        return 0;
    pthread_mutex_lock(&t->mutex);
    int valid = t->active && t->acknowledged && !t->lost && !t->fault && !t->stopped &&
                same(source, &t->identity) && t->channel.state == CP_SESSION_CHANNEL_ACTIVE &&
                t->channel.has_bootstrap && t->channel.listener.launch;
    if (valid) {
        *out = t->channel.listener;
        *ready = t->channel.listener_ready;
    }
    pthread_mutex_unlock(&t->mutex);
    return valid;
}
int si_child_transport_retire(struct si_child_channel *t,
                              const struct si_callback_source *identity) {
    if (!on_si(t))
        return 0;
    pthread_mutex_lock(&t->mutex);
    int ok = !t->active || same(identity, &t->identity);
    if (ok) {
        t->active = 0;
        t->registration = 0;
    }
    pthread_mutex_unlock(&t->mutex);
    return ok;
}
int si_child_transport_drained(struct si_child_channel *t) {
    if (!on_si(t))
        return 0;
    pthread_mutex_lock(&t->mutex);
    int drained = !t->active && t->channel.fd < 0 && !t->submitting;
    pthread_mutex_unlock(&t->mutex);
    return drained;
}
int si_child_transport_validate(void *context, const struct si_callback_source *identity,
                                enum si_callback_kind kind, uint64_t serial) {
    struct si_child_channel *t = context;
    if (!on_si(t) || !serial ||
        (kind != SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED && kind != SI_CALLBACK_CHILD_CHANNEL_LOST)) {
        return 0;
    }
    pthread_mutex_lock(&t->mutex);
    int valid =
        t->active && serial == t->registration && same(identity, &t->identity) &&
        (kind == SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED ? t->acknowledged && !t->lost && !t->fault
                                                       : t->lost);
    pthread_mutex_unlock(&t->mutex);
    return valid;
}
int si_child_transport_stop(struct si_child_channel *t) {
    return on_si(t) && si_child_transport_shutdown(t);
}
int si_child_transport_shutdown(struct si_child_channel *t) {
    if (!t)
        return 0;
    pthread_mutex_lock(&t->mutex);
    while (t->joining)
        pthread_cond_wait(&t->condition, &t->mutex);
    t->stopped = 1;
    t->active = 0;
    t->registration = 0;
    if (t->joined) {
        pthread_mutex_unlock(&t->mutex);
        return 1;
    }
    t->joining = 1;
    pthread_mutex_unlock(&t->mutex);
    int joined = !pthread_join(t->worker, NULL);
    if (joined) {
        close(t->listener);
        t->listener = -1;
        unlink_owned(t);
    }
    pthread_mutex_lock(&t->mutex);
    t->joined = joined;
    t->joining = 0;
    pthread_cond_broadcast(&t->condition);
    pthread_mutex_unlock(&t->mutex);
    return joined;
}
int si_child_transport_destroy(struct si_child_channel *t) {
    if (!on_si(t) || !t->joined || !si_callback_gate_child_drained(t->gate))
        return 0;
    pthread_cond_destroy(&t->condition);
    pthread_mutex_destroy(&t->mutex);
    free(t);
    return 1;
}
