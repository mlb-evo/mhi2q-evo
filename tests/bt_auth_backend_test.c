#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static uint64_t bt_rfcomm_now_ms(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#include <fcntl.h>
#include <spawn.h>
static int fail_pipe, fail_init;
static int test_pipe(int *fds) {
    if (fail_pipe) {
        errno = EMFILE;
        return -1;
    }
    return pipe(fds);
}
#ifdef BT_AUTH_MAP_TEST
struct inheritance {
    unsigned long flags;
};
static pid_t mapped_spawn(const char *path, int count, const int *map,
                          const struct inheritance *inherit, char *const *argv, char *const *env) {
    posix_spawn_file_actions_t actions;
    pid_t pid;
    int rc, fd;
    assert(count == 3 && map[0] == -1 && map[1] >= 3 && map[2] == -1 && !inherit->flags);
    assert(fcntl(map[1], F_GETFD) & FD_CLOEXEC);
    if (fail_init) {
        errno = EBADF;
        return -1;
    }
    assert(!posix_spawn_file_actions_init(&actions));
    assert(!posix_spawn_file_actions_adddup2(&actions, map[1], 1));
    for (fd = 0; fd < 256; fd++)
        if (fd != 1 && fcntl(fd, F_GETFD) >= 0)
            assert(!posix_spawn_file_actions_addclose(&actions, fd));
    rc = posix_spawn(&pid, path, &actions, NULL, argv, env);
    posix_spawn_file_actions_destroy(&actions);
    if (rc) {
        errno = rc;
        return -1;
    }
    return pid;
}
#define AB_NATIVE_SPAWN mapped_spawn
#define EXPECT_SPAWN_STAGE "spawn_fd_map"
#else
#define EXPECT_SPAWN_STAGE "posix_spawn"
static int test_init(posix_spawn_file_actions_t *a) {
    return fail_init ? EINVAL : posix_spawn_file_actions_init(a);
}
#define posix_spawn_file_actions_init test_init
#endif
#define pipe test_pipe
#include "../src/hook_btstack/bt_auth_backend.h"
#undef pipe
#undef posix_spawn_file_actions_init
static int finish(void) {
    int result = 0;
    unsigned i;
    struct timespec delay = {0, 10000000};
    for (i = 0; i < 500 && !result; i++) {
        result = bt_auth_backend_poll();
        nanosleep(&delay, NULL);
    }
    assert(result && !ab_pid && ab_fd < 0);
    return result;
}
int main(void) {
    unsigned char challenge[20] = {0};
    assert(!strcmp(ab_api,
#ifdef BT_AUTH_MAP_TEST
                   "qnx_fd_map"
#else
                   "posix_host"
#endif
                   ));
    assert(bt_auth_backend_prepare());
    assert(!bt_auth_backend_prepare()); /* Existing file is never overwritten. */
    fail_pipe = 1;
    assert(!bt_auth_backend_start(1, challenge));
    assert(!strcmp(ab_stage, "pipe") && ab_errno == EMFILE && !ab_child_started && !ab_pid);
    fail_pipe = 0;
    fail_init = 1;
    assert(!bt_auth_backend_start(1, challenge));
#ifdef BT_AUTH_MAP_TEST
    assert(!strcmp(ab_stage, "spawn_fd_map") && ab_errno == EBADF && !ab_child_started && !ab_pid);
#else
    assert(!strcmp(ab_stage, "actions_init") && ab_errno == EINVAL && !ab_child_started && !ab_pid);
#endif
    fail_init = 0;
    {
        char path[sizeof(ab_path)];
        strcpy(path, ab_path);
        strcpy(ab_path, "/nonexistent/mfi-test");
        assert(!bt_auth_backend_start(1, challenge));
        assert(!strcmp(ab_stage, EXPECT_SPAWN_STAGE) && ab_errno == ENOENT && !ab_child_started);
        strcpy(ab_path, path);
    }
    {
        pid_t child = fork();
        int status;
        assert(child >= 0);
        if (!child) {
            close(0);
            close(1);
            close(2);
            assert(bt_auth_backend_start(1, challenge));
            assert(finish() == 1);
            _exit(0);
        }
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
               WEXITSTATUS(status) == 0);
    }
    assert(bt_auth_backend_start(1, challenge));
    assert(!bt_auth_backend_start(1, challenge));
    assert(finish() == 1);
    assert(ab_used == 11 && !memcmp(ab_bytes + 8, "abc", 3));
    assert(bt_auth_backend_start(2, challenge));
    assert(finish() == 1 && ab_used == 136);
    challenge[0] = 1;
    assert(bt_auth_backend_start(2, challenge));
    assert(finish() == -1);
    assert(!strcmp(ab_stage, "output_frame"));
    challenge[0] = 2;
    assert(bt_auth_backend_start(2, challenge));
    assert(finish() == -1 && WEXITSTATUS(ab_status) == 77);
    challenge[0] = 3;
    assert(bt_auth_backend_start(2, challenge));
    ab_started = bt_rfcomm_now_ms() - 38000;
    assert(finish() == -1);
    assert(!strcmp(ab_stage, "deadline") && ab_errno == ETIMEDOUT);
    assert(!unlink(ab_path));
    return 0;
}
