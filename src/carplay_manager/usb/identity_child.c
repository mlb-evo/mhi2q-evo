#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "iap2_identity.h"
#include "../boot_file.h"
#include "../carplay_manager.h"
#include "../private_data.h"
#include "../../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__QNXNTO__) && !defined(CM_IDENTITY_NATIVE_SPAWN)
#define CM_IDENTITY_NATIVE_SPAWN spawn
#endif
extern char **environ;
int cm_usb_identity_child(const char *helper, unsigned char *out, unsigned capacity,
                          volatile sig_atomic_t *stopping) {
    char path[CM_IDENTITY_PATH_BYTES];
    pid_t pid = 0;
    struct stat before, after;
    unsigned char source[IAP2_ID_SOURCE_MAX_BYTES + 1];
    unsigned used = 0;
    int status = 0, result = 0, fd = -1, started = 0;
    snprintf(path, sizeof(path), CM_IDENTITY_TEMP_FORMAT, (long)getpid());
    if (!helper || helper[0] != '/' || access(helper, X_OK) || !lstat(path, &before) ||
        errno != ENOENT)
        goto done;
    char *args[] = {(char *)helper, "--name-from-config", path, NULL};
    /* Preserve config source overrides; a helper must never receive LD_PRELOAD. */
    unsigned count = 0, i;
    while (environ[count])
        count++;
    char **env = calloc(count + 1, sizeof(*env));
    if (!env)
        goto done;
    unsigned e = 0;
    for (i = 0; i < count; i++)
        if (strncmp(environ[i], "LD_PRELOAD=", sizeof("LD_PRELOAD=") - 1))
            env[e++] = environ[i];
#ifdef CM_IDENTITY_NATIVE_SPAWN
    /* Stay in the worker group; inherit only the diagnostic fd, never its
     * status pipe or USB endpoint. Identity is returned in the owned file. */
    const int map[] = {SPAWN_FDCLOSED, SPAWN_FDCLOSED, STDERR_FILENO};
    struct inheritance inherit;
    memset(&inherit, 0, sizeof(inherit));
    pid = CM_IDENTITY_NATIVE_SPAWN(helper, sizeof(map) / sizeof(map[0]), map, &inherit, args, env);
    int error = pid < 0 ? errno : 0;
#else
    int error = posix_spawn(&pid, helper, NULL, NULL, args, env);
#endif
    free(env);
    if (error) {
        pid = 0;
        errno = error;
        goto done;
    }
    started = 1;
    uint64_t start = cm_now_ms();
    while (pid > 0) {
        pid_t reaped = waitpid(pid, &status, WNOHANG);
        if (reaped == pid) {
            pid = 0;
            break;
        }
        if (reaped < 0 && errno != EINTR)
            goto done;
        uint64_t now = cm_now_ms();
        if (*stopping || !now || now - start >= CM_IDENTITY_TIMEOUT_MS)
            goto done;
        struct timespec pause = {0, CM_POLL_MS * 1000000L};
        nanosleep(&pause, NULL);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) || *stopping || lstat(path, &before) ||
        !S_ISREG(before.st_mode) || before.st_uid != geteuid() || (before.st_mode & 0777) != 0600 ||
        !cm_boot_file_links_match_profile(before.st_nlink) || before.st_size <= 0 ||
        (uint64_t)before.st_size > IAP2_ID_SOURCE_MAX_BYTES)
        goto done;
    fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &after) || after.st_dev != before.st_dev ||
        after.st_ino != before.st_ino)
        goto done;
    while (used < sizeof(source)) {
        ssize_t n = read(fd, source + used, sizeof(source) - used);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            goto done;
        if (!n)
            break;
        used += (unsigned)n;
    }
    if (used != (unsigned)before.st_size)
        goto done;
    result = (int)cm_usb_identity(source, used, out, capacity);
done:
    if (pid > 0) {
        kill(pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
    if (fd >= 0)
        close(fd);
    /* Fixed project-owned, boot-local temporary only; never firmware config. */
    if (started)
        unlink(path);
    cm_private_wipe(source, sizeof(source));
    if (!result)
        cp_log_printf("carplay_manager=identity_failed errno=%d\n", errno);
    return result;
}
