#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "mfi_sap_session_client.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__QNXNTO__) && !defined(MSS_NATIVE_SPAWN)
#define MSS_NATIVE_SPAWN spawn
#endif
static void fail(struct mss_client *c, const char *stage, int error, uint64_t now) {
    if (!c->error) {
        c->error = error;
        c->stage = stage;
    }
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->busy = c->result = c->authenticated = 0;
    mss_wipe(c->tx, sizeof(c->tx));
    mss_wipe(c->rx, sizeof(c->rx));
    c->tx_size = c->tx_offset = c->rx_size = c->reply_size = 0;
    if (c->pid > 0 && !c->stopping) {
        c->stopping = 1;
        c->stop_ms = now < c->now_ms ? c->now_ms : now;
        kill(c->pid, SIGTERM);
    }
}
void mss_client_init(struct mss_client *c) {
    mss_wipe(c, sizeof(*c));
    c->fd = -1;
    c->stage = "not_started";
}
int mss_client_clear(struct mss_client *c) {
    if (c->pid > 0) {
        errno = EBUSY;
        return 0;
    }
    if (c->fd >= 0)
        close(c->fd);
    mss_client_init(c);
    return 1;
}
void mss_client_cancel(struct mss_client *c, uint64_t now) {
    fail(c, "cancelled", ECANCELED, now);
}
static int quiet_socket(int fd) {
#ifdef SO_NOSIGPIPE
    int one = 1;
    return setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#elif defined(MSG_NOSIGNAL)
    (void)fd;
    return 0;
#else
    (void)fd;
    errno = ENOTSUP;
    return -1;
#endif
}
int mss_client_start(struct mss_client *c, const char *path, uint64_t epoch, uint64_t now) {
    int pair[2] = {-1, -1}, moved[2] = {-1, -1}, error = 0;
    char *args[] = {(char *)path, MSS_WORKER_ARGUMENT, NULL};
    char *env[] = {"PATH=/mnt/app/armle/usr/bin:/usr/bin:/bin",
                   "LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/"
                   "lib/dll:/mnt/app/armle/usr/lib",
                   NULL};
    if (c->pid > 0 || c->fd >= 0) {
        errno = EBUSY;
        return 0;
    }
    mss_client_init(c);
    c->epoch = epoch;
    c->now_ms = now;
    c->next_request = 1;
    if (!path || path[0] != '/' || !epoch || !now) {
        error = EINVAL;
        goto done;
    }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) {
        error = errno;
        goto done;
    }
    for (unsigned i = 0; i < 2; ++i) {
        moved[i] = fcntl(pair[i], F_DUPFD, MSS_CHANNEL_FD + 1);
        if (moved[i] < 0 || fcntl(moved[i], F_SETFD, FD_CLOEXEC) < 0) {
            error = errno;
            goto done;
        }
    }
    close(pair[0]);
    close(pair[1]);
    pair[0] = pair[1] = -1;
    int flags = fcntl(moved[0], F_GETFL);
    if (flags < 0 || fcntl(moved[0], F_SETFL, flags | O_NONBLOCK) < 0 || quiet_socket(moved[0])) {
        error = errno;
        goto done;
    }
#ifdef MSS_NATIVE_SPAWN
    {
        const int map[] = {SPAWN_FDCLOSED, SPAWN_FDCLOSED, STDERR_FILENO, moved[1]};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        c->pid = MSS_NATIVE_SPAWN(path, sizeof(map) / sizeof(map[0]), map, &inherit, args, env);
        if (c->pid < 0) {
            error = errno;
            c->pid = 0;
        }
    }
#else
    {
        posix_spawn_file_actions_t actions;
        error = posix_spawn_file_actions_init(&actions);
        if (!error) {
            for (int fd = STDIN_FILENO; !error && fd <= STDOUT_FILENO; ++fd)
                if (fcntl(fd, F_GETFD) >= 0)
                    error = posix_spawn_file_actions_addclose(&actions, fd);
            if (!error)
                error = posix_spawn_file_actions_adddup2(&actions, moved[1], MSS_CHANNEL_FD);
            if (!error)
                error = posix_spawn_file_actions_addclose(&actions, moved[0]);
            if (!error)
                error = posix_spawn_file_actions_addclose(&actions, moved[1]);
            if (!error)
                error = posix_spawn(&c->pid, path, &actions, NULL, args, env);
            posix_spawn_file_actions_destroy(&actions);
        }
    }
#endif
done:
    for (unsigned i = 0; i < 2; ++i)
        if (pair[i] >= 0)
            close(pair[i]);
    if (moved[1] >= 0)
        close(moved[1]);
    if (error) {
        if (moved[0] >= 0)
            close(moved[0]);
        c->error = error;
        c->stage = "spawn_failed";
        errno = error;
        return 0;
    }
    c->fd = moved[0];
    c->stage = "idle";
    return 1;
}
int mss_client_request(struct mss_client *c, uint64_t epoch, enum mss_operation op,
                       const unsigned char *p, unsigned size, uint64_t now) {
    if (epoch != c->epoch) {
        fail(c, "stale_epoch", ESTALE, now);
        errno = ESTALE;
        return 0;
    }
    if (c->pid <= 0 || c->error || c->busy || c->closing || !c->next_request) {
        errno = EBUSY;
        return 0;
    }
    if (!now || now < c->now_ms || size > MSS_REQUEST_MAX || (!p && size) ||
        (op == MSS_EXCHANGE && (c->authenticated || size != MFI_SAP_REQUEST_SIZE || !p ||
                                p[0] != MFI_SAP_REQUEST_PREFIX)) ||
        (op == MSS_DECRYPT && (!c->authenticated || size != MSS_KEY_BYTES)) ||
        (op == MSS_CLOSE && size) || op < MSS_EXCHANGE || op > MSS_CLOSE) {
        errno = EINVAL;
        return 0;
    }
    mss_wipe(c->tx, sizeof(c->tx));
    mss_wipe(c->rx, sizeof(c->rx));
    c->expected = (struct mss_header){op, MSS_OK, c->next_request++, epoch, size};
    if (!mss_encode_header(c->tx, &c->expected)) {
        errno = EINVAL;
        return 0;
    }
    if (size)
        memcpy(c->tx + MSS_HEADER_BYTES, p, size);
    c->tx_size = MSS_HEADER_BYTES + size;
    c->tx_offset = c->rx_size = c->reply_size = c->result = 0;
    c->busy = 1;
    c->request_ms = c->now_ms = now;
    c->stage = "request";
    return 1;
}
static int parse(struct mss_client *c, uint64_t now) {
    struct mss_header reply;
    if (c->rx_size < MSS_HEADER_BYTES)
        return 1;
    if (!mss_decode_header(&reply, c->rx) || reply.epoch != c->epoch ||
        reply.request != c->expected.request || reply.operation != c->expected.operation ||
        reply.status != MSS_OK || c->tx_offset != c->tx_size ||
        (reply.operation == MSS_EXCHANGE &&
         (reply.length < MFI_SAP_RESPONSE_MIN || reply.length > MFI_SAP_RESPONSE_MAX)) ||
        (reply.operation == MSS_DECRYPT && reply.length != MSS_KEY_BYTES) ||
        (reply.operation == MSS_CLOSE && reply.length)) {
        fail(c, "reply_header", EPROTO, now);
        return 0;
    }
    unsigned size = MSS_HEADER_BYTES + reply.length;
    if (c->rx_size > size) {
        fail(c, "reply_trailing_bytes", EPROTO, now);
        return 0;
    }
    if (c->rx_size == size) {
        c->reply_size = reply.length;
        c->result = 1;
        c->busy = 0;
        c->closing = reply.operation == MSS_CLOSE;
        if (c->closing)
            c->authenticated = 0;
        if (reply.operation == MSS_EXCHANGE)
            c->authenticated = 1;
        mss_wipe(c->tx, sizeof(c->tx));
        c->stage = "complete";
    }
    return 1;
}
int mss_client_poll(struct mss_client *c, uint64_t epoch, uint64_t now) {
    if (epoch != c->epoch)
        fail(c, "stale_epoch", ESTALE, now);
    if (!now || now < c->now_ms)
        fail(c, "clock", EINVAL, now);
    else
        c->now_ms = now;
    if ((c->busy || c->closing) && now >= c->request_ms &&
        now - c->request_ms >= MSS_REQUEST_TIMEOUT_MS)
        fail(c, "deadline", ETIMEDOUT, now);
    if (!c->error && c->busy && c->tx_offset < c->tx_size) {
#ifdef MSG_NOSIGNAL
        int flags = MSG_NOSIGNAL;
#else
        int flags = 0; /* quiet_socket selected SO_NOSIGPIPE on this platform. */
#endif
        ssize_t n = send(c->fd, c->tx + c->tx_offset, c->tx_size - c->tx_offset, flags);
        if (n > 0)
            c->tx_offset += (unsigned)n;
        else if (!n || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            fail(c, "send", n ? errno : EIO, now);
    }
    for (unsigned i = 0; !c->error && !c->result && c->fd >= 0 && i < MSS_IO_PER_TICK; ++i) {
        ssize_t n = recv(c->fd, c->rx + c->rx_size, sizeof(c->rx) - c->rx_size, 0);
        if (n > 0) {
            if (!c->busy) {
                fail(c, "unsolicited_reply", EPROTO, now);
                break;
            }
            c->rx_size += (unsigned)n;
            if (!parse(c, now))
                break;
        } else if (!n) {
            fail(c, "reply_eof", EPIPE, now);
        } else if (errno == EINTR)
            continue;
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;
        else
            fail(c, "recv", errno, now);
    }
    if (c->pid > 0) {
        if (c->stopping && now >= c->stop_ms && now - c->stop_ms >= MSS_STOP_GRACE_MS)
            kill(c->pid, SIGKILL);
        pid_t got = waitpid(c->pid, &c->child_status, WNOHANG);
        if (got == c->pid) {
            c->pid = 0;
            if (!c->closing || !c->result || !WIFEXITED(c->child_status) ||
                WEXITSTATUS(c->child_status))
                fail(c, "child_exit", EPIPE, now);
            if (c->fd >= 0)
                close(c->fd);
            c->fd = -1;
        } else if (got < 0 && errno != EINTR) {
            int error = errno;
            if (error == ECHILD)
                c->pid = 0;
            fail(c, "waitpid", error, now);
        }
    }
    if (c->error)
        return c->pid > 0 ? 0 : -1;
    return c->result && (!c->closing || !c->pid) ? 1 : 0;
}
int mss_client_result(const struct mss_client *c, const unsigned char **p, unsigned *n) {
    if (!c->result || c->error || (c->closing && c->pid) || !p || !n)
        return 0;
    *p = c->rx + MSS_HEADER_BYTES;
    *n = c->reply_size;
    return 1;
}

void mss_client_discard_result(struct mss_client *c) {
    if (c->busy || c->closing)
        return;
    mss_wipe(c->rx, sizeof(c->rx));
    c->rx_size = c->reply_size = c->result = 0;
}
