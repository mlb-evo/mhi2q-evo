/* Host execution adapter for the production QNX fd-map branch. */
#include <spawn.h>
#include <fcntl.h>
#include <errno.h>
#include <assert.h>
#include <unistd.h>
#define SPAWN_FDCLOSED (-1)
#define SPAWN_SETGROUP 1
#define SPAWN_NEWPGROUP 0
struct inheritance {
    unsigned flags;
    pid_t pgroup;
};
static inline pid_t cm_test_native_spawn(const char *path, int count, const int *map,
                                         const struct inheritance *inherit, char *const *args,
                                         char *const *env) {
    assert(map[0] == SPAWN_FDCLOSED);
    if (count == 4) {
        assert(map[1] == SPAWN_FDCLOSED && map[2] == STDERR_FILENO && map[3] > 3);
        assert(inherit->flags == SPAWN_SETGROUP && inherit->pgroup == SPAWN_NEWPGROUP);
    } else {
        assert(count == 3 && inherit->flags == 0);
        assert((map[1] == SPAWN_FDCLOSED && map[2] == STDERR_FILENO) ||
               (map[1] >= 3 && map[2] == SPAWN_FDCLOSED));
    }
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    assert(!posix_spawn_file_actions_init(&actions));
    assert(!posix_spawnattr_init(&attributes));
    for (int i = 0; i < count; ++i) {
        if (map[i] == SPAWN_FDCLOSED) {
            if (fcntl(i, F_GETFD) >= 0)
                assert(!posix_spawn_file_actions_addclose(&actions, i));
        } else if (map[i] != i)
            assert(!posix_spawn_file_actions_adddup2(&actions, map[i], i));
    }
    if (inherit->flags & SPAWN_SETGROUP) {
        assert(!posix_spawnattr_setpgroup(&attributes, inherit->pgroup));
        assert(!posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP));
    }
    pid_t pid;
    int error = posix_spawn(&pid, path, &actions, &attributes, args, env);
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (error) {
        errno = error;
        return -1;
    }
    return pid;
}
#define CM_NATIVE_SPAWN cm_test_native_spawn

#define CM_IDENTITY_NATIVE_SPAWN cm_test_native_spawn
#define MFI_AUTH_JOB_NATIVE_SPAWN cm_test_native_spawn
