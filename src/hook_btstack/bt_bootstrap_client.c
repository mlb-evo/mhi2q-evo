#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include "bt_bootstrap_client.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
enum { BT_BOOTSTRAP_RETRY_MS = 500, BT_BOOTSTRAP_CONNECT_TIMEOUT_MS = CP_BT_LEASE_TIMEOUT_MS };
void bt_bootstrap_client_close(struct bt_bootstrap_client *c) {
    if (!c)
        return;
    if (c->fd >= 0)
        close(c->fd);
    c->fd = c->channel.fd = -1;
    c->connecting = 0;
    c->channel.state = CP_BT_CHANNEL_FAILED;
    c->channel.listener_ready = 0;
    memset(&c->channel.listener, 0, sizeof(c->channel.listener));
}
int bt_bootstrap_client_init(struct bt_bootstrap_client *c, const char *path, uid_t uid) {
    struct sockaddr_un address;
    if (!c || !path || path[0] != '/' || strlen(path) >= sizeof(address.sun_path) ||
        strlen(path) >= sizeof(c->path) || uid == (uid_t)-1)
        return 0;
    memset(c, 0, sizeof(*c));
    c->fd = c->channel.fd = -1;
    c->uid = uid;
    strcpy(c->path, path);
    return 1;
}
static int same(const struct cp_bt_bootstrap *a, const struct cp_bt_bootstrap *b) {
    return a->serial_size == b->serial_size && a->name_size == b->name_size &&
           !memcmp(a->token, b->token, sizeof(a->token)) && !memcmp(a->ip, b->ip, sizeof(a->ip)) &&
           !memcmp(a->device, b->device, sizeof(a->device)) &&
           !memcmp(a->address, b->address, sizeof(a->address)) &&
           !memcmp(a->serial, b->serial, a->serial_size) && !memcmp(a->name, b->name, a->name_size);
}
static int failure(struct bt_bootstrap_client *c, int error, uint64_t now) {
    bt_bootstrap_client_close(c);
    c->error = error;
    c->retry_at =
        now > UINT64_MAX - BT_BOOTSTRAP_RETRY_MS ? UINT64_MAX : now + BT_BOOTSTRAP_RETRY_MS;
    return 0;
}
static int connected(struct bt_bootstrap_client *c) {
    c->connecting = 0;
    if (!cp_bt_channel_init(&c->channel, c->fd, CP_BT_CHANNEL_CLIENT, c->uid) ||
        !cp_bt_channel_offer(&c->channel, c->generation, &c->snapshot))
        return 0;
    return 1;
}
int bt_bootstrap_client_step(struct bt_bootstrap_client *c, uint64_t generation,
                             const struct cp_bt_bootstrap *b, uint64_t now) {
    if (!c)
        return 0;
    if (!now || (c->last_now && now < c->last_now))
        return failure(c, EINVAL, c->last_now);
    c->last_now = now;
    if (!b || !generation) {
        bt_bootstrap_client_close(c);
        return 0;
    }
    if (!cp_bt_bootstrap_valid(b) || generation < c->generation ||
        generation == c->blocked_generation)
        return failure(c, EINVAL, now);
    if (c->have_snapshot && generation == c->generation && !same(&c->snapshot, b)) {
        c->blocked_generation = generation;
        return failure(c, EPROTO, now);
    }
    if (!c->have_snapshot || generation > c->generation) {
        bt_bootstrap_client_close(c);
        c->generation = generation;
        c->snapshot = *b;
        c->have_snapshot = 1;
        c->retry_at = 0;
    }
    if (c->fd < 0) {
        if (now < c->retry_at)
            return 0;
        struct sockaddr_un address = {0};
        address.sun_family = AF_UNIX;
        strcpy(address.sun_path, c->path);
        c->fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (c->fd < 0)
            return failure(c, errno, now);
        int flags = fcntl(c->fd, F_GETFL, 0);
        if (flags < 0 || fcntl(c->fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
            fcntl(c->fd, F_SETFD, FD_CLOEXEC) < 0)
            return failure(c, errno, now);
        int result = connect(c->fd, (struct sockaddr *)&address, sizeof(address));
        if (result < 0 && errno != EINPROGRESS && errno != EAGAIN)
            return failure(c, errno, now);
        c->connecting = result < 0;
        c->retry_at = now > UINT64_MAX - BT_BOOTSTRAP_CONNECT_TIMEOUT_MS
                          ? UINT64_MAX
                          : now + BT_BOOTSTRAP_CONNECT_TIMEOUT_MS;
        if (!c->connecting && !connected(c))
            return failure(c, errno, now);
    }
    if (c->connecting) {
        if (now >= c->retry_at)
            return failure(c, ETIMEDOUT, now);
        struct pollfd event = {c->fd, POLLOUT, 0};
        int result = poll(&event, 1, 0);
        if (result < 0 && errno != EINTR)
            return failure(c, errno, now);
        if (result <= 0)
            return 0;
        int error = 0;
        socklen_t size = sizeof(error);
        if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0)
            return failure(c, errno, now);
        if (error || size != sizeof(error))
            return failure(c, error ? error : EPROTO, now);
        if (!connected(c))
            return failure(c, errno, now);
    }
    enum cp_bt_channel_state state = cp_bt_channel_pump(&c->channel, now);
    if (state == CP_BT_CHANNEL_FAILED)
        return failure(c, c->channel.error, now);
    if (state != CP_BT_CHANNEL_ACTIVE)
        return 0;
    c->error = 0;
    if (!c->channel.awaiting_heartbeat && now >= c->heartbeat_at &&
        cp_bt_channel_heartbeat(&c->channel))
        c->heartbeat_at = now > UINT64_MAX - CP_BT_HEARTBEAT_INTERVAL_MS
                              ? UINT64_MAX
                              : now + CP_BT_HEARTBEAT_INTERVAL_MS;
    return 1;
}
