#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../../common/async_log.h"
#include "bluetooth_handoff_child.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
int bt_handoff_address_valid(const char *address) {
    unsigned i;
    if (!address || strlen(address) != BT_HANDOFF_ADDRESS_LENGTH)
        return 0;
    for (i = 0; i < BT_HANDOFF_ADDRESS_LENGTH; ++i) {
        if (i % 3 == 2) {
            if (address[i] != ':')
                return 0;
        } else if (!((address[i] >= '0' && address[i] <= '9') ||
                     (address[i] >= 'a' && address[i] <= 'f') ||
                     (address[i] >= 'A' && address[i] <= 'F')))
            return 0;
    }
    return 1;
}
void bt_handoff_child_init(struct bt_handoff_child *child) {
    memset(child, 0, sizeof(*child));
    child->input = -1;
}
int bt_handoff_child_start(struct bt_handoff_child *child, const char *helper, const char *config,
                           const char *address) {
    int pipes[2] = {-1, -1}, i;
    pid_t pid = 0;
    char *args[] = {(char *)helper, (char *)config, (char *)address, NULL};
    char *env[] = {"PATH=/mnt/app/armle/usr/bin:/usr/bin:/bin",
                   "LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/"
                   "lib/dll:/mnt/app/armle/usr/lib",
                   NULL};
    if (child->pid || !helper || helper[0] != '/' || !config || config[0] != '/' ||
        !bt_handoff_address_valid(address) || access(helper, X_OK) || access(config, R_OK))
        return 0;
    if (pipe(pipes))
        return 0;
    for (i = 0; i < 2; ++i) {
        if (pipes[i] < 3) {
            int moved = fcntl(pipes[i], F_DUPFD, 3);
            if (moved < 0)
                goto failed;
            close(pipes[i]);
            pipes[i] = moved;
        }
        if (fcntl(pipes[i], F_SETFD, FD_CLOEXEC) < 0)
            goto failed;
    }
#ifdef __QNXNTO__
    {
        /* The SI manager owns fd 2; inherited fd 1 may be /dev/null. The
         * helper's async logger uses stdout, so route it to the owned log. */
        const int map[3] = {pipes[0], STDERR_FILENO, STDERR_FILENO};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        pid = spawn(helper, 3, map, &inherit, args, env);
        if (pid < 0)
            goto failed;
    }
#else
    {
        posix_spawn_file_actions_t actions;
        int rc = posix_spawn_file_actions_init(&actions);
        if (rc)
            goto failed;
        rc = posix_spawn_file_actions_adddup2(&actions, pipes[0], STDIN_FILENO);
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&actions, STDERR_FILENO, STDOUT_FILENO);
        }
        if (!rc) {
            rc = posix_spawn_file_actions_addclose(&actions, pipes[0]);
        }
        if (!rc)
            rc = posix_spawn_file_actions_addclose(&actions, pipes[1]);
        if (!rc)
            rc = posix_spawn(&pid, helper, &actions, NULL, args, env);
        posix_spawn_file_actions_destroy(&actions);
        if (rc)
            goto failed;
    }
#endif
    close(pipes[0]);
    child->input = pipes[1];
    child->pid = pid;
    child->stop_at = 0;
    cp_log_puts("bluetooth_handoff=requested action=child_started app_ready_gate=0");
    return 1;
failed:
    if (pipes[0] >= 0)
        close(pipes[0]);
    if (pipes[1] >= 0)
        close(pipes[1]);
    return 0;
}
void bt_handoff_child_release(struct bt_handoff_child *child, uint64_t now) {
    if (child->input >= 0) {
        close(child->input);
        child->input = -1;
        child->stop_at = now + BT_HANDOFF_CHILD_STOP_TIMEOUT_MS;
        cp_log_puts("bluetooth_handoff=release reason=session_end");
    }
}
void bt_handoff_child_poll(struct bt_handoff_child *child, uint64_t now) {
    int status;
    pid_t got;
    if (!child->pid)
        return;
    got = waitpid(child->pid, &status, WNOHANG);
    if (got == child->pid || (got < 0 && errno == ECHILD)) {
        if (got > 0)
            cp_log_printf("bluetooth_handoff=child_exit code=%d signal=%d\n",
                          WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                          WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        if (child->input >= 0)
            close(child->input);
        bt_handoff_child_init(child);
    } else if (child->stop_at && now >= child->stop_at) {
        kill(child->pid, SIGKILL);
        child->stop_at = 0;
        cp_log_puts("bluetooth_handoff=failed reason=restore_timeout child_killed=1");
    }
}
void bt_handoff_child_finish(struct bt_handoff_child *child) {
    unsigned i;
    bt_handoff_child_release(child, 0);
    for (i = 0; child->pid && i < BT_HANDOFF_CHILD_STOP_TIMEOUT_MS / 100; ++i) {
        struct timespec delay = {0, 100000000};
        bt_handoff_child_poll(child, 0);
        if (child->pid)
            nanosleep(&delay, NULL);
    }
    if (child->pid) {
        int status;
        cp_log_puts("bluetooth_handoff=failed reason=shutdown_timeout child_killed=1");
        kill(child->pid, SIGKILL);
        while (waitpid(child->pid, &status, 0) < 0 && errno == EINTR) {
        }
        bt_handoff_child_init(child);
    }
}
