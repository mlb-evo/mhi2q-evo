/* Execute the QNX three-fd-map branch through a real host process. */
#ifndef CP_DNSSD_TEST_SPAWN_H
#define CP_DNSSD_TEST_SPAWN_H
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>
#define SPAWN_FDCLOSED (-1)
#define SPAWN_SETSIGDEF POSIX_SPAWN_SETSIGDEF
#define SPAWN_SETSIGMASK POSIX_SPAWN_SETSIGMASK
struct inheritance {
    unsigned long flags;
    sigset_t sigdefault, sigmask;
};
static inline pid_t cp_dnssd_test_spawn(const char *path, int count, const int *map,
                                        const struct inheritance *inherit, char *const *args,
                                        char *const *env) {
    assert(count == 3 && map[2] == 2);
    assert((map[0] == 0 || map[0] == SPAWN_FDCLOSED) && (map[1] == 1 || map[1] == SPAWN_FDCLOSED));
    assert(inherit->flags == (SPAWN_SETSIGDEF | SPAWN_SETSIGMASK));
    assert(sigismember(&inherit->sigdefault, SIGTERM) == 1 &&
           sigismember(&inherit->sigdefault, SIGINT) == 1 &&
           sigismember(&inherit->sigdefault, SIGPIPE) == 1 &&
           sigismember(&inherit->sigmask, SIGTERM) == 0);
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    assert(!posix_spawnattr_init(&attr) && !posix_spawn_file_actions_init(&actions));
    assert(!posix_spawnattr_setsigdefault(&attr, &inherit->sigdefault));
    assert(!posix_spawnattr_setsigmask(&attr, &inherit->sigmask));
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    assert(!posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK |
                                                POSIX_SPAWN_CLOEXEC_DEFAULT));
#else
    assert(!posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK));
#endif
    for (int fd = 0; fd < count; fd++) {
        if (map[fd] != SPAWN_FDCLOSED) {
            assert(!posix_spawn_file_actions_adddup2(&actions, map[fd], fd));
        }
    }
#ifndef POSIX_SPAWN_CLOEXEC_DEFAULT
    /* glibc: close every descriptor past the QNX fd map, as CLOEXEC_DEFAULT. */
    assert(!posix_spawn_file_actions_addclosefrom_np(&actions, count));
#endif
    pid_t pid = 0;
    int error = posix_spawn(&pid, path, &actions, &attr, args, env);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    if (error) {
        errno = error;
        return -1;
    }
    return pid;
}
#define CP_DNSSD_NATIVE_SPAWN cp_dnssd_test_spawn
#endif
