#include "receiver_ipc.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <poll.h>
#include <time.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
void cv_wipe(void *p, unsigned long n) {
    volatile uint8_t *b = p;
    while (n--)
        *b++ = 0;
}
void cv_encode_request(uint8_t *p, const struct cv_request *r) {
    unsigned i;
    memset(p, 0, CV_REQUEST_BYTES);
    memcpy(p, CV_MAGIC, CV_MAGIC_BYTES);
    p[CV_MODE_OFFSET] = (uint8_t)r->mode;
    p[CV_PORT_OFFSET] = (uint8_t)(r->port >> 8);
    p[CV_PORT_OFFSET + 1] = (uint8_t)r->port;
    cp_ip_encode(p + CV_BIND_OFFSET, &r->bind);
    cp_ip_encode(p + CV_PEER_OFFSET, &r->peer);
    for (i = 0; i < sizeof(r->connection_id); i++)
        p[CV_CONNECTION_OFFSET + i] = (uint8_t)(r->connection_id >> (i * 8));
    memcpy(p + CV_KEY_OFFSET, r->key, CV_KEY_BYTES);
    memcpy(p + CV_IV_OFFSET, r->iv, CV_AES_BYTES);
}
int cv_decode_request(struct cv_request *r, const uint8_t *p) {
    unsigned i;
    memset(r, 0, sizeof(*r));
    if (memcmp(p, CV_MAGIC, CV_MAGIC_BYTES) || p[CV_RESERVED_OFFSET] ||
        (p[CV_MODE_OFFSET] != CV_AES_CTR && p[CV_MODE_OFFSET] != CV_CHACHA))
        return 0;
    r->mode = p[CV_MODE_OFFSET];
    r->port = (uint16_t)((unsigned)p[CV_PORT_OFFSET] << 8 | p[CV_PORT_OFFSET + 1]);
    if (!cp_ip_decode(&r->bind, p + CV_BIND_OFFSET) ||
        !cp_ip_decode(&r->peer, p + CV_PEER_OFFSET) || r->bind.version != r->peer.version) {
        return 0;
    }
    for (i = 0; i < sizeof(r->connection_id); i++)
        r->connection_id |= (uint64_t)p[CV_CONNECTION_OFFSET + i] << (i * 8);
    memcpy(r->key, p + CV_KEY_OFFSET, CV_KEY_BYTES);
    memcpy(r->iv, p + CV_IV_OFFSET, CV_AES_BYTES);
    return 1;
}
static long long milliseconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int wait_ready(int fd, short events, long long end, cv_progress_fn progress, void *context) {
    for (;;) {
        if (progress && !progress(context)) {
            errno = ECANCELED;
            return -1;
        }
        int left = (int)(end - milliseconds());
        struct pollfd f = {fd, events, 0};
        if (left <= 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        int slice = progress && left > CV_PROGRESS_INTERVAL_MS ? CV_PROGRESS_INTERVAL_MS : left;
        int rc = poll(&f, 1, slice);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc < 0)
            return -1;
        if (rc > 0)
            return 0;
    }
}
static int transfer(int fd, uint8_t *p, size_t n, int writing, long long end,
                    cv_progress_fn progress, void *context) {
    while (n) {
        if (wait_ready(fd, writing ? POLLOUT : POLLIN, end, progress, context))
            return -1;
        ssize_t k = writing ? send(fd, p, n, MSG_NOSIGNAL) : recv(fd, p, n, 0);
        if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (k <= 0)
            return -1;
        p += k;
        n -= (size_t)k;
    }
    return 0;
}
static int client_open(const char *path, const struct cv_request *r, uint16_t *port,
                       cv_progress_fn progress, void *context) {
    struct sockaddr_un a;
    uint8_t request[CV_REQUEST_BYTES], reply[CV_REPLY_BYTES];
    int fd = -1, flags, error;
    long long end = milliseconds() + CV_IPC_TIMEOUT_MS;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    if (!r || !port || strlen(path) >= sizeof(a.sun_path)) {
        errno = EINVAL;
        return -1;
    }
    strcpy(a.sun_path, path);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)))
        goto fail;
#endif
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        goto fail;
    }
    if (connect(fd, (struct sockaddr *)&a, sizeof(a))) {
        socklen_t size = sizeof(error);
        if (errno != EINPROGRESS)
            goto fail;
        if (wait_ready(fd, POLLOUT, end, progress, context))
            goto fail;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size))
            goto fail;
        if (error) {
            errno = error;
            goto fail;
        }
    }
    cv_encode_request(request, r);
    int bad = transfer(fd, request, sizeof(request), 1, end, progress, context);
    cv_wipe(request, sizeof(request));
    if (bad || transfer(fd, reply, sizeof(reply), 0, end, progress, context))
        goto fail;
    if (progress && !progress(context)) {
        errno = ECANCELED;
        goto fail;
    }
    if (r->mode == CV_PROBE && !memcmp(reply, CV_MAGIC, CV_MAGIC_BYTES) &&
        (reply[CV_STATUS_OFFSET] == CV_OK || reply[CV_STATUS_OFFSET] == CV_BUSY))
        return fd;
    if (memcmp(reply, CV_MAGIC, CV_MAGIC_BYTES) || reply[CV_STATUS_OFFSET] != CV_OK) {
        errno = reply[CV_STATUS_OFFSET] == CV_BUSY ? EADDRINUSE : EPROTO;
        goto fail;
    }
    *port =
        (uint16_t)((unsigned)reply[CV_REPLY_PORT_OFFSET] << 8 | reply[CV_REPLY_PORT_OFFSET + 1]);
    return fd;
fail:
    error = errno;
    close(fd);
    errno = error;
    return -1;
}

void cv_client_close(int fd) {
    if (fd < 0)
        return;
    shutdown(fd, SHUT_WR);
    long long end = milliseconds() + CV_IPC_TIMEOUT_MS;
    for (;;) {
        struct pollfd f = {fd, POLLIN, 0};
        int left = (int)(end - milliseconds());
        if (left <= 0)
            break;
        int rc = poll(&f, 1, left);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            break;
        uint8_t bytes[32];
        ssize_t n = recv(fd, bytes, sizeof(bytes), 0);
        if (n == 0)
            break;
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            break;
    }
    close(fd);
}

int cv_client_open_progress(const struct cv_request *r, uint16_t *port, int main_lane,
                            cv_progress_fn progress, void *context) {
    return client_open(main_lane ? CV_MAIN_CONTROL_PATH : CV_CONTROL_PATH, r, port, progress,
                       context);
}
int cv_client_splash(void) {
    struct cv_request request;
    uint16_t port = 0;
    memset(&request, 0, sizeof(request));
    request.mode = CV_SPLASH;
    return client_open(CV_SPLASH_CONTROL_PATH, &request, &port, NULL, NULL);
}

static int ready_path(const char *path) {
    struct cv_request probe;
    uint16_t port = 0;
    memset(&probe, 0, sizeof(probe));
    probe.mode = CV_PROBE;
    int fd = client_open(path, &probe, &port, NULL, NULL);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
}
int cv_client_ready(int main_lane) {
    return ready_path(main_lane ? CV_MAIN_CONTROL_PATH : CV_CONTROL_PATH);
}
int cv_client_splash_ready(void) {
    return ready_path(CV_SPLASH_CONTROL_PATH);
}
