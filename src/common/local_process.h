#ifndef CP_LOCAL_PROCESS_H
#define CP_LOCAL_PROCESS_H
#include "local_peer.h"
#include <stdint.h>
struct cp_process_identity {
    struct cp_local_peer peer;
    uint64_t birth; /* Kernel process-start identity; guards PID reuse. */
};
/* Kernel PID/effective credentials/start identity only. No executable path,
 * argv, auxiliary vector or mapped-file inspection. Errors preserve output. */
int cp_process_identity_read(pid_t pid, struct cp_process_identity *);
int cp_process_identity_read_diagnostic(pid_t pid, struct cp_process_identity *,
                                        const char **failure_stage);
int cp_process_identity_same(const struct cp_process_identity *,
                             const struct cp_process_identity *);
/* Bind a connected Unix socket's kernel peer to expected UID and live process
 * credentials/birth. A different executable with that UID is permitted.
 * Session token/generation/ACK/loss policy belongs to the caller. */
int cp_local_peer_identity(int fd, uid_t expected_uid, struct cp_process_identity *);
int cp_local_peer_identity_diagnostic(int fd, uid_t expected_uid, struct cp_process_identity *,
                                      const char **failure_stage);
#endif
