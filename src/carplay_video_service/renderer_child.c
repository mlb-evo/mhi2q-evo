#include "renderer_child.h"
#include "../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

void vs_renderer_init(VSRendererChild *r) {
    memset(r, 0, sizeof(*r));
}

int vs_renderer_running(const VSRendererChild *r) {
    return r->pid > 0;
}

static void schedule_retry(VSRendererChild *r, double now) {
    double delay = VS_RENDERER_RETRY_FIRST_SECONDS;
    for (unsigned i = 0; i < r->failures && delay < VS_RENDERER_RETRY_MAX_SECONDS; ++i) {
        delay *= 2;
    }
    if (delay > VS_RENDERER_RETRY_MAX_SECONDS) {
        delay = VS_RENDERER_RETRY_MAX_SECONDS;
    }
    ++r->failures;
    r->retry_at = now + delay;
}

static pid_t spawn_renderer(const char *path) {
    posix_spawn_file_actions_t actions;
    pid_t pid = -1;
    int log = open(VS_RENDERER_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    int input = open("/dev/null", O_RDONLY);
    if (log < 0 || input < 0 || posix_spawn_file_actions_init(&actions)) {
        if (log >= 0) {
            close(log);
        }
        if (input >= 0) {
            close(input);
        }
        return -1;
    }
    int error = posix_spawn_file_actions_adddup2(&actions, input, STDIN_FILENO);
    error |= posix_spawn_file_actions_adddup2(&actions, log, STDOUT_FILENO);
    error |= posix_spawn_file_actions_adddup2(&actions, log, STDERR_FILENO);
    error |= posix_spawn_file_actions_addclose(&actions, log);
    error |= posix_spawn_file_actions_addclose(&actions, input);
    char *argv[] = {(char *)VS_RENDERER_NAME, NULL};
    if (!error) {
        error = posix_spawn(&pid, path, &actions, NULL, argv, environ);
    }
    posix_spawn_file_actions_destroy(&actions);
    close(log);
    close(input);
    if (error) {
        errno = error;
        return -1;
    }
    return pid;
}

static void reap(VSRendererChild *r, double now) {
    int status = 0;
    pid_t done = waitpid(r->pid, &status, WNOHANG);
    if (done != r->pid) {
        return;
    }
    cp_log_printf("VS renderer-exit pid=%ld status=%d ran-seconds=%.1f stopping=%d\n", (long)r->pid,
                  status, now - r->started, r->terminate_at != 0);
    if (now - r->started > VS_RENDERER_STABLE_SECONDS) {
        r->failures = 0;
    }
    r->pid = 0;
    if (!r->terminate_at) {
        schedule_retry(r, now);
    }
    r->terminate_at = 0;
}

void vs_renderer_tick(VSRendererChild *r, const char *directory, int allowed, double now) {
    if (r->pid > 0) {
        reap(r, now);
    }
    if (r->pid > 0) {
        if (!allowed && !r->terminate_at) {
            cp_log_printf("VS renderer-stop pid=%ld\n", (long)r->pid);
            kill(r->pid, SIGTERM);
            r->terminate_at = now + VS_RENDERER_TERM_GRACE_SECONDS;
        } else if (r->terminate_at && now >= r->terminate_at) {
            kill(r->pid, SIGKILL);
            r->terminate_at = now + VS_RENDERER_TERM_GRACE_SECONDS;
        }
        return;
    }
    if (!allowed || now < r->retry_at) {
        return;
    }
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s", directory, VS_RENDERER_NAME) >= (int)sizeof(path)) {
        return;
    }
    if (access(path, X_OK) != 0) {
        if (!r->missing_logged) {
            cp_log_printf("VS renderer-missing path=%s errno=%d\n", path, errno);
        }
        r->missing_logged = 1;
        r->retry_at = now + VS_RENDERER_RETRY_MAX_SECONDS;
        return;
    }
    r->missing_logged = 0;
    r->pid = spawn_renderer(path);
    if (r->pid < 0) {
        cp_log_printf("VS renderer-spawn-failed path=%s errno=%d\n", path, errno);
        r->pid = 0;
        schedule_retry(r, now);
        return;
    }
    r->started = now;
    r->terminate_at = 0;
    cp_log_printf("VS renderer-start pid=%ld failures=%u\n", (long)r->pid, r->failures);
}
