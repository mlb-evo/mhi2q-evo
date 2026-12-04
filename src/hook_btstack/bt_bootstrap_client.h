#ifndef BT_BOOTSTRAP_CLIENT_H
#define BT_BOOTSTRAP_CLIENT_H
#include "../common/carplay_bt_channel.h"
#include <sys/un.h>
/* Worker-only client. Socket connect/pump never runs under the SDK mutex. */
struct bt_bootstrap_client {
    int fd, connecting, error;
    uid_t uid;
    unsigned have_snapshot;
    uint64_t generation, blocked_generation, last_now, retry_at, heartbeat_at;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    struct cp_bt_bootstrap snapshot;
    struct cp_bt_channel channel;
};
int bt_bootstrap_client_init(struct bt_bootstrap_client *, const char *socket_path,
                             uid_t expected_uid);
void bt_bootstrap_client_close(struct bt_bootstrap_client *);
/* NULL bootstrap/auth loss closes immediately. Returns 1 only after bootstrap
 * ACK, zero while unavailable/connecting. ACK never grants media readiness.
 * Snapshot changes within a generation quarantine that generation. New SDK
 * generation closes the old channel before advertising a replacement. */
int bt_bootstrap_client_step(struct bt_bootstrap_client *, uint64_t generation,
                             const struct cp_bt_bootstrap *, uint64_t monotonic_ms);
#endif
