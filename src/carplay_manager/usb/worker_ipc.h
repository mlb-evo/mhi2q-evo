#ifndef CM_USB_WORKER_IPC_H
#define CM_USB_WORKER_IPC_H
#include "../../common/iap2/iap2_core.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
/* Private per-worker connected datagrams. The original four-byte milestones
 * precede this protocol; no application bytes precede the parent's HELLO. */
#define CUA_MAGIC 0x43554131u
#define CUA_VERSION 2u
#define CUA_SLOTS 8u
/* Local diagnostic cadence; independent of transport deadlines. */
#define CUA_DIAGNOSTIC_INTERVAL_MS 10000u
enum cua_op { CUA_HELLO = 1, CUA_READY, CUA_CONTROL, CUA_FILE, CUA_SENT, CUA_IDENTITY };
enum { CUA_IDENTITY_WAIT_MS = 5000 };
struct cua_vehicle_identity {
    uint32_t available, engine;
};
struct cua_capabilities {
    uint32_t status_fields, location_fields;
};
struct cua_message {
    uint32_t magic, version, op, size, token, session;
    unsigned char payload[IAP2_CORE_CSM];
};
#define CUA_HEADER_BYTES offsetof(struct cua_message, payload)
static inline int cua_configure(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    int capacity = (int)(sizeof(struct cua_message) * CUA_SLOTS);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0 &&
           fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0 &&
           !setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) &&
           !setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &capacity, sizeof(capacity));
}
static inline int cua_send(int fd, unsigned op, unsigned token, unsigned session,
                           const unsigned char *p, unsigned n) {
    struct cua_message m;
    if (n > sizeof(m.payload) || (n && !p)) {
        return -1;
    }
    memset(&m, 0, CUA_HEADER_BYTES);
    m.magic = CUA_MAGIC;
    m.version = CUA_VERSION;
    m.op = op;
    m.token = token;
    m.session = session;
    m.size = n;
    if (n) {
        memcpy(m.payload, p, n);
    }
    ssize_t sent = send(fd, &m, CUA_HEADER_BYTES + n, 0);
    if (sent == (ssize_t)(CUA_HEADER_BYTES + n)) {
        return 1;
    }
    return sent < 0 &&
                   (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ENOBUFS)
               ? 0
               : -1;
}
static inline int cua_receive(int fd, struct cua_message *m) {
    unsigned char wire[sizeof(*m) + 1];
    ssize_t n = recv(fd, wire, sizeof(wire), 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        return 0;
    }
    if (n < (ssize_t)CUA_HEADER_BYTES || n > (ssize_t)sizeof(*m)) {
        return -1;
    }
    memcpy(m, wire, (size_t)n);
    return m->magic == CUA_MAGIC && m->version == CUA_VERSION && m->size <= sizeof(m->payload) &&
                   n == (ssize_t)(CUA_HEADER_BYTES + m->size)
               ? 1
               : -1;
}
#endif
