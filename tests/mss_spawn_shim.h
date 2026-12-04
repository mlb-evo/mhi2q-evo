/* Real host spawn adapter for the production QNX four-fd map branch. */
#include <spawn.h>
#include <fcntl.h>
#include <errno.h>
#include <assert.h>
#include <unistd.h>
#define SPAWN_FDCLOSED (-1)
struct inheritance {
    unsigned flags;
};
static inline pid_t mss_test_spawn(const char *path, int count, const int *map,
                                   const struct inheritance *inherit, char *const *args,
                                   char *const *env) {
    assert(count == 4 && map[0] == SPAWN_FDCLOSED && map[1] == SPAWN_FDCLOSED);
    assert(map[2] == 2 && map[3] > 3 && inherit->flags == 0);
    posix_spawn_file_actions_t actions;
    assert(!posix_spawn_file_actions_init(&actions));
    for (int fd = 0; fd < 2; ++fd)
        if (fcntl(fd, F_GETFD) >= 0)
            assert(!posix_spawn_file_actions_addclose(&actions, fd));
    assert(!posix_spawn_file_actions_adddup2(&actions, map[3], 3));
    pid_t pid;
    int error = posix_spawn(&pid, path, &actions, NULL, args, env);
    posix_spawn_file_actions_destroy(&actions);
    if (error) {
        errno = error;
        return -1;
    }
    return pid;
}
#define MSS_NATIVE_SPAWN mss_test_spawn
