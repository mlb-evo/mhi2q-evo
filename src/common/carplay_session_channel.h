#ifndef CARPLAY_SESSION_CHANNEL_H
#define CARPLAY_SESSION_CHANNEL_H
#include "carplay_session_descriptor.h"
#include "carplay_bt_bootstrap.h"
#include <sys/types.h>

/* CSW1 extends the descriptor with an SI-attested BT owner and immutable CBT1
 * offer. Legacy CSM1 stays byte-for-byte compatible. Full frame is echoed in
 * ACK after the manager has accepted/validated session parameters, before native
 * service publication. ACK is not COMM readiness. Zero padding is checked. */
#define CP_SESSION_BOOTSTRAP_MAGIC "CSW1"
enum {
    CP_SESSION_OWNER_PID_OFFSET = CP_SESSION_WIRE_BYTES,
    CP_SESSION_OWNER_UID_OFFSET = CP_SESSION_OWNER_PID_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_OWNER_GID_OFFSET = CP_SESSION_OWNER_UID_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_OWNER_BIRTH_OFFSET = CP_SESSION_OWNER_GID_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_BOOTSTRAP_OFFSET = CP_SESSION_OWNER_BIRTH_OFFSET + CP_SESSION_IDENTITY_BYTES,
    CP_SESSION_BOOTSTRAP_WIRE_BYTES = CP_SESSION_BOOTSTRAP_OFFSET + CP_BT_FRAME_MAX_BYTES,
    CP_SESSION_BOOTSTRAP_SEQUENCE = 1
};
struct cp_session_bootstrap {
    uint32_t owner_pid, owner_uid, owner_gid;
    uint64_t owner_birth;
    struct cp_bt_bootstrap bootstrap;
};
int cp_session_bootstrap_valid(const struct cp_session_bootstrap *);
enum cp_session_channel_state {
    CP_SESSION_CHANNEL_FAILED = 0,
    CP_SESSION_CHANNEL_EXCHANGING,
    CP_SESSION_CHANNEL_OFFERED,
    CP_SESSION_CHANNEL_CONFIRMING,
    CP_SESSION_CHANNEL_ACTIVE
};
enum cp_session_channel_role { CP_SESSION_CHANNEL_SERVER, CP_SESSION_CHANNEL_CLIENT };
/* Single-thread owner; descriptor and peer identity are immutable. The caller
 * owns fd for the entire channel lifetime and closes it after retirement.
 * Failed initialization may have changed fd flags: never reuse it for another
 * protocol. Caller supplies a monotonic exchange deadline and polls for input
 * and, while wants_write, output. No reconnect within a launch. */
struct cp_session_channel {
    int fd, error;
    enum cp_session_channel_state state;
    enum cp_session_channel_role role;
    struct cp_session_descriptor descriptor;
    unsigned has_bootstrap;
    struct cp_session_bootstrap bootstrap;
    unsigned char wire[CP_SESSION_BOOTSTRAP_WIRE_BYTES];
    size_t wire_size;
    size_t sent, received;
    unsigned listener_ready;
    struct cp_bt_listener listener;
    uint64_t listener_sequence;
    unsigned char status_tx[CP_BT_LISTENER_WIRE_BYTES], status_rx[CP_BT_LISTENER_WIRE_BYTES];
    size_t status_sent, status_size, status_received;
};
int cp_session_channel_server(struct cp_session_channel *, int fd,
                              const struct cp_session_descriptor *, uid_t child_uid);
/* SI-only verified BT source; no wire PID supplied by BT. Epoch/generation in
 * descriptor identify the admitted BT offer. Legacy server() carries no offer. */
int cp_session_channel_server_bootstrap(struct cp_session_channel *, int fd,
                                        const struct cp_session_descriptor *, uid_t child_uid,
                                        const struct cp_session_bootstrap *);
/* parent_pid must be the actual SI launcher PID captured before other workers
 * start; the client additionally checks its current getppid(). */
int cp_session_channel_client(struct cp_session_channel *, int fd, pid_t parent_pid,
                              uid_t parent_uid);
enum cp_session_channel_state cp_session_channel_pump(struct cp_session_channel *);
int cp_session_channel_wants_write(const struct cp_session_channel *);
/* Managed WLAN client, after ACTIVE. The descriptor supplies manager PID,
 * launch and generation; an endpoint cannot claim a different process/session.
 * Busy output returns0 without mutation. Withdrawal is terminal for launch. */
int cp_session_channel_listener(struct cp_session_channel *, unsigned port,
                                const unsigned char *public_key, unsigned ready);
/* Client only, AFTER binding/validating launch parameters, BEFORE native services.
 * ACK is the exact immutable offered frame, never a PID/token from a file. */
int cp_session_channel_confirm(struct cp_session_channel *);
#endif
