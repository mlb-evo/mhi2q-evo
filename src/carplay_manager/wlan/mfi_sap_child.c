#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "mfi_sap_child.h"
#include <sys/wait.h>
#include <spawn.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
static void wipe(void *p, size_t n) {
    volatile unsigned char *b = p;
    while (n--)
        *b++ = 0;
}
void mfi_sap_job_clear(struct mfi_sap_job *j) {
    if (j->pid > 0)
        return;
    if (j->started && j->fd >= 0)
        close(j->fd);
    wipe(j, sizeof(*j));
    j->fd = -1;
}
void mfi_sap_job_cancel(struct mfi_sap_job *j) {
    if (!j->started)
        return;
    if (!j->error) {
        j->error = ECANCELED;
        j->stage = "cancelled";
    }
    if (j->fd >= 0)
        close(j->fd);
    j->fd = -1;
    if (j->pid > 0)
        kill(j->pid, SIGKILL);
    wipe(j->bytes, sizeof(j->bytes));
    j->used = 0;
}
static void fail_job(struct mfi_sap_job *j, const char *stage, int error) {
    if (!j->error) {
        j->stage = stage;
        j->error = error;
    }
    mfi_sap_job_cancel(j);
}
int mfi_sap_job_start(struct mfi_sap_job *j, const char *path,
                      const unsigned char request[MFI_SAP_REQUEST_SIZE], uint64_t now) {
    int fd[2] = {-1, -1}, flags;
    char hex[2 * MFI_SAP_REQUEST_SIZE + 1];
    unsigned i;
    char *args[3];
    char *env[] = {"PATH=/mnt/app/armle/usr/bin:/usr/bin:/bin",
                   "LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/"
                   "lib/dll:/mnt/app/armle/usr/lib",
                   NULL};
    if (j->pid > 0) {
        errno = EBUSY;
        return 0;
    }
    mfi_sap_job_clear(j);
    j->start_ms = j->now_ms = now;
    j->stage = "starting";
    if (!path || path[0] != '/' || !request || request[0] != MFI_SAP_REQUEST_PREFIX) {
        errno = EINVAL;
        goto fail;
    }
    for (i = 0; i < MFI_SAP_REQUEST_SIZE; i++)
        snprintf(hex + 2 * i, 3, "%02x", request[i]);
    args[0] = (char *)path;
    args[1] = hex;
    args[2] = NULL;
    if (pipe(fd))
        goto fail;
    for (i = 0; i < 2; i++) {
        if (fd[i] < 3) {
            int moved = fcntl(fd[i], F_DUPFD, 3);
            if (moved < 0)
                goto fail;
            close(fd[i]);
            fd[i] = moved;
        }
        if (fcntl(fd[i], F_SETFD, FD_CLOEXEC) < 0)
            goto fail;
    }
    flags = fcntl(fd[0], F_GETFL, 0);
    if (flags < 0 || fcntl(fd[0], F_SETFL, flags | O_NONBLOCK) < 0)
        goto fail;
#ifdef __QNXNTO__
    {
        const int map[3] = {-1, fd[1], -1};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        j->pid = spawn(path, 3, map, &inherit, args, env);
        if (j->pid < 0) {
            j->pid = 0;
            goto fail;
        }
    }
#else
    {
        posix_spawn_file_actions_t actions;
        int rc = posix_spawn_file_actions_init(&actions);
        if (rc) {
            errno = rc;
            goto fail;
        }
        rc = posix_spawn_file_actions_adddup2(&actions, fd[1], 1);
        if (!rc)
            rc = posix_spawn_file_actions_addclose(&actions, fd[0]);
        if (!rc)
            rc = posix_spawn_file_actions_addclose(&actions, fd[1]);
        if (!rc)
            rc = posix_spawn(&j->pid, path, &actions, NULL, args, env);
        posix_spawn_file_actions_destroy(&actions);
        if (rc) {
            errno = rc;
            j->pid = 0;
            goto fail;
        }
    }
#endif
    close(fd[1]);
    j->fd = fd[0];
    j->started = 1;
    j->stage = "running";
    wipe(hex, sizeof(hex));
    return 1;
fail:
    j->error = errno ? errno : EIO;
    j->stage = "spawn_failed";
    if (fd[0] >= 0)
        close(fd[0]);
    if (fd[1] >= 0)
        close(fd[1]);
    wipe(hex, sizeof(hex));
    return 0;
}
int mfi_sap_job_poll(struct mfi_sap_job *j, uint64_t now) {
    if (!j->started)
        return -1;
    if (now < j->now_ms)
        fail_job(j, "clock", EINVAL);
    else if (now - j->start_ms >= MFI_SAP_JOB_TIMEOUT_MS)
        fail_job(j, "deadline", ETIMEDOUT);
    j->now_ms = now;
    for (unsigned reads = 0; j->fd >= 0 && reads < MFI_SAP_JOB_READS_PER_TICK; reads++) {
        ssize_t n = read(j->fd, j->bytes + j->used, sizeof(j->bytes) - j->used);
        if (n > 0) {
            j->used += (size_t)n;
            if (j->used == sizeof(j->bytes))
                fail_job(j, "output_overflow", EOVERFLOW);
        } else if (!n) {
            j->eof = 1;
            close(j->fd);
            j->fd = -1;
        } else if (errno == EINTR)
            continue;
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;
        else
            fail_job(j, "read", errno);
    }
    if (j->pid > 0) {
        pid_t got = waitpid(j->pid, &j->status, WNOHANG);
        if (got == j->pid) {
            j->pid = 0;
            j->exited = 1;
        } else if (got < 0 && errno != EINTR) {
            int error = errno;
            if (error == ECHILD)
                j->pid = 0;
            fail_job(j, "waitpid", error);
        }
    }
    if (j->pid > 0)
        return 0;
    if (j->error)
        return -1;
    if (!j->eof)
        return 0;
    if (!j->exited || !WIFEXITED(j->status) || WEXITSTATUS(j->status)) {
        fail_job(j, "child_exit", EPROTO);
        return -1;
    }
    if (j->used < MFI_HELPER_HEADER_SIZE + MFI_SAP_RESPONSE_MIN ||
        j->used > MFI_HELPER_HEADER_SIZE + MFI_SAP_RESPONSE_MAX ||
        memcmp(j->bytes, MFI_SAP_MAGIC "\0\0", MFI_HELPER_LENGTH_HIGH) ||
        (((size_t)j->bytes[MFI_HELPER_LENGTH_HIGH] << 8) | j->bytes[MFI_HELPER_LENGTH_LOW]) !=
            j->used - MFI_HELPER_HEADER_SIZE) {
        fail_job(j, "output_frame", EPROTO);
        return -1;
    }
    j->stage = "complete";
    return 1;
}
