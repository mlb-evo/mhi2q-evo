#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "decoder_child.h"
#include "../../common/carplay_video/decoder_lifetime.h"
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
static int moved(int fd) {
    int copy = fcntl(fd, F_DUPFD, 4);
    if (copy >= 0 && fcntl(copy, F_SETFD, FD_CLOEXEC) < 0) {
        close(copy);
        return -1;
    }
    return copy;
}
int wdc_launch(struct wdc_child *c, const char *path, int logfd, unsigned seconds, uint64_t now,
               int *socket_fd) {
    int pair[2] = {-1, -1}, childfd = -1, logcopy = -1, rc = 0;
    char duration[32];
    char *args[7];
    char *env[] = {"PATH=/mnt/app/armle/usr/bin:/usr/bin:/bin",
                   "LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/"
                   "lib/dll:/mnt/app/armle/usr/lib",
                   NULL};
    if (socket_fd)
        *socket_fd = -1;
    if (!c)
        return 0;
    memset(c, 0, sizeof(*c));
    c->now = now;
    if (!path || path[0] != '/' || logfd < 0 ||
        (seconds != CP_DECODER_SERVICE_SECONDS && seconds < CP_DECODER_MIN_PROBE_SECONDS) ||
        seconds > CP_DECODER_MAX_PROBE_SECONDS || !socket_fd) {
        c->error = EINVAL;
        return 0;
    }
    snprintf(duration, sizeof(duration), "--seconds=%u", seconds);
    args[0] = (char *)path;
    args[1] = "--live";
    args[2] = "--stream-fd=3";
    args[3] = duration;
    args[4] = "--display";
    args[5] = "--no-overlay";
    args[6] = NULL;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair))
        goto fail;
    childfd = moved(pair[1]);
    logcopy = moved(logfd);
    if (childfd < 0 || logcopy < 0 || fcntl(pair[0], F_SETFD, FD_CLOEXEC) < 0)
        goto fail;
    close(pair[1]);
    pair[1] = -1;
#ifdef __QNXNTO__
    {
        const int map[4] = {-1, logcopy, logcopy, childfd};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        c->pid = spawn(path, 4, map, &inherit, args, env);
        if (c->pid < 0) {
            c->pid = 0;
            goto fail;
        }
    }
#else
    {
        posix_spawn_file_actions_t a;
        rc = posix_spawn_file_actions_init(&a);
        if (rc) {
            errno = rc;
            goto fail;
        }
        rc = posix_spawn_file_actions_addclose(&a, pair[0]);
        if (!rc)
            rc = posix_spawn_file_actions_adddup2(&a, logcopy, 1);
        if (!rc)
            rc = posix_spawn_file_actions_adddup2(&a, logcopy, 2);
        if (!rc)
            rc = posix_spawn_file_actions_adddup2(&a, childfd, 3);
        if (!rc)
            rc = posix_spawn_file_actions_addclose(&a, logcopy);
        if (!rc)
            rc = posix_spawn_file_actions_addclose(&a, childfd);
        if (!rc)
            rc = posix_spawn(&c->pid, path, &a, NULL, args, env);
        posix_spawn_file_actions_destroy(&a);
        if (rc) {
            c->pid = 0;
            errno = rc;
            goto fail;
        }
    }
#endif
    (void)rc;
    close(childfd);
    close(logcopy);
    *socket_fd = pair[0];
    return 1;
fail:
    c->error = errno;
    if (pair[0] >= 0)
        close(pair[0]);
    if (pair[1] >= 0)
        close(pair[1]);
    if (childfd >= 0)
        close(childfd);
    if (logcopy >= 0)
        close(logcopy);
    return 0;
}
int wdc_poll(struct wdc_child *c, uint64_t now) {
    pid_t got;
    if (!c)
        return -1;
    if (now < c->now) {
        c->error = EINVAL;
        return -1;
    }
    c->now = now;
    if (c->pid <= 0)
        return c->error ? -1 : 1;
    got = waitpid(c->pid, &c->status, WNOHANG);
    if (got == c->pid) {
        c->pid = 0;
        return 1;
    }
    if (got < 0) {
        if (errno == EINTR)
            return 0;
        c->error = errno;
        if (errno == ECHILD)
            c->pid = 0;
        return -1;
    }
    if (c->stopping && !c->killed && now - c->stop_at >= 1000) {
        if (kill(c->pid, SIGKILL) && errno != ESRCH) {
            c->error = errno;
            return -1;
        }
        c->killed = 1;
    }
    return 0;
}
void wdc_stop(struct wdc_child *c, uint64_t now) {
    if (!c || wdc_poll(c, now) != 0 || c->stopping)
        return;
    c->stopping = 1;
    c->stop_at = now;
    if (kill(c->pid, SIGTERM) && errno != ESRCH)
        c->error = errno;
}
