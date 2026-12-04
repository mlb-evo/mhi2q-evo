#ifndef CP_BT_CHANNEL_H
#define CP_BT_CHANNEL_H
#include "carplay_bt_bootstrap.h"
#include "local_process.h"
enum cp_bt_channel_state {
    CP_BT_CHANNEL_FAILED,
    CP_BT_CHANNEL_READY,
    CP_BT_CHANNEL_WAIT_ACK,
    CP_BT_CHANNEL_OFFERED,
    CP_BT_CHANNEL_ACTIVE
};
enum cp_bt_channel_role { CP_BT_CHANNEL_SERVER, CP_BT_CHANNEL_CLIENT };
/* Internal bounded exchange/heartbeat policy, not CarPlay protocol timings. */
enum { CP_BT_HEARTBEAT_INTERVAL_MS = 250, CP_BT_LEASE_TIMEOUT_MS = 2000 };
struct cp_bt_channel {
    int fd, error;
    const char *admission_stage; /* Static local failure tag, never wire data. */
    enum cp_bt_channel_role role;
    enum cp_bt_channel_state state;
    struct cp_process_identity peer;
    struct cp_bt_bootstrap bootstrap;
    uint64_t generation, tx_sequence, rx_sequence, last_rx, last_now;
    unsigned awaiting_heartbeat, heartbeat_due, listener_ready;
    struct cp_bt_listener listener;
    unsigned char tx[CP_BT_FRAME_MAX_BYTES], rx[CP_BT_FRAME_MAX_BYTES];
    size_t tx_at, tx_size, rx_size;
};
/* Borrowed fd; one owner thread, caller closes on loss/withdrawal. Initialize
 * only on a worker, not an SDK callback. Verifies kernel PID/credentials and
 * process birth on both sides; no PID supplied by bootstrap payload.
 * Failure may set fd flags; never reuse it for another protocol. */
int cp_bt_channel_init(struct cp_bt_channel *, int fd, enum cp_bt_channel_role, uid_t expected_uid);
int cp_bt_channel_offer(struct cp_bt_channel *, uint64_t generation,
                        const struct cp_bt_bootstrap *);
/* Server owner only, after SI has checked/admitted the immutable offered data.
 * Pumps again and rechecks process identity before ACK. ACK means bootstrap
 * accepted, never manager/CarPlay readiness. A later offer needs a larger gen. */
int cp_bt_channel_accept(struct cp_bt_channel *, uint64_t monotonic_ms);
/* Server-only, after ACTIVE offer acceptance. Busy output returns0
 * without mutation; caller retains/coalesces its latest desired status. */
int cp_bt_channel_listener(struct cp_bt_channel *, const struct cp_bt_listener *, unsigned ready);
int cp_bt_channel_heartbeat(struct cp_bt_channel *);
enum cp_bt_channel_state cp_bt_channel_pump(struct cp_bt_channel *, uint64_t monotonic_ms);
int cp_bt_channel_wants_write(const struct cp_bt_channel *);
#endif
