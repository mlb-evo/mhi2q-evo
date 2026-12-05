/* LD_PRELOAD trampoline for the installed BT hook. No SDK calls, fork, threads or radio. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef BT_LOADER_ORIGINAL
#define BT_LOADER_ORIGINAL "/mnt/app/root/hooks/btstack"
#define BT_LOADER_LIBRARY "/mnt/app/root/hooks/libbt_loader_probe.so"
#endif
#ifndef BT_LOADER_RANDOM
#define BT_LOADER_RANDOM "/dev/urandom"
#endif
/* BT_LOADER_TOKEN contract with the hook: 32 lowercase hex characters. */
enum { BT_LOADER_TOKEN_RANDOM_BYTES = 16, BT_LOADER_TOKEN_CHARS = 2 * BT_LOADER_TOKEN_RANDOM_BYTES };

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

/* Fresh session token per launch; the hook and manager use it only within this boot.
 * The random service may not be up when btstack starts: never block, and then use
 * clock and PID. Earlier builds used a constant, world-readable install token. */
static void session_token(char token[BT_LOADER_TOKEN_CHARS + 1]) {
    static const char hex[] = "0123456789abcdef";
    unsigned char bytes[BT_LOADER_TOKEN_RANDOM_BYTES];
    size_t count = 0, i;
    int fd = open(BT_LOADER_RANDOM, O_RDONLY | O_NONBLOCK);
    while (fd >= 0 && count < sizeof(bytes)) {
        ssize_t n = read(fd, bytes + count, sizeof(bytes) - count);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;
        }
        count += (size_t)n;
    }
    if (fd >= 0) {
        close(fd);
    }
    if (count != sizeof(bytes)) {
        struct timespec real, monotonic;
        uint64_t mix[2];
        event("token_clock_fallback", errno);
        clock_gettime(CLOCK_REALTIME, &real);
        clock_gettime(CLOCK_MONOTONIC, &monotonic);
        mix[0] = (uint64_t)real.tv_sec * 1000000000u + (uint64_t)real.tv_nsec;
        mix[1] = ((uint64_t)monotonic.tv_sec * 1000000000u + (uint64_t)monotonic.tv_nsec) ^
                 ((uint64_t)getpid() << 32);
        memcpy(bytes, mix, sizeof(bytes));
    }
    for (i = 0; i < sizeof(bytes); ++i) {
        token[2 * i] = hex[bytes[i] >> 4];
        token[2 * i + 1] = hex[bytes[i] & 15];
    }
    token[BT_LOADER_TOKEN_CHARS] = '\0';
}

int main(int argc, char **argv) {
    char token[BT_LOADER_TOKEN_CHARS + 1], preload[4096];
    const char *old = getenv("LD_PRELOAD");
    char *saved = old ? strdup(old) : NULL;
    int fd;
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
            fprintf(trace, "launcher=v4\npid=%ld\n", (long)getpid());
            event("entered", 0);
        }
    }
    /* Preserve the original environment on allocation failure. */
    if (old && !saved) {
        event("allocation_failed", errno);
        goto run;
    }
    /* The installer commits the hook library before this launcher: its presence is the enable. */
    if (access(BT_LOADER_LIBRARY, R_OK) != 0) {
        event("hook_not_installed", errno);
        goto run;
    }
    session_token(token);
    if (trace) {
        fprintf(trace, "token=%s\n", token);
        fflush(trace);
    }
    if (strlen(BT_LOADER_LIBRARY) + (saved ? strlen(saved) : 0) + 2 < sizeof(preload)) {
        /* Repeats on every launch until restore removes the hook; no persistent state. */
        if (rotate_log(BT_LOADER_HOOK_LOG) != 0 || rotate_log(BT_LOADER_WORKER_LOG) != 0) {
            event("log_rotation_failed", errno);
            goto run;
        }
        event("hook_repeatable", 0);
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
    } else {
        event("environment_too_long", 0);
    }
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
