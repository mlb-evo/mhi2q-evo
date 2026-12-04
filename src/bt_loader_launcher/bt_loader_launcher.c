/* Armed LD_PRELOAD trampoline. No SDK calls, fork, threads or radio access. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef BT_LOADER_ORIGINAL
#define BT_LOADER_ORIGINAL "/mnt/app/root/hooks/btstack"
#define BT_LOADER_LIBRARY "/mnt/app/root/hooks/libbt_loader_probe.so"
#define BT_LOADER_ARM "/mnt/app/root/hooks/bt_loader_probe.arm"
#endif

#ifndef BT_LOADER_LAUNCH_LOG
#define BT_LOADER_LAUNCH_LOG "/tmp/bt_loader_launcher.log"
#endif

#ifndef BT_LOADER_HOOK_LOG
#define BT_LOADER_HOOK_LOG "/tmp/bt_loader_probe.log"
#endif
#ifndef BT_LOADER_WORKER_LOG
#define BT_LOADER_WORKER_LOG "/tmp/bt_sdp_probe.log"
#endif

/* Preserve one earlier launch; refuse symlinks and non-regular log paths. */
static int rotate_log(const char *path) {
    struct stat st;
    char previous[512];
    if (lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    if (snprintf(previous, sizeof(previous), "%s.previous", path) >= (int)sizeof(previous)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (lstat(previous, &st) == 0) {
        if (!S_ISREG(st.st_mode)) {
            errno = EINVAL;
            return -1;
        }
    } else if (errno != ENOENT)
        return -1;
    return rename(path, previous);
}

static FILE *trace;
static void event(const char *name, int error) {
    if (trace) {
        fprintf(trace, "%s errno=%d\n", name, error);
        fflush(trace);
    }
}

int main(int argc, char **argv) {
    char token[34], preload[4096];
    const char *old = getenv("LD_PRELOAD");
    char *saved = old ? strdup(old) : NULL;
    int fd, armed = 0;
    size_t count = 0, i;
    (void)argc;
    if (rotate_log(BT_LOADER_LAUNCH_LOG) != 0)
        goto run;
    fd = open(BT_LOADER_LAUNCH_LOG, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
        trace = fdopen(fd, "w");
        if (!trace)
            close(fd);
        else {
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            fprintf(trace, "launcher=v3\npid=%ld\n", (long)getpid());
            event("entered", 0);
        }
    }
    /* Preserve the original environment on allocation/arming failure. */
    if (old && !saved) {
        event("allocation_failed", errno);
        goto run;
    }
    fd = open(BT_LOADER_ARM, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        event("arm_open_failed", errno);
    if (fd >= 0) {
        while (count < sizeof(token)) {
            ssize_t n = read(fd, token + count, sizeof(token) - count);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            count += (size_t)n;
        }
        close(fd);
        armed = count == 33 && token[32] == '\n';
        for (i = 0; armed && i < 32; ++i)
            if (!((token[i] >= '0' && token[i] <= '9') || (token[i] >= 'a' && token[i] <= 'f')))
                armed = 0;
        token[32] = '\0';
    }
    if (!armed)
        event("not_armed", 0);
    else if (trace) {
        fprintf(trace, "token=%s\n", token);
        fflush(trace);
    }
    if (armed && access(BT_LOADER_LIBRARY, R_OK) == 0 &&
        strlen(BT_LOADER_LIBRARY) + (saved ? strlen(saved) : 0) + 2 < sizeof(preload)) {
        /* Arm remains read-only on /mnt/app. Repeat until explicit restore;
         * persistent consumed markers from older launchers are irrelevant. */
        if (rotate_log(BT_LOADER_HOOK_LOG) != 0 || rotate_log(BT_LOADER_WORKER_LOG) != 0) {
            event("log_rotation_failed", errno);
            goto run;
        }
        event("armed_repeatable", 0);
        snprintf(preload, sizeof(preload), "%s%s%s", BT_LOADER_LIBRARY, saved && *saved ? ":" : "",
                 saved ? saved : "");
        if (setenv("BT_LOADER_TOKEN", token, 1) ||
            setenv("BT_LOADER_PREVIOUS", saved ? saved : "", 1) ||
            setenv("BT_LOADER_HAD_PRELOAD", saved ? "1" : "0", 1) ||
            setenv("LD_PRELOAD", preload, 1)) {
            event("environment_failed", errno);
            goto fallback;
        }
        event("preload_exec", 0);
        execv(BT_LOADER_ORIGINAL, argv); /* Same PID and argv; no second stack. */
        event("preload_exec_failed", errno);
        /* exec failure before replacement: try stock environment once. */
    } else if (armed)
        event("library_unavailable_or_environment_too_long", errno);
fallback:
    if (saved)
        setenv("LD_PRELOAD", saved, 1);
    else
        unsetenv("LD_PRELOAD");
    unsetenv("BT_LOADER_TOKEN");
    unsetenv("BT_LOADER_PREVIOUS");
    unsetenv("BT_LOADER_HAD_PRELOAD");
run:
    event("stock_exec", 0);
    free(saved);
    execv(BT_LOADER_ORIGINAL, argv);
    event("stock_exec_failed", errno);
    perror("bt_loader: stock exec failed");
    return 127;
}
