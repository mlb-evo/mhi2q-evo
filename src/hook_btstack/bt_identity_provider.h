/* Included by the wireless runtime, called only in its deferred worker. */
#include "../common/iap2/iap2_identity.h"
static unsigned char bw_live_identity[IAP2_ID_SOURCE_MAX_BYTES];
static size_t bw_live_identity_size;
static int bt_wireless_runtime_prepare_identity(void) {
    char helper[96], output[96], log[96];
    char *args[] = {helper, (char *)"--name-from-config", output, NULL};
    extern char **environ;
    char *environment[129];
    size_t environment_count = 0, environment_bytes = 0, entry;
    unsigned char source[IAP2_ID_SOURCE_MAX_BYTES];
    struct timespec delay = {0, 100000000};
    pid_t pid = -1;
    int fd, success = 0, status;
    unsigned i;
    size_t n;
    /* Preserve config overrides but do not preload hooks into the helper. */
    for (entry = 0; environ[entry]; ++entry) {
        if (!strncmp(environ[entry], "LD_PRELOAD=", 11) ||
            !strncmp(environ[entry], "BT_LOADER_", 10)) {
            continue;
        }
        environment_bytes += strlen(environ[entry]) + 1u;
        if (environment_count == 128 || environment_bytes > 16384) {
            return 0;
        }
        environment[environment_count++] = environ[entry];
    }
    environment[environment_count] = NULL;
    snprintf(helper, sizeof(helper), "/tmp/wcp-id-helper-%ld-%llu", (long)getpid(),
             (unsigned long long)rf_generation);
    snprintf(output, sizeof(output), "/tmp/wcp-id-source-%ld-%llu", (long)getpid(),
             (unsigned long long)rf_generation);
    snprintf(log, sizeof(log), "/tmp/wcp-id-log-%ld-%llu", (long)getpid(),
             (unsigned long long)rf_generation);
    if (!bt_wireless_runtime_write_new(helper, bw_identity_provider_image,
                                       sizeof(bw_identity_provider_image), 0700)) {
        return 0;
    }
    fd = open(log, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        unlink(helper);
        return 0;
    }
    if (fd < 3) {
        int moved = fcntl(fd, F_DUPFD, 3);
        close(fd);
        fd = moved;
        if (fd < 0) {
            unlink(helper);
            return 0;
        }
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        close(fd);
        unlink(helper);
        return 0;
    }
#ifdef __QNXNTO__
    {
        const int map[3] = {-1, fd, fd};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        pid = spawn(helper, 3, map, &inherit, args, environment);
    }
#else
    {
        posix_spawn_file_actions_t a;
        int rc = posix_spawn_file_actions_init(&a);
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&a, fd, 1);
            if (!rc) {
                rc = posix_spawn_file_actions_adddup2(&a, fd, 2);
            }
            if (!rc) {
                rc = posix_spawn(&pid, helper, &a, NULL, args, environment);
            }
            posix_spawn_file_actions_destroy(&a);
        }
        if (rc) {
            pid = -1;
        }
    }
#endif
    close(fd);
    if (pid <= 0) {
        unlink(helper);
        return 0;
    }
    /* Native alarm 20s; parent timeout 25s. No SDK lock is held. */
    for (i = 0; i < 250; ++i) {
        pid_t got = waitpid(pid, &status, WNOHANG);
        if (got == pid) {
            success = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            break;
        }
        if (got < 0 && errno != EINTR) {
            break;
        }
        nanosleep(&delay, NULL);
    }
    if (i == 250) {
        kill(pid, SIGKILL);
        bt_wireless_runtime_reap((void *)(intptr_t)pid);
    }
    unlink(helper);
    if (!success) {
        return 0;
    }
    success = bt_wireless_runtime_read_small(output, source, sizeof(source), &n);
    unlink(output);
    if (success) {
        bw_live_identity_size =
            iap2_identity_merge(source, n, bw_identity_profile, sizeof(bw_identity_profile),
                                bw_live_identity, sizeof(bw_live_identity));
        success = bw_live_identity_size != 0;
    }
    memset(source, 0, sizeof(source));
    return success;
}
