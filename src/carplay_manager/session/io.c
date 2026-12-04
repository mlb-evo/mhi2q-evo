#include "io.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
static enum cp_io classify(long n, size_t *moved, int *error) {
    *moved = 0;
    *error = 0;
    if (n > 0) {
        *moved = (size_t)n;
        return CP_IO_DONE;
    }
    if (!n) {
        return CP_IO_CLOSED;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return CP_IO_AGAIN;
    }
    *error = errno;
    return CP_IO_ERROR;
}
enum cp_io cp_io_send(int fd, const void *p, size_t n, int flags, size_t *moved, int *error) {
    return classify((long)send(fd, p, n, flags), moved, error);
}
enum cp_io cp_io_recv(int fd, void *p, size_t capacity, size_t *moved, int *error) {
    return classify((long)recv(fd, p, capacity, 0), moved, error);
}
void cp_io_compact(unsigned char *buffer, size_t *used, size_t *sent) {
    if (*sent) {
        memmove(buffer, buffer + *sent, *used - *sent);
        *used -= *sent;
        *sent = 0;
    }
}
int cp_io_append(unsigned char *buffer, size_t capacity, size_t *used, size_t *sent, const void *p,
                 size_t n) {
    cp_io_compact(buffer, used, sent);
    if (n > capacity - *used) {
        return 0;
    }
    memcpy(buffer + *used, p, n);
    *used += n;
    return 1;
}
void cp_io_consume(unsigned char *buffer, size_t capacity, size_t *used, size_t n) {
    *used -= n;
    memmove(buffer, buffer + n, *used);
    crypto_wipe(buffer + *used, capacity - *used);
}
