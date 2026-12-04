#include "audio_ipc.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
void wai_init(struct wai_message *m, enum wai_op op, uint64_t generation) {
    memset(m, 0, sizeof(*m));
    m->magic = WAI_MAGIC;
    m->version = WAI_VERSION;
    m->op = op;
    m->generation = generation;
    m->lane = WAI_SERVICE_LANE;
}
int64_t wai_difference(uint32_t a, uint32_t b) {
    uint32_t n = a - b;
    return n >= WAI_TIMESTAMP_HALF ? (int64_t)n - WAI_TIMESTAMP_MODULUS : n;
}
int wai_nonblock(int fd) {
    return wai_configure(fd, NULL);
}
int wai_configure(int fd, const char **operation) {
    int flags;
    int capacity = (int)(sizeof(struct wai_message) * WAI_KERNEL_SLOTS);
    /* Bound control IPC independently of UDP and driver buffering. */
    if (operation)
        *operation = "ipc_get_flags";
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return 0;
    if (operation)
        *operation = "ipc_send_buffer";
    if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)))
        return 0;
    if (operation)
        *operation = "ipc_receive_buffer";
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &capacity, sizeof(capacity)))
        return 0;
    if (operation)
        *operation = "ipc_nonblock";
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        return 0;
    if (operation)
        *operation = "ipc_cloexec";
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
        return 0;
    if (operation)
        *operation = "ready";
    return 1;
}
int wai_send(int fd, const struct wai_message *m) {
    ssize_t n;
    size_t bytes;
    if (!m || m->size > sizeof(m->payload))
        return -1;
    bytes = WAI_HEADER_BYTES + m->size;
    n = send(fd, m, bytes, 0);
    if (n == (ssize_t)bytes)
        return 1;
    return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ENOBUFS)
               ? 0
               : -1;
}
int wai_receive(int fd, struct wai_message *m, uint64_t generation) {
    unsigned char bytes[sizeof(*m) + 1];
    ssize_t n;
    if (!m)
        return -1;
    memset(m, 0, sizeof(*m));
    n = recv(fd, bytes, sizeof(bytes), 0);
    if (n < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
    if (n < (ssize_t)WAI_HEADER_BYTES || n > (ssize_t)sizeof(*m)) {
        crypto_wipe(bytes, sizeof(bytes));
        return -1;
    }
    memset(m, 0, sizeof(*m));
    memcpy(m, bytes, (size_t)n);
    crypto_wipe(bytes, sizeof(bytes));
    return m->magic == WAI_MAGIC && m->version == WAI_VERSION && m->generation == generation &&
                   m->size <= sizeof(m->payload) && (size_t)n == WAI_HEADER_BYTES + m->size
               ? 1
               : -1;
}
