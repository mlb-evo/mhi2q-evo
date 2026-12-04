/* Transport-independent audio service process ownership; no media or DSI policy. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "audio_helper.h"
#include "../common/async_log.h"
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <process.h>
#endif
extern char **environ;
int wai_helper_start(struct wai_helper *h, const char *path, uint64_t generation, uint64_t now) {
    int pair[2], rc;
    const char *operation;
    char generation_text[32], ipc_fd[16];
    char *args[] = {(char *)path, ipc_fd, generation_text, NULL};
    if (h->pid > 0) {
        return !h->stopping;
    }
    if (!generation) {
        errno = EOVERFLOW;
        return 0;
    }
    if (!path) {
        errno = ENOENT;
        return 0;
    }
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, pair)) {
        return 0;
    }
    if (!wai_configure(pair[0], &operation) || !wai_configure(pair[1], &operation)) {
        int saved = errno;
        close(pair[0]);
        close(pair[1]);
        errno = saved;
        return 0;
    }
    h->generation = generation;
    snprintf(ipc_fd, sizeof(ipc_fd), "%d", WAI_CONTROL_FD);
    snprintf(generation_text, sizeof(generation_text), "%llu", (unsigned long long)h->generation);
#ifdef __QNXNTO__
    {
        int map[WAI_CHILD_FDS] = {-1, STDOUT_FILENO, STDERR_FILENO, pair[1]};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        h->pid = spawn(path, WAI_CHILD_FDS, map, &inherit, args, environ);
        rc = h->pid < 0 ? errno : 0;
    }
#else
    {
        posix_spawn_file_actions_t actions;
        rc = posix_spawn_file_actions_init(&actions);
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&actions, pair[1], WAI_CONTROL_FD);
            if (!rc && pair[0] != WAI_CONTROL_FD) {
                rc = posix_spawn_file_actions_addclose(&actions, pair[0]);
            }
            if (!rc && pair[1] != WAI_CONTROL_FD) {
                rc = posix_spawn_file_actions_addclose(&actions, pair[1]);
            }
            if (!rc) {
                rc = posix_spawn(&h->pid, path, &actions, NULL, args, environ);
            }
            posix_spawn_file_actions_destroy(&actions);
        }
    }
#endif
    close(pair[1]);
    if (rc) {
        close(pair[0]);
        h->pid = 0;
        errno = rc;
        cp_log_printf("audio_helper_start failed=1 operation=spawn errno=%d\n", rc);
        return 0;
    }
    h->fd = pair[0];
    h->report_at = now;
    h->heartbeat_at = 0;
    return 1;
}

void wai_helper_stop(struct wai_helper *h, uint64_t now) {
    if (h->pid > 0 && !h->stopping) {
        struct wai_message m;
        wai_init(&m, WAI_STOP, h->generation);
        (void)wai_send(h->fd, &m);
        close(h->fd);
        h->fd = -1;
        h->stopping = 1;
        h->kill_at = now + WAI_CLOSE_MS;
        kill(h->pid, SIGTERM);
    }
}
int wai_helper_poll(struct wai_helper *h, uint64_t now) {
    int status;
    pid_t done;
    if (h->pid <= 0) {
        return 0;
    }
    done = waitpid(h->pid, &status, WNOHANG);
    if (done == h->pid || (done < 0 && errno == ECHILD)) {
        if (h->fd >= 0) {
            close(h->fd);
        }
        memset(h, 0, sizeof(*h));
        h->fd = -1;
        return 1;
    }
    if (h->stopping && now >= h->kill_at) {
        kill(h->pid, SIGKILL);
    }
    return 0;
}
