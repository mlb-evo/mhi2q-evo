#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include "local_process.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <devctl.h>
#include <sys/procfs.h>
#elif defined(__APPLE__)
#include <libproc.h>
#endif
#if defined(__QNXNTO__) || defined(__linux__)
static int process_open(pid_t pid, const char *leaf) {
    char path[64];
    int size = snprintf(path, sizeof(path), "/proc/%ld/%s", (long)pid, leaf);
    if (size <= 0 || (size_t)size >= sizeof(path)) {
        errno = EINVAL;
        return -1;
    }
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return -1;
    int flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}
#endif
#ifdef __linux__
enum { CP_LINUX_STAT_FIRST_FIELD = 3, CP_LINUX_STAT_BIRTH_FIELD = 22, CP_STAT_BUFFER_BYTES = 4096 };
static int linux_birth(pid_t pid, uint64_t *birth, uid_t *uid, gid_t *gid) {
    char bytes[CP_STAT_BUFFER_BYTES];
    struct stat st;
    int fd = process_open(pid, "stat");
    if (fd < 0)
        return 0;
    ssize_t size;
    do {
        size = read(fd, bytes, sizeof(bytes) - 1);
    } while (size < 0 && errno == EINTR);
    int ok = size > 0 && size < (ssize_t)sizeof(bytes) - 1 && fstat(fd, &st) == 0;
    int error = errno;
    close(fd);
    if (!ok) {
        errno = error;
        return 0;
    }
    bytes[size] = 0;
    char *at = strrchr(bytes, ')');
    if (!at) {
        errno = EPROTO;
        return 0;
    }
    ++at;
    for (unsigned field = CP_LINUX_STAT_FIRST_FIELD; field < CP_LINUX_STAT_BIRTH_FIELD; ++field) {
        while (*at == ' ')
            ++at;
        if (!*at) {
            errno = EPROTO;
            return 0;
        }
        while (*at && *at != ' ')
            ++at;
    }
    while (*at == ' ')
        ++at;
    char *end;
    errno = 0;
    unsigned long long value = strtoull(at, &end, 10);
    if (errno || end == at || (*end != ' ' && *end != '\n') || !value) {
        errno = EPROTO;
        return 0;
    }
    *birth = (uint64_t)value;
    *uid = st.st_uid;
    *gid = st.st_gid;
    return 1;
}
#endif
int cp_process_identity_read_diagnostic(pid_t pid, struct cp_process_identity *out,
                                        const char **failure_stage) {
    if (failure_stage)
        *failure_stage = "process_arguments";
    struct cp_process_identity identity;
    if (pid <= 0 || !out) {
        errno = EINVAL;
        return 0;
    }
    memset(&identity, 0, sizeof(identity));
    identity.peer.pid = pid;
#ifdef __QNXNTO__
    procfs_info before, after;
    if (failure_stage)
        *failure_stage = "process_open";
    int fd = process_open(pid, "as");
    if (fd < 0)
        return 0;
    if (failure_stage)
        *failure_stage = "process_info_before";
    int result = devctl(fd, DCMD_PROC_INFO, &before, sizeof(before), NULL);
    if (!result) {
        if (failure_stage)
            *failure_stage = "process_info_after";
        result = devctl(fd, DCMD_PROC_INFO, &after, sizeof(after), NULL);
    }
    close(fd);
    if (result) {
        errno = result;
        return 0;
    }
    if (failure_stage)
        *failure_stage = "process_snapshot";
    if (before.pid != pid || after.pid != pid || !before.start_time ||
        before.start_time != after.start_time || before.euid != after.euid ||
        before.egid != after.egid) {
        errno = EACCES;
        return 0;
    }
    identity.peer.uid = before.euid;
    identity.peer.gid = before.egid;
    identity.birth = before.start_time;
#elif defined(__APPLE__)
    if (failure_stage)
        *failure_stage = "process_snapshot";
    struct proc_bsdinfo before, after;
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &before, sizeof(before)) != sizeof(before) ||
        proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &after, sizeof(after)) != sizeof(after))
        return 0;
    if (before.pbi_pid != (uint32_t)pid || after.pbi_pid != (uint32_t)pid ||
        before.pbi_start_tvsec != after.pbi_start_tvsec ||
        before.pbi_start_tvusec != after.pbi_start_tvusec || before.pbi_uid != after.pbi_uid ||
        before.pbi_gid != after.pbi_gid) {
        errno = EACCES;
        return 0;
    }
    enum { CP_MICROSECONDS_PER_SECOND = 1000000 };
    if (before.pbi_start_tvsec >
        (UINT64_MAX - before.pbi_start_tvusec) / CP_MICROSECONDS_PER_SECOND) {
        errno = EOVERFLOW;
        return 0;
    }
    identity.birth = before.pbi_start_tvsec * CP_MICROSECONDS_PER_SECOND + before.pbi_start_tvusec;
    identity.peer.uid = before.pbi_uid;
    identity.peer.gid = before.pbi_gid;
#elif defined(__linux__)
    if (failure_stage)
        *failure_stage = "process_snapshot";
    uint64_t after;
    uid_t uid;
    gid_t gid;
    if (!linux_birth(pid, &identity.birth, &identity.peer.uid, &identity.peer.gid))
        return 0;
    if (!linux_birth(pid, &after, &uid, &gid) || identity.birth != after ||
        identity.peer.uid != uid || identity.peer.gid != gid) {
        errno = EACCES;
        return 0;
    }
#else
    errno = ENOTSUP;
    return 0;
#endif
    if (!identity.birth) {
        if (failure_stage)
            *failure_stage = "process_birth";
        errno = EPROTO;
        return 0;
    }
    *out = identity;
    if (failure_stage)
        *failure_stage = NULL;
    return 1;
}
int cp_process_identity_read(pid_t pid, struct cp_process_identity *out) {
    return cp_process_identity_read_diagnostic(pid, out, NULL);
}
int cp_process_identity_same(const struct cp_process_identity *a,
                             const struct cp_process_identity *b) {
    return a && b && a->birth && a->birth == b->birth && a->peer.pid == b->peer.pid &&
           a->peer.uid == b->peer.uid && a->peer.gid == b->peer.gid;
}
int cp_local_peer_identity_diagnostic(int fd, uid_t uid, struct cp_process_identity *out,
                                      const char **failure_stage) {
    if (failure_stage)
        *failure_stage = "peer_policy_arguments";
    struct cp_local_peer peer;
    struct cp_process_identity identity;
    if (!out || uid == (uid_t)-1) {
        errno = EINVAL;
        return 0;
    }
    if (!cp_local_peer_read_diagnostic(fd, &peer, failure_stage) ||
        !cp_process_identity_read_diagnostic(peer.pid, &identity, failure_stage))
        return 0;
    if (peer.uid != uid || identity.peer.uid != peer.uid || identity.peer.gid != peer.gid) {
        if (failure_stage)
            *failure_stage = "peer_identity_policy";
        errno = EACCES;
        return 0;
    }
    *out = identity;
    if (failure_stage)
        *failure_stage = NULL;
    return 1;
}
int cp_local_peer_identity(int fd, uid_t uid, struct cp_process_identity *out) {
    return cp_local_peer_identity_diagnostic(fd, uid, out, NULL);
}
