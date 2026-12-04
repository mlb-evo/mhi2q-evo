#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include "carplay_session_channel.h"
#include "local_peer.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int fail(struct cp_session_channel *c, int error) {
    c->error = error;
    c->state = CP_SESSION_CHANNEL_FAILED;
    c->listener_ready = 0;
    memset(&c->listener, 0, sizeof(c->listener));
    errno = error;
    return 0;
}
static int prepare(struct cp_session_channel *c, int fd, enum cp_session_channel_role role) {
    int flags;
    memset(c, 0, sizeof(*c));
    c->fd = fd;
    c->role = role;
    c->wire_size = CP_SESSION_WIRE_BYTES;
    c->state = CP_SESSION_CHANNEL_EXCHANGING;
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        return fail(c, errno);
    flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0)
        return fail(c, errno);
#if defined(__APPLE__)
    {
        int enabled = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) < 0)
            return fail(c, errno);
    }
#elif !defined(MSG_NOSIGNAL)
#error Session channel requires per-socket or per-send SIGPIPE suppression
#endif
    return 1;
}
int cp_session_channel_server(struct cp_session_channel *c, int fd,
                              const struct cp_session_descriptor *d, uid_t uid) {
    if (!c)
        return 0;
    if (!prepare(c, fd, CP_SESSION_CHANNEL_SERVER))
        return 0;
    if (!cp_session_descriptor_valid(d) || d->pid > INT_MAX || uid == (uid_t)-1)
        return fail(c, EINVAL);
    if (!cp_local_peer_matches(fd, (pid_t)d->pid, uid))
        return fail(c, errno);
    c->descriptor = *d;
    if (cp_session_descriptor_encode(d, c->wire, c->wire_size) != c->wire_size)
        return fail(c, EPROTO);
    return 1;
}
static void put_owner(unsigned char *p, uint64_t value, unsigned size) {
    while (size) {
        p[--size] = (unsigned char)value;
        value >>= CP_BT_OCTET_BITS;
    }
}
static uint64_t get_owner(const unsigned char *p, unsigned size) {
    uint64_t value = 0;
    while (size--)
        value = (value << CP_BT_OCTET_BITS) | *p++;
    return value;
}
int cp_session_bootstrap_valid(const struct cp_session_bootstrap *b) {
    return b && b->owner_pid > 1 && b->owner_pid <= INT_MAX && b->owner_uid != UINT32_MAX &&
           b->owner_gid != UINT32_MAX && b->owner_birth && cp_bt_bootstrap_valid(&b->bootstrap);
}
int cp_session_channel_server_bootstrap(struct cp_session_channel *c, int fd,
                                        const struct cp_session_descriptor *d, uid_t uid,
                                        const struct cp_session_bootstrap *b) {
    if (!cp_session_channel_server(c, fd, d, uid))
        return 0;
    if (d->transport != CP_SESSION_WLAN || !cp_session_bootstrap_valid(b))
        return fail(c, EINVAL);
    struct cp_bt_message message;
    memset(&message, 0, sizeof(message));
    message.opcode = CP_BT_OFFER;
    message.generation = d->generation;
    message.sequence = CP_SESSION_BOOTSTRAP_SEQUENCE;
    message.bootstrap = b->bootstrap;
    c->wire_size = CP_SESSION_BOOTSTRAP_WIRE_BYTES;
    memcpy(c->wire, CP_SESSION_BOOTSTRAP_MAGIC, CP_SESSION_MAGIC_BYTES);
    put_owner(c->wire + CP_SESSION_OWNER_PID_OFFSET, b->owner_pid, CP_SESSION_SCALAR_BYTES);
    put_owner(c->wire + CP_SESSION_OWNER_UID_OFFSET, b->owner_uid, CP_SESSION_SCALAR_BYTES);
    put_owner(c->wire + CP_SESSION_OWNER_GID_OFFSET, b->owner_gid, CP_SESSION_SCALAR_BYTES);
    put_owner(c->wire + CP_SESSION_OWNER_BIRTH_OFFSET, b->owner_birth, CP_SESSION_IDENTITY_BYTES);
    if (!cp_bt_encode(&message, c->wire + CP_SESSION_BOOTSTRAP_OFFSET, CP_BT_FRAME_MAX_BYTES))
        return fail(c, EPROTO);
    c->has_bootstrap = 1;
    c->bootstrap = *b;
    return 1;
}
static int decode_offer(struct cp_session_channel *c) {
    unsigned char base[CP_SESSION_WIRE_BYTES];
    memcpy(base, c->wire, sizeof(base));
    if (c->wire_size == CP_SESSION_BOOTSTRAP_WIRE_BYTES)
        memcpy(base, CP_SESSION_MAGIC, CP_SESSION_MAGIC_BYTES);
    if (!cp_session_descriptor_decode(base, sizeof(base), &c->descriptor) ||
        c->descriptor.pid != (uint32_t)getpid())
        return 0;
    if (c->wire_size == CP_SESSION_WIRE_BYTES)
        return 1;
    if (c->descriptor.transport != CP_SESSION_WLAN)
        return 0;
    struct cp_bt_message message;
    size_t used;
    if (cp_bt_decode(c->wire + CP_SESSION_BOOTSTRAP_OFFSET, CP_BT_FRAME_MAX_BYTES, &message,
                     &used) != CP_BT_COMPLETE ||
        message.opcode != CP_BT_OFFER || message.sequence != CP_SESSION_BOOTSTRAP_SEQUENCE ||
        message.generation != c->descriptor.generation)
        return 0;
    for (size_t i = CP_SESSION_BOOTSTRAP_OFFSET + used; i < c->wire_size; ++i)
        if (c->wire[i])
            return 0;
    struct cp_session_bootstrap *b = &c->bootstrap;
    b->owner_pid = get_owner(c->wire + CP_SESSION_OWNER_PID_OFFSET, CP_SESSION_SCALAR_BYTES);
    b->owner_uid = get_owner(c->wire + CP_SESSION_OWNER_UID_OFFSET, CP_SESSION_SCALAR_BYTES);
    b->owner_gid = get_owner(c->wire + CP_SESSION_OWNER_GID_OFFSET, CP_SESSION_SCALAR_BYTES);
    b->owner_birth = get_owner(c->wire + CP_SESSION_OWNER_BIRTH_OFFSET, CP_SESSION_IDENTITY_BYTES);
    b->bootstrap = message.bootstrap;
    if (!cp_session_bootstrap_valid(b))
        return 0;
    c->has_bootstrap = 1;
    return 1;
}
int cp_session_channel_client(struct cp_session_channel *c, int fd, pid_t pid, uid_t uid) {
    if (!c)
        return 0;
    if (!prepare(c, fd, CP_SESSION_CHANNEL_CLIENT))
        return 0;
    if (pid <= 1 || getppid() != pid || uid == (uid_t)-1)
        return fail(c, EACCES);
    if (!cp_local_peer_matches(fd, pid, uid))
        return fail(c, errno);
    return 1;
}
int cp_session_channel_wants_write(const struct cp_session_channel *c) {
    return c && c->state != CP_SESSION_CHANNEL_FAILED &&
           ((c->sent < c->wire_size &&
             (c->role == CP_SESSION_CHANNEL_SERVER || c->state == CP_SESSION_CHANNEL_CONFIRMING)) ||
            (c->state == CP_SESSION_CHANNEL_ACTIVE && c->role == CP_SESSION_CHANNEL_CLIENT &&
             c->status_sent < c->status_size));
}
int cp_session_channel_listener(struct cp_session_channel *c, unsigned port,
                                const unsigned char *public_key, unsigned ready) {
    if (!c || c->role != CP_SESSION_CHANNEL_CLIENT || c->state != CP_SESSION_CHANNEL_ACTIVE ||
        !c->has_bootstrap || ready > 1 ||
        c->status_sent < c->status_size || c->listener_sequence == UINT64_MAX ||
        (ready && !public_key) || (!ready && (port || public_key)))
        return 0;
    struct cp_bt_message message;
    memset(&message, 0, sizeof(message));
    message.opcode = ready ? CP_BT_LISTENING : CP_BT_WITHDRAWN;
    message.generation = c->descriptor.generation;
    message.sequence = c->listener_sequence + 1;
    message.listener.pid = c->descriptor.pid;
    message.listener.launch = c->descriptor.launch;
    message.listener.port = port;
    if (ready)
        memcpy(message.listener.public_key, public_key, sizeof(message.listener.public_key));
    if (!cp_bt_listener_transition(&c->listener, c->listener_ready, &message.listener, ready))
        return 0;
    size_t size = cp_bt_encode(&message, c->status_tx, sizeof(c->status_tx));
    if (size != CP_BT_LISTENER_WIRE_BYTES)
        return 0;
    c->listener_sequence = message.sequence;
    c->listener = message.listener;
    c->listener_ready = ready;
    c->status_sent = 0;
    c->status_size = size;
    return 1;
}
/* Server only. One status per pump, bounded and bound to the authenticated
 * launch descriptor. An ACK and first status may arrive in one socket read. */
static enum cp_session_channel_state receive_status(struct cp_session_channel *c) {
    ssize_t n = recv(c->fd, c->status_rx + c->status_received,
                     sizeof(c->status_rx) - c->status_received, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return c->state;
    if (n <= 0) {
        fail(c, n < 0 ? errno : ECONNRESET);
        return c->state;
    }
    c->status_received += (size_t)n;
    if (c->status_received < sizeof(c->status_rx))
        return c->state;
    struct cp_bt_message message;
    size_t used;
    if (cp_bt_decode(c->status_rx, c->status_received, &message, &used) != CP_BT_COMPLETE ||
        used != c->status_received ||
        (message.opcode != CP_BT_LISTENING && message.opcode != CP_BT_WITHDRAWN) ||
        message.generation != c->descriptor.generation || c->listener_sequence == UINT64_MAX ||
        message.sequence != c->listener_sequence + 1 || message.listener.pid != c->descriptor.pid ||
        message.listener.launch != c->descriptor.launch ||
        !cp_bt_listener_transition(&c->listener, c->listener_ready, &message.listener,
                                   message.opcode == CP_BT_LISTENING)) {
        fail(c, EPROTO);
        return c->state;
    }
    c->listener_sequence = message.sequence;
    c->listener = message.listener;
    c->listener_ready = message.opcode == CP_BT_LISTENING;
    c->status_received = 0;
    return c->state;
}
int cp_session_channel_confirm(struct cp_session_channel *c) {
    if (!c || c->role != CP_SESSION_CHANNEL_CLIENT || c->state != CP_SESSION_CHANNEL_OFFERED)
        return 0;
    c->state = CP_SESSION_CHANNEL_CONFIRMING;
    return 1;
}
enum cp_session_channel_state cp_session_channel_pump(struct cp_session_channel *c) {
    unsigned char input[CP_SESSION_BOOTSTRAP_WIRE_BYTES + 1];
    if (!c)
        return CP_SESSION_CHANNEL_FAILED;
    if (c->state == CP_SESSION_CHANNEL_FAILED)
        return c->state;
    while (c->sent < c->wire_size && cp_session_channel_wants_write(c)) {
        ssize_t n;
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        n = send(c->fd, c->wire + c->sent, c->wire_size - c->sent, flags);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            fail(c, errno);
            return c->state;
        }
        if (!n) {
            fail(c, EPIPE);
            return c->state;
        }
        c->sent += (size_t)n;
        if (c->role == CP_SESSION_CHANNEL_CLIENT && c->sent == c->wire_size)
            c->state = CP_SESSION_CHANNEL_ACTIVE;
    }
    while (c->state == CP_SESSION_CHANNEL_ACTIVE && c->role == CP_SESSION_CHANNEL_CLIENT &&
           c->status_sent < c->status_size) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        ssize_t n =
            send(c->fd, c->status_tx + c->status_sent, c->status_size - c->status_sent, flags);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            break;
        if (n <= 0) {
            fail(c, n < 0 ? errno : EPIPE);
            return c->state;
        }
        c->status_sent += (size_t)n;
    }
    for (;;) {
        if (c->role == CP_SESSION_CHANNEL_SERVER && c->has_bootstrap &&
            c->state == CP_SESSION_CHANNEL_ACTIVE)
            return receive_status(c);
        size_t remaining = c->wire_size - c->received;
        size_t capacity = remaining + 1;
        if (c->role == CP_SESSION_CHANNEL_SERVER && c->has_bootstrap && remaining)
            capacity = remaining;
        if (c->role == CP_SESSION_CHANNEL_CLIENT && !c->received)
            capacity = remaining;
        else if (c->role == CP_SESSION_CHANNEL_CLIENT && c->received < CP_SESSION_WIRE_BYTES)
            capacity = CP_SESSION_WIRE_BYTES - c->received;
        ssize_t n = recv(c->fd, input, capacity, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return c->state;
            fail(c, errno);
            return c->state;
        }
        if (!n) {
            fail(c, ECONNRESET);
            return c->state;
        }
        if ((size_t)n > c->wire_size - c->received) {
            fail(c, EPROTO);
            return c->state;
        }
        if (c->role == CP_SESSION_CHANNEL_SERVER) {
            if (memcmp(input, c->wire + c->received, (size_t)n)) {
                fail(c, EPROTO);
                return c->state;
            }
        } else {
            memcpy(c->wire + c->received, input, (size_t)n);
        }
        c->received += (size_t)n;
        if (c->received == CP_SESSION_WIRE_BYTES && c->role == CP_SESSION_CHANNEL_CLIENT &&
            c->wire_size == CP_SESSION_WIRE_BYTES &&
            !memcmp(c->wire, CP_SESSION_BOOTSTRAP_MAGIC, CP_SESSION_MAGIC_BYTES)) {
            c->wire_size = CP_SESSION_BOOTSTRAP_WIRE_BYTES;
            continue;
        }
        if (c->received == c->wire_size) {
            if (c->role == CP_SESSION_CHANNEL_SERVER) {
                if (c->sent != c->wire_size) {
                    fail(c, EPROTO);
                    return c->state;
                }
                c->state = CP_SESSION_CHANNEL_ACTIVE;
            } else {
                if (!decode_offer(c)) {
                    fail(c, EPROTO);
                    return c->state;
                }
                c->state = CP_SESSION_CHANNEL_OFFERED;
            }
        }
    }
}
