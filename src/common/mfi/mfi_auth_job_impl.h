#ifndef MFI_AUTH_JOB_IMPL_H
#define MFI_AUTH_JOB_IMPL_H
/* Single MFI1 helper lifecycle for BT and network callers. Inline so the BT
 * hook and fault-injection tests use the same QNX mapping without a new ABI. */
#include "mfi_auth_job.h"
#include <sys/wait.h>
#include <spawn.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#if defined(__QNXNTO__) && !defined(MFI_AUTH_JOB_NATIVE_SPAWN)
#define MFI_AUTH_JOB_NATIVE_SPAWN spawn
#endif
static inline const char *mfi_auth_job_impl_api(void) {
#ifdef MFI_AUTH_JOB_NATIVE_SPAWN
    return "qnx_fd_map";
#else
    return "posix_host";
#endif
}
static inline void mfi_auth_job_impl_wipe(void *p, size_t n) {
    volatile unsigned char *b = p;
    while (n--)
        *b++ = 0;
}
static inline int mfi_auth_job_impl_error(struct mfi_auth_job *j, const char *stage, int error,
                                          int legacy) {
    if (!j->backend_error) {
        j->stage = stage;
        j->error = error;
        j->backend_error = legacy;
    }
    return 0;
}
static inline void mfi_auth_job_impl_cancel(struct mfi_auth_job *j) {
    mfi_auth_job_impl_error(j, "cancelled", ECANCELED, 5);
    if (j->fd >= 0) {
        close(j->fd);
        j->fd = -1;
    }
    if (j->pid > 0)
        (void)kill(j->pid, SIGKILL);
}
static inline void mfi_auth_job_impl_clear(struct mfi_auth_job *j) {
    if (j->pid > 0)
        return;
    if (j->fd >= 0)
        close(j->fd);
    mfi_auth_job_impl_wipe(j, sizeof(*j));
    j->fd = -1;
    j->stage = "not_started";
}
/* Fresh/reaped object required; adapters must not overwrite a running job. */
static inline int mfi_auth_job_impl_start(struct mfi_auth_job *j, const char *path, unsigned kind,
                                          const unsigned char challenge[MFI_AUTH_CHALLENGE_SIZE],
                                          uint64_t now) {
    int f[2] = {-1, -1}, flags;
    unsigned i;
    char arg[2 * MFI_AUTH_CHALLENGE_SIZE + 1] = {0};
    char *args[3];
    char *env[] = {"PATH=/mnt/app/armle/usr/bin:/usr/bin:/bin",
                   "LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/"
                   "lib/dll:/mnt/app/armle/usr/lib",
                   NULL};
    memset(j, 0, sizeof(*j));
    j->fd = -1;
    j->start = j->now = now;
    j->stage = "starting";
    if (!path || path[0] != '/' || (kind != 1 && kind != 2) || (kind == 2 && !challenge))
        return mfi_auth_job_impl_error(j, "arguments", EINVAL, 7);
    if (kind == 2)
        for (i = 0; i < MFI_AUTH_CHALLENGE_SIZE; i++)
            snprintf(arg + 2 * i, 3, "%02x", challenge[i]);
    args[0] = (char *)path;
    args[1] = kind == 1 ? "certificate" : arg;
    args[2] = NULL;
    if (pipe(f)) {
        mfi_auth_job_impl_error(j, "pipe", errno, 7);
        goto fail;
    }
    for (i = 0; i < 2; i++)
        if (f[i] < 3) {
            int moved = fcntl(f[i], F_DUPFD, 3);
            if (moved < 0) {
                mfi_auth_job_impl_error(j, "fcntl_dupfd", errno, 7);
                goto fail;
            }
            close(f[i]);
            f[i] = moved;
        }
    flags = fcntl(f[0], F_GETFL, 0);
    if (flags < 0) {
        mfi_auth_job_impl_error(j, "fcntl_getfl", errno, 7);
        goto fail;
    }
    if (fcntl(f[0], F_SETFL, flags | O_NONBLOCK) < 0) {
        mfi_auth_job_impl_error(j, "fcntl_nonblock", errno, 7);
        goto fail;
    }
    if (fcntl(f[0], F_SETFD, FD_CLOEXEC) < 0) {
        mfi_auth_job_impl_error(j, "fcntl_read_cloexec", errno, 7);
        goto fail;
    }
    if (fcntl(f[1], F_SETFD, FD_CLOEXEC) < 0) {
        mfi_auth_job_impl_error(j, "fcntl_write_cloexec", errno, 7);
        goto fail;
    }
#ifdef MFI_AUTH_JOB_NATIVE_SPAWN
    {
        const int map[3] = {-1, f[1], -1};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        j->pid = MFI_AUTH_JOB_NATIVE_SPAWN(path, 3, map, &inherit, args, env);
        if (j->pid < 0) {
            j->pid = 0;
            mfi_auth_job_impl_error(j, "spawn_fd_map", errno, 7);
            goto fail;
        }
    }
#else
    {
        posix_spawn_file_actions_t a;
        int rc = posix_spawn_file_actions_init(&a);
        if (rc) {
            mfi_auth_job_impl_error(j, "actions_init", rc, 7);
            goto fail;
        }
        rc = posix_spawn_file_actions_adddup2(&a, f[1], 1);
        if (rc)
            mfi_auth_job_impl_error(j, "actions_dup2", rc, 7);
        if (!rc) {
            rc = posix_spawn_file_actions_addclose(&a, f[0]);
            if (rc)
                mfi_auth_job_impl_error(j, "actions_close_read", rc, 7);
        }
        if (!rc) {
            rc = posix_spawn_file_actions_addclose(&a, f[1]);
            if (rc)
                mfi_auth_job_impl_error(j, "actions_close_write", rc, 7);
        }
        if (!rc) {
            rc = posix_spawn(&j->pid, path, &a, NULL, args, env);
            if (rc) {
                j->pid = 0;
                mfi_auth_job_impl_error(j, "posix_spawn", rc, 7);
            }
        }
        posix_spawn_file_actions_destroy(&a);
        if (rc)
            goto fail;
    }
#endif
    close(f[1]);
    j->fd = f[0];
    j->child_started = 1;
    j->stage = "running";
    mfi_auth_job_impl_wipe(arg, sizeof(arg));
    return 1;
fail:
    if (f[0] >= 0)
        close(f[0]);
    if (f[1] >= 0)
        close(f[1]);
    mfi_auth_job_impl_wipe(arg, sizeof(arg));
    return 0;
}
static inline int mfi_auth_job_impl_poll(struct mfi_auth_job *j, uint64_t now) {
    pid_t got;
    ssize_t n;
    if (j->stage && !strcmp(j->stage, "complete"))
        return 1;
    if (!j->child_started)
        return -1;
    if (now < j->now) {
        mfi_auth_job_impl_error(j, "clock", EINVAL, 5);
        mfi_auth_job_impl_cancel(j);
    } else
        j->now = now;
    /* Deadline covers EOF as well as child exit (including inherited pipes). */
    if (now >= j->start && now - j->start > 37000) {
        mfi_auth_job_impl_error(j, "deadline", ETIMEDOUT, 5);
        mfi_auth_job_impl_cancel(j);
    }
    while (j->fd >= 0 && !j->eof && !j->backend_error) {
        n = read(j->fd, j->bytes + j->used, sizeof(j->bytes) - j->used);
        if (n > 0) {
            j->used += (size_t)n;
            if (j->used == sizeof(j->bytes)) {
                mfi_auth_job_impl_error(j, "output_overflow", EOVERFLOW, 3);
                mfi_auth_job_impl_cancel(j);
            }
        } else if (!n) {
            j->eof = 1;
            close(j->fd);
            j->fd = -1;
        } else if (errno == EINTR)
            continue;
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;
        else {
            mfi_auth_job_impl_error(j, "read", errno, 2);
            mfi_auth_job_impl_cancel(j);
        }
    }
    if (j->pid > 0) {
        got = waitpid(j->pid, &j->status, WNOHANG);
        if (got == j->pid) {
            j->pid = 0;
            j->exited = 1;
        } else if (got < 0 && errno != EINTR) {
            mfi_auth_job_impl_error(j, "waitpid", errno, 4);
            if (errno == ECHILD)
                j->pid = 0;
            mfi_auth_job_impl_cancel(j);
        }
    }
    if (j->pid > 0)
        return 0;
    if (j->backend_error)
        return -1;
    if (!j->eof)
        return 0;
    if (!j->exited || !WIFEXITED(j->status) || WEXITSTATUS(j->status)) {
        mfi_auth_job_impl_error(j, "child_exit", EPROTO, 6);
        return -1;
    }
    if (j->used < MFI_HELPER_HEADER_SIZE + 1 ||
        memcmp(j->bytes, MFI_AUTH_MAGIC "\0\0", MFI_HELPER_LENGTH_HIGH) ||
        (size_t)(j->bytes[MFI_HELPER_LENGTH_HIGH] * 256 + j->bytes[MFI_HELPER_LENGTH_LOW]) !=
            j->used - MFI_HELPER_HEADER_SIZE) {
        mfi_auth_job_impl_error(j, "output_frame", EPROTO, 6);
        return -1;
    }
    j->stage = "complete";
    return 1;
}
#endif
