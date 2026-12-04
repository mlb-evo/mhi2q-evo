#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "unified_runtime.h"
#include "carplay_manager.h"
#include "shared_services.h"
#include "usb/runtime.h"
#include "wlan_bootstrap.h"
#include "../common/async_log.h"
#include "../common/carplay_session_channel.h"
#include "wlan/receiver.h"
#include "dsicarplay/dsicarplay_provider.h"
#include "dsicarplay/dsicarplay_provider.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { CM_DESCRIPTOR_TIMEOUT_MS = 15000, CM_BOOTSTRAP_REVALIDATE_MS = 250 };
struct cm_runtime {
    struct cm_manager *manager;
    struct cm_shared_services *services;
    struct cm_usb_runtime *wired;
    struct cp_session_channel channel;
    const volatile sig_atomic_t *interrupted;
    unsigned managed, epoch, listening, started, ended, bootstrap_failed, endpoint_published,
        owner_loss_logged;
    struct cp_process_identity bt_owner;
    uint64_t bt_checked;
};
static void pause_poll(void) {
    struct timespec delay = {0, CM_POLL_MS * 1000000L};
    nanosleep(&delay, NULL);
}
static int owner_lost(struct cm_runtime *r, const char *reason) {
    if (!r->owner_loss_logged) {
        r->owner_loss_logged = 1;
        cp_log_printf("carplay_manager=owner_lost reason=%s signal=%d mono_ms=%llu\n", reason,
                      (int)*r->interrupted, (unsigned long long)cm_now_ms());
    }
    return 0;
}
static int alive(void *context) {
    struct cm_runtime *r = context;
    if (r->bootstrap_failed) {
        return owner_lost(r, "bootstrap");
    }
    if (*r->interrupted) {
        return owner_lost(r, "signal");
    }
    if (dsicarplay_failed(cm_shared_services_provider(r->services))) {
        return owner_lost(r, "native_provider");
    }
    if (r->managed && cp_session_channel_pump(&r->channel) == CP_SESSION_CHANNEL_FAILED) {
        return owner_lost(r, "si_channel");
    }
    if (r->manager->wireless_core_bound && !r->started) {
        uint64_t now = cm_now_ms();
        if (!now || now < r->bt_checked) {
            r->bootstrap_failed = 1;
            cp_log_puts("carplay_manager=bootstrap_lost reason=clock\n");
            return 0;
        }
        if (now - r->bt_checked >= CM_BOOTSTRAP_REVALIDATE_MS) {
            struct cp_process_identity current;
            if (!cm_wlan_bootstrap_owner(&r->channel.bootstrap, &current) ||
                !cp_process_identity_same(&current, &r->bt_owner)) {
                r->bootstrap_failed = 1;
                cp_log_printf("carplay_manager=bootstrap_lost peer_pid=%ld errno=%d\n",
                              (long)r->bt_owner.peer.pid, errno);
                return 0;
            }
            r->bt_checked = now;
        }
    }
    return 1;
}
static int stopping(void *context) {
    struct cm_runtime *r = context;
    if (!alive(r)) {
        return 1;
    }
    pthread_mutex_lock(&r->manager->mutex);
    int stopped = r->manager->stop || r->manager->cancel || r->manager->epoch != r->epoch;
    pthread_mutex_unlock(&r->manager->mutex);
    return stopped;
}
static int receiver_listening(void *context, unsigned port, const unsigned char *key, size_t size) {
    struct cm_runtime *r = context;
    if (stopping(r) || r->endpoint_published || size != CP_BT_PUBLIC_KEY_BYTES ||
        !cp_session_channel_listener(&r->channel, port, key, 1)) {
        return 0;
    }
    r->endpoint_published = 1;
    return cp_session_channel_pump(&r->channel) != CP_SESSION_CHANNEL_FAILED;
}
static int receiver_event(void *context, enum wlan_receiver_event event) {
    struct cm_runtime *r = context;
    struct cm_manager *m = r->manager;
    if (stopping(r) || (event == WR_SESSION_LISTENING && !r->endpoint_published)) {
        return 0;
    }
    pthread_mutex_lock(&m->mutex);
    int valid = !m->stop && !m->cancel && m->epoch == r->epoch;
    if (valid && event == WR_SESSION_LISTENING && !r->listening) {
        r->listening = 1;
        m->session_ready = 1;
    } else if (valid && event == WR_SESSION_STARTED && r->listening && !r->started) {
        r->started = 1;
    } else if (valid && event == WR_SESSION_ENDED && r->listening && !r->ended) {
        r->ended = 1;
        pthread_mutex_unlock(&m->mutex);
        cp_log_puts("carplay_manager=wifi_session_ended reason=phone_teardown");
        return 1;
    } else {
        valid = 0;
    }
    pthread_mutex_unlock(&m->mutex);
    if (valid && event == WR_SESSION_STARTED) {
        cp_log_printf("carplay_manager=wifi_session_owned launch=%llu epoch=%u mono_ms=%llu\n",
                      (unsigned long long)m->session.launch, r->epoch,
                      (unsigned long long)cm_now_ms());
    }
    if (valid) {
        cm_native_state(m, r->epoch,
                        event == WR_SESSION_LISTENING ? CM_SETUP_COMPLETED : CM_STARTED);
    }
    return valid;
}
/* Failure reasons never include bootstrap credentials or mutable native data.
 * error=0 denotes a logical rejection with no meaningful syscall errno. */
static int startup_failed(struct cm_runtime *r, const char *stage, const char *reason, int error) {
    int saved_error = errno;
    cp_log_printf("carplay_manager=startup_failed stage=%s reason=%s errno=%d "
                  "channel_state=%u signal=%d mono_ms=%llu\n",
                  stage, reason, error, (unsigned)r->channel.state, (int)*r->interrupted,
                  (unsigned long long)cm_now_ms());
    errno = saved_error;
    return 0;
}
static int exchange(struct cm_runtime *r, enum cp_session_channel_state target, uint64_t until,
                    const char *stage) {
    for (;;) {
        uint64_t now = cm_now_ms();
        if (*r->interrupted) {
            return startup_failed(r, stage, "interrupted", 0);
        }
        if (!now) {
            return startup_failed(r, stage, "clock", 0);
        }
        if (now >= until) {
            return startup_failed(r, stage, "timeout", 0);
        }
        enum cp_session_channel_state state = cp_session_channel_pump(&r->channel);
        if (state == CP_SESSION_CHANNEL_FAILED) {
            return startup_failed(r, stage, "channel", r->channel.error);
        }
        if (state == target) {
            return 1;
        }
        struct pollfd p = {r->channel.fd, POLLIN, 0};
        if (cp_session_channel_wants_write(&r->channel)) {
            p.events |= POLLOUT;
        }
        if (poll(&p, 1, CM_POLL_MS) < 0 && errno != EINTR) {
            return startup_failed(r, stage, "poll", errno);
        }
    }
}
static int connect_parent(struct cm_runtime *r, const char *path) {
    struct sockaddr_un address;
    if (!path || path[0] != '/' || strlen(path) >= sizeof(address.sun_path)) {
        return startup_failed(r, "parent_path", "validation", 0);
    }
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path) + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return startup_failed(r, "parent_socket", "socket", errno);
    }
    r->channel.fd = fd;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return startup_failed(r, "parent_socket_flags", "get", errno);
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return startup_failed(r, "parent_socket_flags", "nonblocking", errno);
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        return startup_failed(r, "parent_socket_flags", "cloexec", errno);
    }
    int result = connect(fd, (struct sockaddr *)&address, sizeof(address));
    if (result < 0 && errno != EINPROGRESS) {
        return startup_failed(r, "parent_connect", "connect", errno);
    }
    uint64_t now = cm_now_ms(), until = now + CM_DESCRIPTOR_TIMEOUT_MS;
    if (!now) {
        return startup_failed(r, "parent_connect", "clock", 0);
    }
    while (result < 0) {
        struct pollfd p = {fd, POLLOUT, 0};
        now = cm_now_ms();
        if (*r->interrupted) {
            return startup_failed(r, "parent_connect", "interrupted", 0);
        }
        if (!now) {
            return startup_failed(r, "parent_connect", "clock", 0);
        }
        if (now >= until) {
            return startup_failed(r, "parent_connect", "timeout", 0);
        }
        result = poll(&p, 1, CM_POLL_MS);
        if (result < 0 && errno != EINTR) {
            return startup_failed(r, "parent_connect", "poll", errno);
        }
        if (result <= 0) {
            result = -1;
            continue;
        }
        int error;
        socklen_t size = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0) {
            return startup_failed(r, "parent_connect", "socket_error_query", errno);
        }
        if (size != sizeof(error)) {
            return startup_failed(r, "parent_connect", "socket_error_size", 0);
        }
        if (error) {
            return startup_failed(r, "parent_connect", "socket_error", error);
        }
    }
    if (!cp_session_channel_client(&r->channel, fd, getppid(), geteuid())) {
        return startup_failed(r, "parent_peer", "channel", r->channel.error);
    }
    if (!exchange(r, CP_SESSION_CHANNEL_OFFERED, until, "si_offer")) {
        return 0; /* exchange already recorded the precise failure. */
    }
    if (!cm_bind_session(r->manager, &r->channel.descriptor)) {
        return startup_failed(r, "bind_session", "validation", 0);
    }
    return 1;
}
static int wireless_run(struct cm_runtime *r, const struct wlan_receiver_config *config) {
    struct cm_manager *m = r->manager;
    cp_log_printf("carplay_manager=setup_wait launch=%llu mono_ms=%llu\n",
                  (unsigned long long)m->session.launch, (unsigned long long)cm_now_ms());
    for (;;) {
        if (!alive(r)) {
            return 1;
        }
        pthread_mutex_lock(&m->mutex);
        unsigned stop = m->stop, cancel = m->cancel, setup = m->setup;
        r->epoch = m->epoch;
        if (setup) {
            m->setup = 0;
        }
        pthread_mutex_unlock(&m->mutex);
        if (stop) {
            cp_log_puts("carplay_manager=setup_wait_end reason=stop\n");
            return 1;
        }
        if (cancel) {
            cp_log_puts("carplay_manager=setup_wait_end reason=cancel\n");
            cm_native_state(m, r->epoch, CM_STOPPED);
            cm_native_state(m, r->epoch, CM_TEARDOWN_COMPLETE);
            return 0;
        }
        if (setup) {
            break;
        }
        pause_poll();
    }
    const struct wlan_receiver_session session = {m->session.generation, receiver_event, r,
                                                  receiver_listening};
    const struct wlan_receiver_host host = {stopping, r, cm_shared_services_provider(r->services),
                                            r->bt_owner.peer.pid, &session};
    cp_log_printf("carplay_manager=wireless_core_start epoch=%u launch=%llu\n", r->epoch,
                  (unsigned long long)m->session.launch);
    int result = wlan_receiver_run(config, &host);
    if (r->endpoint_published && cp_session_channel_listener(&r->channel, 0, NULL, 0)) {
        cp_session_channel_pump(&r->channel);
    }
    pthread_mutex_lock(&m->mutex);
    unsigned epoch = m->epoch, cancelled = m->cancel;
    m->session_ready = 0;
    pthread_mutex_unlock(&m->mutex);
    /* The core has synchronously closed media, helper jobs and resources before
     * native teardown completion can let SI start a different transport. */
    if (cancelled) {
        cm_native_state(m, epoch, CM_STOPPED);
        cm_native_state(m, epoch, CM_TEARDOWN_COMPLETE);
    } else if (!r->listening) {
        cm_native_state(m, epoch, CM_SETUP_FAILED);
    } else if (r->ended) {
        /* A phone-initiated end is a completed teardown, as on USB. */
        cm_native_state(m, epoch, CM_STOPPED);
        cm_native_state(m, epoch, CM_TEARDOWN_COMPLETE);
    } else {
        cm_native_state(m, epoch, CM_STOPPED);
        cm_native_state(m, epoch, CM_ERROR);
    }
    cp_log_printf("carplay_manager=wireless_core_closed status=%d\n", result);
    return cancelled || r->ended ? 0 : 1;
}
int cm_unified_run(struct cm_manager *m, int argc, char **argv,
                   int (*usb_supervise)(struct cm_manager *, const volatile sig_atomic_t *),
                   const volatile sig_atomic_t *interrupted, int (*install_handlers)(void)) {
    struct cm_runtime r;
    memset(&r, 0, sizeof(r));
    r.channel.fd = -1;
    r.manager = m;
    r.interrupted = interrupted;
    r.managed = argc != 1;
    int result = 1;
    struct cm_wlan_config wlan;
    if (!install_handlers()) {
        startup_failed(&r, "initial_signal_handlers", "install", errno);
        return 1;
    }
    if (r.managed) {
        if (argc < 3 || strcmp(argv[1], "--si-session")) {
            startup_failed(&r, "session_arguments", "validation", 0);
            goto done;
        }
        if (!connect_parent(&r, argv[2])) {
            goto done; /* connect_parent records its exact failure boundary. */
        }
        if (argc != 3) {
            startup_failed(&r, "session_arguments", "validation", 0);
            goto done;
        }
        if (m->session.transport == CP_SESSION_WLAN) {
            if (!r.channel.has_bootstrap) {
                startup_failed(&r, "bootstrap_offer", "missing", 0);
                goto done;
            }
            if (!cm_wlan_bootstrap_owner(&r.channel.bootstrap, &r.bt_owner)) {
                startup_failed(&r, "bootstrap_owner", "validation", errno);
                goto done;
            }
            if (!cm_wlan_config_init(&wlan, &r.channel.bootstrap, m->session.generation)) {
                startup_failed(&r, "wlan_config", "validation", 0);
                goto done;
            }
            r.bt_checked = cm_now_ms();
            if (!r.bt_checked) {
                startup_failed(&r, "bootstrap_clock", "clock", 0);
                goto done;
            }
            m->wireless_core_bound = 1;
        }
    }
    /* Channel confirmation sends bytes; own SIGPIPE policy before that write. */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        startup_failed(&r, "sigpipe_policy", "signal", errno);
        goto done;
    }
    /* Finish accepting the immutable launch parameters before exposing native
     * services. SI starts via COMM proxy readiness, not via this channel ACK. */
    if (r.managed) {
        if (!cp_session_channel_confirm(&r.channel)) {
            startup_failed(&r, "parameter_confirm", "channel_state", 0);
            goto done;
        }
        if (!exchange(&r, CP_SESSION_CHANNEL_ACTIVE, cm_now_ms() + CM_DESCRIPTOR_TIMEOUT_MS,
                      "parameter_ack")) {
            goto done; /* exchange already records the exact failure. */
        }
        cp_log_printf("carplay_manager=session_parameters_accepted launch=%llu mono_ms=%llu\n",
                      (unsigned long long)m->session.launch, (unsigned long long)cm_now_ms());
    }
    /* This process owns SIGPIPE policy for the borrowed receiver core. */
    if (!cm_shared_services_start(m, 1, &r.services)) {
        startup_failed(&r, "shared_services", "initialization", 0);
        goto done;
    }
    if (!m->wireless_core_bound) {
        r.wired = cm_usb_runtime_create(m, cm_shared_services_provider(r.services));
        if (!r.wired) {
            startup_failed(&r, "wired_runtime", "initialization", 0);
            goto done;
        }
    }
    if (!install_handlers()) {
        startup_failed(&r, "restored_signal_handlers", "install", errno);
        goto done;
    }
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        startup_failed(&r, "restored_sigpipe_policy", "signal", errno);
        goto done;
    }
    m->owner_alive = alive;
    m->owner_context = &r;
    cp_log_printf("carplay_manager=unified_runtime transport=%s shared_agent=1\n",
                  m->wireless_core_bound ? "wlan" : "usb");
    result =
        m->wireless_core_bound ? wireless_run(&r, &wlan.receiver) : usb_supervise(m, interrupted);
    if (!alive(&r)) {
        result = 1;
    }
done:
    cp_log_printf("carplay_manager=runtime_end status=%d signal=%d services=%u channel_open=%u "
                  "mono_ms=%llu\n",
                  result, (int)*r.interrupted, r.services != NULL, r.channel.fd >= 0,
                  (unsigned long long)cm_now_ms());
    m->owner_alive = NULL;
    m->owner_context = NULL;
    cm_usb_runtime_close(&r.wired);
    int services_closed = cm_shared_services_stop(&r.services);
    if (!services_closed) {
        result = 1;
    }
    cp_log_printf("carplay_manager=cleanup_services complete=%u retained=%u mono_ms=%llu\n",
                  !!services_closed, r.services != NULL, (unsigned long long)cm_now_ms());
    int close_error = 0;
    if (r.channel.fd >= 0 && close(r.channel.fd) < 0) {
        close_error = errno;
    }
    cp_log_printf("carplay_manager=cleanup_end status=%d channel_close_errno=%d mono_ms=%llu\n",
                  result, close_error, (unsigned long long)cm_now_ms());
    return result;
}
