#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "carplay_manager.h"
#include "usb/supervisor.h"
#include "unified_runtime.h"
#include "boot_file.h"
#include "../common/async_log.h"
#ifdef MSS_SESSION_EMBEDDED
#include "../mfi_sap_session_helper/mfi_sap_session_helper.h"
#include "../common/mfi/mfi_sap_session_protocol.h"
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static volatile sig_atomic_t interrupted;
static void signal_stop(int signo) {
    /* Signal handler remains async-signal-safe; normal code logs the signal. */
    interrupted = signo;
}
/* SI may close or redirect its child's stderr. Keep diagnostics in an owned
 * boot-local file, on fd 2 so workers inherit it through exec/descriptor cleanup. */
struct startup_log_failure {
    const char *operation;
    int error, before_valid, actual_valid;
    struct stat before, actual;
    off_t truncated_bytes;
};
static int logger_metadata_valid(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_uid == geteuid() &&
           cm_boot_file_links_match_profile(st->st_nlink) && (st->st_mode & 0777) == 0600;
}
static int open_startup_log(const char *path, int exclusive, struct startup_log_failure *failure) {
    int fd, exists = 0, error;
    memset(failure, 0, sizeof(*failure));
    if (!exclusive) {
        failure->operation = "lstat";
        exists = !lstat(path, &failure->before);
        failure->before_valid = exists;
        if (!exists && errno != ENOENT) {
            goto failed;
        }
        failure->operation = "before_metadata";
        errno = 0;
        if (exists && !logger_metadata_valid(&failure->before)) {
            goto failed;
        }
    }
    failure->operation = "open";
    fd = open(path, O_WRONLY | O_APPEND | O_NONBLOCK | (exists ? 0 : O_CREAT | O_EXCL), 0600);
    if (fd < 0) {
        goto failed;
    }
    failure->operation = "fstat";
    if (fstat(fd, &failure->actual)) {
        goto close_failed;
    }
    failure->actual_valid = 1;
    failure->operation = "opened_metadata";
    errno = 0;
    if (!logger_metadata_valid(&failure->actual)) {
        goto close_failed;
    }
    failure->operation = "opened_identity";
    if (exists && (failure->actual.st_dev != failure->before.st_dev ||
                   failure->actual.st_ino != failure->before.st_ino)) {
        goto close_failed;
    }
    if (exists && failure->actual.st_size > CM_LOG_LIMIT_BYTES) {
        failure->operation = "truncate";
        if (ftruncate(fd, 0) < 0) {
            goto close_failed;
        }
        failure->truncated_bytes = failure->actual.st_size;
    }
    if (fd != STDERR_FILENO) {
        failure->operation = "dup2";
        if (dup2(fd, STDERR_FILENO) < 0) {
            goto close_failed;
        }
        close(fd);
    }
    failure->operation = "fcntl_setfd";
    if (fcntl(STDERR_FILENO, F_SETFD, 0) < 0)
        goto failed;
    failure->operation = "async_start";
    if (cp_log_start(STDERR_FILENO, "carplay_manager") < 0) {
        goto failed;
    }
    return 0;
close_failed:
    error = errno;
    close(fd);
    errno = error;
failed:
    failure->error = errno;
    return -1;
}
static void log_startup_metadata(const char *stage, int valid, const struct stat *st) {
    if (valid) {
        cp_log_printf("carplay_manager=primary_log_metadata stage=%s mode=%lo uid=%lu links=%lu "
                      "dev=%llu ino=%llu euid=%lu\n",
                      stage, (unsigned long)st->st_mode, (unsigned long)st->st_uid,
                      (unsigned long)st->st_nlink, (unsigned long long)st->st_dev,
                      (unsigned long long)st->st_ino, (unsigned long)geteuid());
    }
}
static int start_logger(int worker) {
    struct startup_log_failure primary, fallback;
    char path[PATH_MAX];
    if (worker) {
        return cp_log_start(STDERR_FILENO, "carplay_manager");
    }
    if (!open_startup_log(CM_LOG_PATH, 0, &primary)) {
        if (primary.truncated_bytes) {
            cp_log_printf("carplay_manager=log_truncated previous_bytes=%lld limit_bytes=%ld\n",
                          (long long)primary.truncated_bytes, CM_LOG_LIMIT_BYTES);
        }
        return 0;
    }
    int length = snprintf(path, sizeof(path), "%s.%ld", CM_LOG_PATH, (long)getpid());
    if (length < 0 || (size_t)length >= sizeof(path) || open_startup_log(path, 1, &fallback)) {
        return -1;
    }
    cp_log_printf("carplay_manager=primary_log_failed operation=%s errno=%d fallback=%s\n",
                  primary.operation, primary.error, path);
    log_startup_metadata("before", primary.before_valid, &primary.before);
    log_startup_metadata("opened", primary.actual_valid, &primary.actual);
    return 0;
}
static int install_stop_handlers(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = signal_stop;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGTERM, &action, NULL) ||
        sigaction(SIGINT, &action, NULL)) {
        cp_log_printf("carplay_manager=signal_handler_failed errno=%d\n", errno);
        return 0;
    }
    return 1;
}
int cm_bind_session(struct cm_manager *m, const struct cp_session_descriptor *d) {
    if (!m || !cp_session_descriptor_valid(d) || d->pid != (uint32_t)getpid())
        return 0;
    pthread_mutex_lock(&m->mutex);
    int ok = m->session_bound ? cp_session_descriptor_same(&m->session, d)
                              : !m->initialized && !m->setup && !m->setup_seen && !m->child &&
                                    !m->stop && !m->cancel;
    if (ok && !m->session_bound) {
        m->session = *d;
        m->session_bound = 1;
    }
    pthread_mutex_unlock(&m->mutex);
    return ok;
}
uint64_t cm_now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000u + (unsigned)t.tv_nsec / 1000000u;
}
int main(int argc, char **argv) {
#ifdef MSS_SESSION_EMBEDDED
    if (argc == 2 && !strcmp(argv[1], MSS_WORKER_ARGUMENT))
        return mss_session_helper_entry(argc, argv);
#endif
    int diagnostic = argc == 3 && !strcmp(argv[1], "--usb-link-worker");
    int session_worker = argc == 5 && !strcmp(argv[1], "--usb-session-worker");
    if (start_logger(diagnostic || session_worker) < 0)
        return CM_EXIT_LOGGER_UNAVAILABLE;
    if (diagnostic || session_worker) {
        /* Drop descriptors inherited from firmware libraries in the parent.
         * Worker owns only stdio and its explicit status channel. */
        long maximum = sysconf(_SC_OPEN_MAX);
        if (maximum < 0) {
            cp_log_puts("carplay_manager=worker_descriptor_limit_failed");
            cp_log_stop();
            return 1;
        }
        long fd;
        for (fd = CM_WORKER_STATUS_FD + 1; fd < maximum; ++fd)
            close((int)fd);
        int result =
            diagnostic ? cm_usb_worker(argv[2]) : cm_usb_session_worker(argv[2], argv[3], argv[4]);
        cp_log_stop();
        return result;
    }
    cp_log_printf("carplay_manager=process_start pid=%ld argc=%d argv0=%s\n", (long)getpid(), argc,
                  argv[0]);
    if (argv[0][0] != '/' || (argc != 1 && !(argc >= 3 && !strcmp(argv[1], "--si-session")))) {
        cp_log_puts("carplay_manager=usage absolute_path_required no_arguments_for_SI_child");
        cp_log_stop();
        return 2;
    }
    struct cm_manager m;
    memset(&m, 0, sizeof(m));
    m.executable = argv[0];
    m.child_status_fd = -1;
    m.bootstrap_timeout = CM_SESSION_TIMEOUT_MS;
    pthread_mutex_init(&m.mutex, NULL);
    pthread_cond_init(&m.condition, NULL);
    int result = 1;
    result = cm_unified_run(&m, argc, argv, cm_usb_supervise, &interrupted, install_stop_handlers);
    /* Agent shutdown joins its callbacks before stack-owned manager is retired. */
    if (!m.native) {
        pthread_cond_destroy(&m.condition);
        pthread_mutex_destroy(&m.mutex);
    }
    cp_log_printf("carplay_manager=process_end pid=%ld status=%d signal=%d mono_ms=%llu\n",
                  (long)getpid(), result, (int)interrupted, (unsigned long long)cm_now_ms());
    cp_log_stop();
#ifdef __QNXNTO__
    /* Same process-exit rule as the standalone native DSI provider: its COMM
     * static destructors must not run after explicit shared Agent shutdown. */
    _exit(result);
#endif
    return result;
}
