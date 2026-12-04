#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include "local_peer.h"
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#if defined(__QNXNTO__)
enum { CP_QNX_LOCAL_OPTION_LEVEL = 0 };
typedef char cp_qnx_peer_abi[(sizeof(struct unpcbid) == 12) ? 1 : -1];
#endif
int cp_local_peer_read_diagnostic(int fd, struct cp_local_peer *out, const char **failure_stage) {
    if (failure_stage)
        *failure_stage = "peer_arguments";
    struct cp_local_peer peer;
    if (!out) {
        errno = EINVAL;
        return 0;
    }
#if defined(__QNXNTO__)
    if (failure_stage)
        *failure_stage = "peer_socket_option";
    struct unpcbid native;
    socklen_t length = sizeof(native);
    if (getsockopt(fd, CP_QNX_LOCAL_OPTION_LEVEL, LOCAL_PEEREID, &native, &length) < 0)
        return 0;
    if (length != sizeof(native)) {
        if (failure_stage)
            *failure_stage = "peer_option_length";
        errno = EPROTO;
        return 0;
    }
    peer.pid = native.unp_pid;
    peer.uid = native.unp_euid;
    peer.gid = native.unp_egid;
#elif defined(__APPLE__)
    if (failure_stage)
        *failure_stage = "peer_socket_option";
    socklen_t length = sizeof(peer.pid);
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &peer.pid, &length) < 0)
        return 0;
    if (length != sizeof(peer.pid)) {
        if (failure_stage)
            *failure_stage = "peer_option_length";
        errno = EPROTO;
        return 0;
    }
    if (failure_stage)
        *failure_stage = "peer_socket_credentials";
    if (getpeereid(fd, &peer.uid, &peer.gid) < 0)
        return 0;
#elif defined(__linux__)
    if (failure_stage)
        *failure_stage = "peer_socket_option";
    struct ucred native;
    socklen_t length = sizeof(native);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &native, &length) < 0)
        return 0;
    if (length != sizeof(native)) {
        if (failure_stage)
            *failure_stage = "peer_option_length";
        errno = EPROTO;
        return 0;
    }
    peer.pid = native.pid;
    peer.uid = native.uid;
    peer.gid = native.gid;
#else
    (void)fd;
    errno = ENOTSUP;
    return 0;
#endif
    if (peer.pid <= 0 || peer.uid == (uid_t)-1 || peer.gid == (gid_t)-1) {
        if (failure_stage)
            *failure_stage = peer.pid <= 0           ? "peer_kernel_pid"
                             : peer.uid == (uid_t)-1 ? "peer_kernel_uid"
                                                     : "peer_kernel_gid";
        errno = EPROTO;
        return 0;
    }
    *out = peer;
    if (failure_stage)
        *failure_stage = NULL;
    return 1;
}
int cp_local_peer_read(int fd, struct cp_local_peer *out) {
    return cp_local_peer_read_diagnostic(fd, out, NULL);
}
int cp_local_peer_matches(int fd, pid_t pid, uid_t uid) {
    struct cp_local_peer peer;
    if (!cp_local_peer_read(fd, &peer))
        return 0;
    if (peer.pid != pid || peer.uid != uid) {
        errno = EACCES;
        return 0;
    }
    return 1;
}
