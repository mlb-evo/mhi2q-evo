#ifndef CP_LOCAL_PEER_H
#define CP_LOCAL_PEER_H
#include <sys/types.h>

struct cp_local_peer {
    pid_t pid;
    uid_t uid;
    gid_t gid;
};
/* Kernel connect-time identity, never a PID claimed by the wire payload.
 * QNX6.5: LOCAL_PEEREID/unpcbid, SDK getpeereid uses option level0, size12.
 * Platform support/errors are checked at runtime; no credentials fallback.
 * Failed reads preserve output. This alone does not grant a session: caller
 * matches actual launched PID, expected UID and immutable session source. */
int cp_local_peer_read(int fd, struct cp_local_peer *);
/* Same admission/output contract; optional failure tag is a static diagnostic
 * string, cleared on success. It never supplies credentials or authorizes. */
int cp_local_peer_read_diagnostic(int fd, struct cp_local_peer *, const char **failure_stage);
int cp_local_peer_matches(int fd, pid_t pid, uid_t uid);
#endif
