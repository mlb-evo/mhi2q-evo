#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include "carplay_bt_channel.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static int fail(struct cp_bt_channel *c, int error) {
    c->error = error ? error : EPROTO;
    c->state = CP_BT_CHANNEL_FAILED;
    c->listener_ready = 0;
    memset(&c->listener, 0, sizeof(c->listener));
    errno = c->error;
    return 0;
}
int cp_bt_channel_init(struct cp_bt_channel *c, int fd, enum cp_bt_channel_role role, uid_t uid) {
    if (!c)
        return 0;
    memset(c, 0, sizeof(*c));
    c->fd = fd;
    c->role = role;
    c->admission_stage = "channel_arguments";
    if (role != CP_BT_CHANNEL_SERVER && role != CP_BT_CHANNEL_CLIENT)
        return fail(c, EINVAL);
    c->admission_stage = "channel_nonblocking";
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        return fail(c, errno);
    c->admission_stage = "channel_cloexec";
    flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0)
        return fail(c, errno);
#ifdef __APPLE__
    c->admission_stage = "channel_sigpipe";
    int enabled = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) < 0)
        return fail(c, errno);
#elif !defined(MSG_NOSIGNAL)
#error BT channel needs per-socket/per-send SIGPIPE suppression
#endif
    if (!cp_local_peer_identity_diagnostic(fd, uid, &c->peer, &c->admission_stage))
        return fail(c, errno);
    c->state = CP_BT_CHANNEL_READY;
    return 1;
}
int cp_bt_channel_wants_write(const struct cp_bt_channel *c) {
    return c && c->state != CP_BT_CHANNEL_FAILED && c->tx_at < c->tx_size;
}
static int queue(struct cp_bt_channel *c, enum cp_bt_opcode opcode, uint64_t generation,
                 const struct cp_bt_bootstrap *bootstrap, const struct cp_bt_listener *listener) {
    if (c->tx_at < c->tx_size || c->tx_sequence == UINT64_MAX)
        return 0;
    struct cp_bt_message message;
    memset(&message, 0, sizeof(message));
    message.opcode = opcode;
    message.generation = generation;
    message.sequence = c->tx_sequence + 1;
    if (bootstrap)
        message.bootstrap = *bootstrap;
    if (listener)
        message.listener = *listener;
    size_t size = cp_bt_encode(&message, c->tx, sizeof(c->tx));
    if (!size)
        return 0;
    ++c->tx_sequence;
    c->tx_size = size;
    c->tx_at = 0;
    return 1;
}
int cp_bt_channel_offer(struct cp_bt_channel *c, uint64_t generation,
                        const struct cp_bt_bootstrap *b) {
    if (!c || c->role != CP_BT_CHANNEL_CLIENT ||
        (c->state != CP_BT_CHANNEL_READY && c->state != CP_BT_CHANNEL_ACTIVE) ||
        c->awaiting_heartbeat || !generation || generation <= c->generation ||
        !cp_bt_bootstrap_valid(b) || !queue(c, CP_BT_OFFER, generation, b, NULL))
        return 0;
    c->bootstrap = *b;
    c->generation = generation;
    c->state = CP_BT_CHANNEL_WAIT_ACK;
    c->listener_ready = 0;
    memset(&c->listener, 0, sizeof(c->listener));
    return 1;
}
int cp_bt_channel_heartbeat(struct cp_bt_channel *c) {
    if (!c || c->role != CP_BT_CHANNEL_CLIENT || c->state != CP_BT_CHANNEL_ACTIVE ||
        c->awaiting_heartbeat || !queue(c, CP_BT_HEARTBEAT, c->generation, NULL, NULL))
        return 0;
    c->awaiting_heartbeat = 1;
    return 1;
}
static int receive(struct cp_bt_channel *c, const struct cp_bt_message *m) {
    if (c->rx_sequence == UINT64_MAX || m->sequence != c->rx_sequence + 1)
        return fail(c, EPROTO);
    if (c->role == CP_BT_CHANNEL_SERVER && m->opcode == CP_BT_OFFER &&
        (c->state == CP_BT_CHANNEL_READY || c->state == CP_BT_CHANNEL_ACTIVE) &&
        m->generation > c->generation) {
        c->bootstrap = m->bootstrap;
        c->generation = m->generation;
        c->state = CP_BT_CHANNEL_OFFERED;
        c->listener_ready = 0;
        memset(&c->listener, 0, sizeof(c->listener));
    } else if (c->role == CP_BT_CHANNEL_SERVER && m->opcode == CP_BT_HEARTBEAT &&
               c->state == CP_BT_CHANNEL_ACTIVE && m->generation == c->generation) {
        if (c->heartbeat_due)
            return fail(c, EPROTO);
        c->heartbeat_due = 1;
    } else if (c->role == CP_BT_CHANNEL_CLIENT && m->opcode == CP_BT_ACCEPTED &&
               c->state == CP_BT_CHANNEL_WAIT_ACK && m->generation == c->generation) {
        c->state = CP_BT_CHANNEL_ACTIVE;
    } else if (c->role == CP_BT_CHANNEL_CLIENT && m->opcode == CP_BT_HEARTBEAT &&
               c->state == CP_BT_CHANNEL_ACTIVE && c->awaiting_heartbeat &&
               m->generation == c->generation) {
        c->awaiting_heartbeat = 0;
    } else if (c->role == CP_BT_CHANNEL_CLIENT &&
               (m->opcode == CP_BT_LISTENING || m->opcode == CP_BT_WITHDRAWN) &&
               c->state == CP_BT_CHANNEL_ACTIVE && m->generation == c->generation) {
        unsigned ready = m->opcode == CP_BT_LISTENING;
        if (!cp_bt_listener_transition(&c->listener, c->listener_ready, &m->listener, ready))
            return fail(c, EPROTO);
        c->listener = m->listener;
        c->listener_ready = ready;
    } else
        return fail(c, EPROTO);
    c->rx_sequence = m->sequence;
    return 1;
}
int cp_bt_channel_listener(struct cp_bt_channel *c, const struct cp_bt_listener *listener,
                           unsigned ready) {
    if (!c || c->role != CP_BT_CHANNEL_SERVER || c->state != CP_BT_CHANNEL_ACTIVE ||
        c->heartbeat_due ||
        !cp_bt_listener_transition(&c->listener, c->listener_ready, listener, ready))
        return 0;
    struct cp_process_identity current;
    if (!cp_process_identity_read(c->peer.peer.pid, &current) ||
        !cp_process_identity_same(&current, &c->peer))
        return fail(c, EACCES);
    if (!queue(c, ready ? CP_BT_LISTENING : CP_BT_WITHDRAWN, c->generation, NULL, listener))
        return 0;
    c->listener = *listener;
    c->listener_ready = ready;
    return 1;
}
enum cp_bt_channel_state cp_bt_channel_pump(struct cp_bt_channel *c, uint64_t now) {
    if (!c || c->state == CP_BT_CHANNEL_FAILED)
        return CP_BT_CHANNEL_FAILED;
    if (!now || (c->last_now && now < c->last_now)) {
        fail(c, EINVAL);
        return c->state;
    }
    c->last_now = now;
    if (!c->last_rx)
        c->last_rx = now;
    if (now - c->last_rx >= CP_BT_LEASE_TIMEOUT_MS) {
        fail(c, ETIMEDOUT);
        return c->state;
    }
    if (c->heartbeat_due && c->tx_at == c->tx_size) {
        if (!queue(c, CP_BT_HEARTBEAT, c->generation, NULL, NULL)) {
            fail(c, ENOBUFS);
            return c->state;
        }
        c->heartbeat_due = 0;
    }
    while (cp_bt_channel_wants_write(c)) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        ssize_t size = send(c->fd, c->tx + c->tx_at, c->tx_size - c->tx_at, flags);
        if (size > 0)
            c->tx_at += (size_t)size;
        else if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            break;
        else {
            fail(c, size < 0 ? errno : EPIPE);
            return c->state;
        }
    }
    /* Bound work to one full frame per pump, including partial input retained
     * from earlier calls. No unbounded peer-controlled drain on this thread. */
    ssize_t size = recv(c->fd, c->rx + c->rx_size, sizeof(c->rx) - c->rx_size, 0);
    if (size > 0)
        c->rx_size += (size_t)size;
    else if (!size) {
        fail(c, ECONNRESET);
        return c->state;
    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        fail(c, errno);
        return c->state;
    }
    struct cp_bt_message message;
    size_t used;
    int result = cp_bt_decode(c->rx, c->rx_size, &message, &used);
    if (result == CP_BT_INVALID)
        fail(c, EPROTO);
    else if (result == CP_BT_COMPLETE && receive(c, &message)) {
        c->last_rx = now;
        memmove(c->rx, c->rx + used, c->rx_size - used);
        c->rx_size -= used;
    }
    return c->state;
}
int cp_bt_channel_accept(struct cp_bt_channel *c, uint64_t now) {
    if (!c || c->role != CP_BT_CHANNEL_SERVER ||
        cp_bt_channel_pump(c, now) != CP_BT_CHANNEL_OFFERED)
        return 0;
    struct cp_process_identity current;
    if (!cp_process_identity_read(c->peer.peer.pid, &current) ||
        !cp_process_identity_same(&current, &c->peer))
        return fail(c, EACCES);
    if (!queue(c, CP_BT_ACCEPTED, c->generation, NULL, NULL))
        return fail(c, ENOBUFS);
    c->state = CP_BT_CHANNEL_ACTIVE;
    return 1;
}
