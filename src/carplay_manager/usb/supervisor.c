#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "supervisor.h"
#include "../carplay_manager.h"
#include "worker_ipc.h"
#include "iap2_identity.h"
#include "../../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__QNXNTO__) && !defined(CM_NATIVE_SPAWN)
#define CM_NATIVE_SPAWN spawn
#endif
extern char **environ;

static void pause_poll(void) {
    struct timespec wait = {0, CM_POLL_MS * 1000000L};
    nanosleep(&wait, NULL);
}
static int spawn_worker(struct cm_manager *m, unsigned epoch) {
    int fds[2], status, error;
#ifndef CM_NATIVE_SPAWN
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
#endif
    const char *stage = "socketpair";
    struct cua_vehicle_identity vehicle = {0};
    unsigned engine = 0;
    if (m->usb_network.vehicle_identity &&
        m->usb_network.vehicle_identity(m->usb_network.context, epoch, &engine)) {
        vehicle.available = 1;
        vehicle.engine = engine;
    }
    char *args[] = {(char *)m->executable, "--usb-session-worker", CM_USB_ENDPOINT,
                    CM_IDENTITY_HELPER,    CM_AUTH_HELPER,         NULL};
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, fds)) {
        cp_log_printf("carplay_manager=worker_spawn_failed stage=%s error=%d\n", stage, errno);
        return 0;
    }
    /* Move both descriptors above the dedicated child status fd before dup2;
     * stdin/stdout may have been closed by SI. */
    int reader = fcntl(fds[0], F_DUPFD, CM_WORKER_STATUS_FD + 1);
    int writer = fcntl(fds[1], F_DUPFD, CM_WORKER_STATUS_FD + 1);
    close(fds[0]);
    close(fds[1]);
    if (reader < 0 || writer < 0) {
        if (reader >= 0)
            close(reader);
        if (writer >= 0)
            close(writer);
        return 0;
    }
    status = cua_configure(reader) && cua_configure(writer);
    if (!status) {
        close(reader);
        close(writer);
        return 0;
    }
    if (cua_send(reader, CUA_IDENTITY, 0, 0, (const unsigned char *)&vehicle, sizeof(vehicle)) !=
        1) {
        cp_log_puts("carplay_manager=worker_identity_prelude_failed");
        close(reader);
        close(writer);
        return 0;
    }
#ifdef CM_NATIVE_SPAWN
    /* QNX helpers and stock ProcessTNG use the native descriptor map. Map only
     * stderr and the status/application socket; the worker needs no stdin/stdout. */
    int map[CM_WORKER_STATUS_FD + 1] = {SPAWN_FDCLOSED, SPAWN_FDCLOSED, STDERR_FILENO, writer};
    struct inheritance inherit;
    memset(&inherit, 0, sizeof(inherit));
    inherit.flags = SPAWN_SETGROUP;
    inherit.pgroup = SPAWN_NEWPGROUP;
    stage = "qnx_fd_map";
    m->child =
        CM_NATIVE_SPAWN(m->executable, CM_WORKER_STATUS_FD + 1, map, &inherit, args, environ);
    error = m->child < 0 ? errno : 0;
    if (error)
        m->child = 0;
#else
    stage = "actions_init";
    error = posix_spawn_file_actions_init(&actions);
    if (!error) {
        stage = "actions_map";
        error = posix_spawn_file_actions_adddup2(&actions, writer, CM_WORKER_STATUS_FD);
        if (!error)
            error = posix_spawn_file_actions_addclose(&actions, writer);
        if (!error)
            error = posix_spawn_file_actions_addclose(&actions, reader);
        if (!error) {
            error = posix_spawnattr_init(&attributes);
            if (!error) {
                error = posix_spawnattr_setpgroup(&attributes, 0);
                if (!error)
                    error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
                if (!error) {
                    stage = "posix_spawn";
                    error =
                        posix_spawn(&m->child, m->executable, &actions, &attributes, args, environ);
                }
                posix_spawnattr_destroy(&attributes);
            }
        }
        posix_spawn_file_actions_destroy(&actions);
    }
#endif
    close(writer);
    if (error) {
        close(reader);
        cp_log_printf("carplay_manager=worker_spawn_failed stage=%s error=%d reader=%d writer=%d\n",
                      stage, error, reader, writer);
        return 0;
    }
    m->child_status_fd = reader;
    m->child_started = cm_now_ms();
    m->progress = 0;
    pthread_mutex_lock(&m->mutex);
    m->session_ready = 0;
    pthread_mutex_unlock(&m->mutex);
    cp_log_printf("carplay_manager=usb_attempt epoch=%u attempt=%u pid=%ld\n", epoch, m->attempts,
                  (long)m->child);
    return 1;
}
static void cleanup_identity(pid_t child) {
    char path[CM_IDENTITY_PATH_BYTES];
    snprintf(path, sizeof(path), CM_IDENTITY_TEMP_FORMAT, (long)child);
    unlink(path);
}
static void cancel_worker(struct cm_manager *m) {
    int status;
    if (m->usb_network.stop) {
        m->usb_network.stop(m->usb_network.context);
    }
    if (m->child > 0) {
        kill(-m->child, SIGTERM);
        uint64_t until = cm_now_ms() + CM_CHILD_STOP_MS;
        pid_t result;
        do {
            result = waitpid(m->child, &status, WNOHANG);
            if (result != 0 && !(result < 0 && errno == EINTR))
                break;
            pause_poll();
        } while (cm_now_ms() < until);
        if (result == 0 || (result < 0 && errno == EINTR)) {
            kill(-m->child, SIGKILL);
            while (waitpid(m->child, &status, 0) < 0 && errno == EINTR) {
            }
        }
        kill(-m->child, SIGKILL);
        cleanup_identity(m->child);
        m->child = 0;
    }
    if (m->child_status_fd >= 0)
        close(m->child_status_fd);
    m->child_status_fd = -1;
}
int cm_usb_supervise(struct cm_manager *m, const volatile sig_atomic_t *interrupted) {
    unsigned epoch = 0, count = 0, session_ready = 0;
    unsigned char record[CM_STATUS_BYTES];
    int failed = 0;
    for (;;) {
        int owner_lost = m->owner_alive && !m->owner_alive(m->owner_context);
        pthread_mutex_lock(&m->mutex);
        if (owner_lost)
            m->stop = 1;
        unsigned current = m->epoch, setup = m->setup, cancel = m->cancel;
        unsigned unsupported = m->session_bound && m->session.transport != CP_SESSION_USB;
        unsigned stop = m->stop || m->start_failed || *interrupted;
        m->cancel = 0;
        if (setup)
            m->setup = 0;
        if (stop || cancel || current != epoch || setup)
            m->session_ready = 0;
        pthread_mutex_unlock(&m->mutex);
        if (stop || cancel || current != epoch) {
            cancel_worker(m);
            count = 0;
            if (cancel && !stop) {
                cm_native_state(m, current, CM_STOPPED);
                cm_native_state(m, current, CM_TEARDOWN_COMPLETE);
                break;
            }
            epoch = current;
            session_ready = 0;
            pthread_mutex_lock(&m->mutex);
            m->session_ready = 0;
            pthread_mutex_unlock(&m->mutex);
            m->attempts = 0;
            m->retry_after = 0;
        }
        if (stop)
            break;
        if (setup && unsupported) {
            cp_log_puts("carplay_manager=setup_rejected reason=wireless_supervisor_not_bound");
            cm_native_state(m, current, CM_SETUP_FAILED);
            failed = 1;
            break;
        }
        if (setup) {
            session_ready = 0;
            cancel_worker(m);
            count = 0;
            m->attempts = 0;
            m->retry_after = cm_now_ms();
        }
        uint64_t now = cm_now_ms();
        if (!now) {
            cp_log_puts("carplay_manager=monotonic_clock_failed");
            failed = 1;
            break;
        }
        if (!m->child && m->retry_after && now >= m->retry_after) {
            m->retry_after = 0;
            m->attempts++;
            if (!spawn_worker(m, epoch))
                failed = 1;
        }
        if (m->child) {
            /* After the final milestone, the USB runtime owns application datagrams. */
            ssize_t n;
            if (m->progress < CM_USB_SESSION_READY) {
                n = read(m->child_status_fd, record + count, sizeof(record) - count);
            } else {
                n = -1;
                errno = EAGAIN;
            }
            if (n > 0) {
                count += (unsigned)n;
                if (count == sizeof(record)) {
                    unsigned progress = record[CM_STATUS_BYTES - 1];
                    unsigned i, reserved = 0;
                    for (i = 0; i < CM_STATUS_BYTES - 1; i++)
                        reserved |= record[i];
                    if (reserved || progress != m->progress + 1 ||
                        progress > CM_USB_SESSION_READY) {
                        failed = 1;
                    } else {
                        m->progress = progress;
                        cp_log_printf("carplay_manager=usb_progress epoch=%u stage=%u\n", epoch,
                                      progress);
                        if (progress == CM_USB_SESSION_READY) {
                            pthread_mutex_lock(&m->mutex);
                            int valid = m->epoch == epoch && !m->stop && !m->cancel;
                            if (valid)
                                m->session_ready = 1;
                            pthread_mutex_unlock(&m->mutex);
                            if (valid) {
                                if (m->usb_network.authenticated &&
                                    !m->usb_network.authenticated(m->usb_network.context, epoch)) {
                                    failed = 1;
                                } else {
                                    session_ready = 1;
                                    cm_native_state(m, epoch, CM_SETUP_COMPLETED);
                                }
                            }
                        }
                    }
                    count = 0;
                }
            } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
                failed = 1;
            }
            /* Drain all queued milestones before interpreting child exit. */
            if (n > 0)
                continue;
            int status = 0;
            pid_t exited = waitpid(m->child, &status, WNOHANG);
            if (exited == m->child) {
                kill(-m->child, SIGKILL);
                cleanup_identity(m->child);
                m->child = 0;
                close(m->child_status_fd);
                m->child_status_fd = -1;
                failed = 1;
            } else if (exited < 0 || (!session_ready && now >= m->child_started &&
                                      now - m->child_started >= m->bootstrap_timeout)) {
                cp_log_printf("carplay_manager=usb_attempt_expired epoch=%u errno=%d\n", epoch,
                              exited < 0 ? errno : 0);
                failed = 1;
            }
        }
        if (!failed && session_ready && m->usb_network.tick) {
            int network = m->usb_network.tick(m->usb_network.context, epoch);
            if (network == CM_NETWORK_ENDED) {
                cancel_worker(m);
                count = 0;
                cm_native_state(m, epoch, CM_STOPPED);
                cm_native_state(m, epoch, CM_TEARDOWN_COMPLETE);
                break;
            }
            if (network != CM_NETWORK_RUNNING) {
                failed = 1;
            }
        }
        if (failed) {
            pthread_mutex_lock(&m->mutex);
            int stale = m->epoch != epoch;
            if (!stale)
                m->session_ready = 0;
            pthread_mutex_unlock(&m->mutex);
            if (stale) {
                failed = 0;
                continue;
            }
            cancel_worker(m);
            count = 0;
            if (session_ready) {
                cm_native_state(m, epoch, CM_STOPPED);
                cm_native_state(m, epoch, CM_ERROR);
                break;
            }
            if (m->attempts >= CM_ATTEMPT_LIMIT) {
                cm_native_state(m, epoch, CM_SETUP_FAILED);
                break;
            }
            m->retry_after = now + CM_RETRY_DELAY_MS;
            failed = 0;
        }
        pause_poll();
    }
    pthread_mutex_lock(&m->mutex);
    m->session_ready = 0;
    pthread_mutex_unlock(&m->mutex);
    cancel_worker(m);
    return failed ? 1 : 0;
}
