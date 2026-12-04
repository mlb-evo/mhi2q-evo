#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#define CP_DNSSD_NATIVE_SPAWN spawn
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "runtime.h"
#include "../../common/async_log.h"
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
int cp_dnssd_txt(unsigned char *out, size_t capacity, uint16_t *used, const char *key,
                 const char *value) {
    if (!out || !used || !key || !value || strchr(key, '=')) {
        return 0;
    }
    size_t k = strlen(key), v = strlen(value), n = k + 1 + v;
    if (!k || n > CP_DNSSD_TXT_ITEM_MAX || *used > capacity || n + 1 > capacity - *used ||
        n + 1 > UINT16_MAX - (size_t)*used) {
        return 0;
    }
    out[(*used)++] = (unsigned char)n;
    memcpy(out + *used, key, k);
    *used += (uint16_t)k;
    out[(*used)++] = '=';
    memcpy(out + *used, value, v);
    *used += (uint16_t)v;
    return 1;
}
static int failed(struct cp_dnssd_client *c, const char *stage, int error) {
    c->error = error ? error : EIO;
    cp_log_printf("dnssd=failed stage=%s error=%d\n", stage, c->error);
    return 0;
}
void cp_dnssd_disconnect(struct cp_dnssd_client *c) {
    if (c->service_ref) {
        c->api.deallocate(c->service_ref);
    }
    if (c->address_ref) {
        c->api.deallocate(c->address_ref);
    }
    c->address_ref = c->service_ref = NULL;
    c->record = NULL;
    c->address_ready = c->published = 0;
}
void cp_dnssd_unload(struct cp_dnssd_client *c) {
    cp_dnssd_disconnect(c);
    if (c->library) {
        dlclose(c->library);
    }
    memset(c, 0, sizeof(*c));
}
int cp_dnssd_load(struct cp_dnssd_client *c, const char *library, unsigned browse) {
    if (c->library || !library || !*library) {
        errno = EINVAL;
        return 0;
    }
    c->library = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!c->library) {
        cp_log_printf("dnssd=library_failed error=%s\n", dlerror());
        goto fail;
    }
#define LOAD(member, symbol)                                                                       \
    do {                                                                                           \
        *(void **)(&c->api.member) = dlsym(c->library, symbol);                                    \
        if (!c->api.member) {                                                                      \
            cp_log_printf("dnssd=missing_symbol name=%s\n", symbol);                               \
            goto fail;                                                                             \
        }                                                                                          \
    } while (0)
    if (browse) {
        LOAD(browse, "DNSServiceBrowse");
        LOAD(resolve, "DNSServiceResolve");
        LOAD(address, "DNSServiceGetAddrInfo");
    }
    LOAD(connect, "DNSServiceCreateConnection");
    LOAD(record, "DNSServiceRegisterRecord");
    LOAD(service, "DNSServiceRegister");
    LOAD(socket_fd, "DNSServiceRefSockFD");
    LOAD(process, "DNSServiceProcessResult");
    LOAD(deallocate, "DNSServiceRefDeallocate");
#undef LOAD
    return 1;
fail:
    cp_dnssd_unload(c);
    errno = ENOSYS;
    return 0;
}
int cp_dnssd_private_fd(const struct cp_dnssd_api *api, DNSServiceRef ref) {
    int fd = api->socket_fd(ref);
    if (fd < 0) {
        return 0;
    }
    int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) >= 0;
}
int cp_dnssd_connect(struct cp_dnssd_client *c) {
    if (c->address_ref) {
        return 1;
    }
    int error = c->api.connect(&c->address_ref);
    if (error) {
        c->address_ref = NULL; /* API output is undefined on error. */
        cp_log_printf("dnssd=connect_failed error=%d\n", error);
        return 0;
    }
    if (!cp_dnssd_private_fd(&c->api, c->address_ref)) {
        c->api.deallocate(c->address_ref);
        c->address_ref = NULL;
        return -1;
    }
    return 1;
}
static void record_reply(DNSServiceRef ref, DNSRecordRef record, DNSServiceFlags flags,
                         DNSServiceErrorType error, void *context) {
    struct cp_dnssd_client *c = context;
    (void)ref;
    (void)record;
    (void)flags;
    if (error) {
        failed(c, "address_callback", error);
    } else {
        c->address_ready = 1;
    }
}
static void service_reply(DNSServiceRef ref, DNSServiceFlags flags, DNSServiceErrorType error,
                          const char *name, const char *type, const char *domain, void *context) {
    struct cp_dnssd_client *c = context;
    (void)ref;
    (void)flags;
    (void)name;
    (void)type;
    (void)domain;
    if (error) {
        failed(c, "service_callback", error);
    } else {
        c->published = 1;
    }
}
int cp_dnssd_register_address(struct cp_dnssd_client *c, uint32_t index, const char *host,
                              uint16_t type, const void *address, uint16_t bytes, uint32_t ttl) {
    if (c->record) {
        return 1;
    }
    int error = c->api.record(c->address_ref, &c->record, CP_DNSSD_UNIQUE, index, host, type,
                              CP_DNSSD_DNS_CLASS_IN, bytes, address, ttl, record_reply, c);
    if (error) {
        c->record = NULL;
        return failed(c, "record", error);
    }
    return 1;
}
int cp_dnssd_register_service(struct cp_dnssd_client *c, uint32_t index, const char *instance,
                              const char *type, const char *domain, const char *host, unsigned port,
                              const unsigned char *txt, uint16_t size) {
    if (c->service_ref) {
        return 1;
    }
    if (!c->address_ready || !port || port > UINT16_MAX) {
        return failed(c, "service_state", EINVAL);
    }
    int error = c->api.service(&c->service_ref, CP_DNSSD_NO_AUTO_RENAME, index, instance, type,
                               domain, host, htons((uint16_t)port), size, txt, service_reply, c);
    if (error) {
        c->service_ref = NULL;
        return failed(c, "service", error);
    }
    if (!cp_dnssd_private_fd(&c->api, c->service_ref)) {
        return failed(c, "service_fd", errno);
    }
    return 1;
}
int cp_dnssd_select(struct cp_dnssd_client *c, fd_set *readers, int *max_fd) {
    DNSServiceRef refs[] = {c->address_ref, c->service_ref};
    for (unsigned i = 0; i < sizeof(refs) / sizeof(refs[0]); i++) {
        if (!refs[i]) {
            continue;
        }
        int fd = c->api.socket_fd(refs[i]);
        if (fd < 0 || fd >= FD_SETSIZE) {
            return failed(c, "select_fd", EINVAL);
        }
        FD_SET(fd, readers);
        if (fd > *max_fd) {
            *max_fd = fd;
        }
    }
    return 1;
}
int cp_dnssd_process(struct cp_dnssd_client *c, const fd_set *ready) {
    DNSServiceRef refs[] = {c->address_ref, c->service_ref};
    for (unsigned i = 0; i < sizeof(refs) / sizeof(refs[0]) && !c->error; i++) {
        if (!refs[i]) {
            continue;
        }
        int fd = c->api.socket_fd(refs[i]);
        if (fd < 0 || (ready && fd >= FD_SETSIZE)) {
            return failed(c, "process_fd", EINVAL);
        }
        if (ready) {
            if (!FD_ISSET(fd, ready)) {
                continue;
            }
        } else {
            struct pollfd p = {fd, POLLIN, 0};
            int n = poll(&p, 1, 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return failed(c, "poll", errno);
            }
            if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                return failed(c, "poll_peer", EPIPE);
            }
            if (!(p.revents & POLLIN)) {
                continue;
            }
        }
        int error = c->api.process(refs[i]);
        if (error) {
            return failed(c, "process", error);
        }
    }
    return !c->error;
}
int cp_dnssd_daemon_ready(const char *path, unsigned wait_ms) {
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    if (!path || strlen(path) >= sizeof(a.sun_path) || wait_ms > INT_MAX) {
        return 0;
    }
    strcpy(a.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return 0;
    }
    int f = fcntl(fd, F_GETFL);
    int okay =
        f >= 0 && fcntl(fd, F_SETFL, f | O_NONBLOCK) >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0;
    if (okay) {
        okay = !connect(fd, (struct sockaddr *)&a, sizeof(a));
        if (!okay && errno == EINPROGRESS) {
            struct pollfd p = {fd, POLLOUT, 0};
            int error = 0;
            socklen_t size = sizeof(error);
            okay = poll(&p, 1, (int)wait_ms) > 0 && (p.revents & POLLOUT) &&
                   !getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) && !error;
        }
    }
    close(fd);
    return okay;
}
int cp_dnssd_daemon_live(const char *pidfile) {
    long pid = 0;
    FILE *file = fopen(pidfile, "r");
    if (!file) {
        return 0;
    }
    if (fscanf(file, "%ld", &pid) != 1) {
        pid = 0;
    }
    fclose(file);
    return pid > 1 && pid <= INT_MAX && (!kill((pid_t)pid, 0) || errno == EPERM);
}
int cp_dnssd_daemon_start(struct cp_dnssd_daemon *d, const struct cp_dnssd_paths *paths) {
    if (d->stopping) {
        return 0;
    }
    if (d->child || cp_dnssd_daemon_live(paths->pidfile)) {
        return 1;
    }
    /* Preserve the native wireless startup contract. The HU shell utility
     * restriction does not replace directory preparation through libc here. */
    if (mkdir(paths->runtime, CP_DNSSD_RUNTIME_MODE) < 0 && errno != EEXIST) {
        cp_log_printf("dnssd=runtime_create_failed errno=%d\n", errno);
        return 0;
    }
    struct stat st;
    int checked = lstat(paths->runtime, &st);
    if (checked < 0 || !S_ISDIR(st.st_mode)) {
        if (!checked) {
            errno = ENOTDIR;
        }
        cp_log_printf("dnssd=runtime_unavailable errno=%d\n", errno);
        return 0;
    }
    if (chmod(paths->runtime, CP_DNSSD_RUNTIME_MODE) < 0) {
        cp_log_printf("dnssd=runtime_mode_failed errno=%d\n", errno);
        return 0;
    }
    char *args[] = {(char *)paths->daemon, (char *)"-f", NULL};
    char *env[] = {(char *)"PATH=/bin:/usr/bin:/sbin:/usr/sbin",
                   (char *)"LD_LIBRARY_PATH=/mnt/app/armle/usr/lib:/mnt/app/armle/lib:/eso/lib",
                   NULL};
    sigset_t defaults, mask;
    sigemptyset(&defaults);
    sigemptyset(&mask);
    sigaddset(&defaults, SIGTERM);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGPIPE);
    pid_t pid = 0;
    int error = 0;
#ifdef CP_DNSSD_NATIVE_SPAWN
    int map[STDERR_FILENO + 1];
    for (unsigned fd = 0; fd < sizeof(map) / sizeof(map[0]); fd++) {
        map[fd] = fcntl((int)fd, F_GETFD) < 0 ? SPAWN_FDCLOSED : (int)fd;
    }
    struct inheritance inherit;
    memset(&inherit, 0, sizeof(inherit));
    inherit.flags = SPAWN_SETSIGDEF | SPAWN_SETSIGMASK;
    inherit.sigdefault = defaults;
    inherit.sigmask = mask;
    pid = CP_DNSSD_NATIVE_SPAWN(paths->daemon, sizeof(map) / sizeof(map[0]), map, &inherit, args,
                                env);
    if (pid < 0) {
        error = errno;
    }
#else
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    error = posix_spawnattr_init(&attr);
    if (error) {
        goto failed;
    }
    error = posix_spawn_file_actions_init(&actions);
    if (error) {
        posix_spawnattr_destroy(&attr);
        goto failed;
    }
    error = posix_spawnattr_setsigdefault(&attr, &defaults);
    if (!error) {
        error = posix_spawnattr_setsigmask(&attr, &mask);
    }
    short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    /* Darwin can close every non-inherited fd atomically; avoid enumerating
     * descriptors that another thread could close before spawn. */
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
    for (int fd = STDIN_FILENO; !error && fd <= STDERR_FILENO; fd++) {
        if (fcntl(fd, F_GETFD) >= 0) {
            error = posix_spawn_file_actions_adddup2(&actions, fd, fd);
        }
    }
#else
    long limit = sysconf(_SC_OPEN_MAX);
    if (limit < 0 || limit > INT_MAX) {
        error = EINVAL;
    }
    for (int fd = STDERR_FILENO + 1; !error && fd < limit; fd++) {
        if (fcntl(fd, F_GETFD) >= 0) {
            error = posix_spawn_file_actions_addclose(&actions, fd);
        }
    }
#endif
    if (!error) {
        error = posix_spawnattr_setflags(&attr, flags);
    }
    if (!error) {
        error = posix_spawn(&pid, paths->daemon, &actions, &attr, args, env);
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
#endif
    if (error) {
        goto failed;
    }
    d->child = pid;
    cp_log_printf("dnssd=daemon_started pid=%ld owned=1\n", (long)pid);
    return 1;
failed:
    cp_log_printf("dnssd=daemon_start_failed error=%d\n", error);
    return 0;
}
void cp_dnssd_daemon_stop(struct cp_dnssd_daemon *d, uint64_t now, unsigned grace) {
    if (!d->child || d->stopping) {
        return;
    }
    d->stopping = 1;
    d->stop_deadline = now + grace;
    if (kill(d->child, SIGTERM) < 0 && errno != ESRCH) {
        cp_log_printf("dnssd=stop_failed operation=SIGTERM errno=%d\n", errno);
    }
}
int cp_dnssd_daemon_reap(struct cp_dnssd_daemon *d, uint64_t now) {
    if (!d->child) {
        return 1;
    }
    int status = 0;
    pid_t pid = waitpid(d->child, &status, WNOHANG);
    if (pid == d->child || (pid < 0 && errno == ECHILD)) {
        cp_log_printf("dnssd=daemon_reaped status=%d\n", status);
        memset(d, 0, sizeof(*d));
        return 1;
    }
    if (d->stopping && !d->kill_sent && now >= d->stop_deadline) {
        if (kill(d->child, SIGKILL) < 0 && errno != ESRCH) {
            cp_log_printf("dnssd=stop_failed operation=SIGKILL errno=%d\n", errno);
        } else {
            d->kill_sent = 1;
        }
    }
    return 0;
}
int cp_dnssd_daemon_finish(struct cp_dnssd_daemon *d, unsigned grace) {
    cp_dnssd_daemon_stop(d, 0, grace);
    unsigned steps = grace / CP_DNSSD_WAIT_STEP_MS + (grace % CP_DNSSD_WAIT_STEP_MS != 0);
    for (unsigned i = 0; i <= steps + CP_DNSSD_POST_KILL_STEPS; i++) {
        if (cp_dnssd_daemon_reap(d, (uint64_t)i * CP_DNSSD_WAIT_STEP_MS)) {
            return 1;
        }
        struct timespec delay = {0, CP_DNSSD_WAIT_STEP_MS * 1000000L};
        while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {
        }
    }
    cp_log_puts("dnssd=daemon_cleanup_pending");
    return 0;
}
