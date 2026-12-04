#ifndef CARPLAY_SESSION_IO_H
#define CARPLAY_SESSION_IO_H
#include <stddef.h>
/* Shared nonblocking channel I/O for USB and WLAN control/event sockets.
 * Buffers stay owned by the transport; encryption, framing and diagnostics
 * remain transport policy. EAGAIN/EWOULDBLOCK/EINTR are retried later. */
enum cp_io { CP_IO_DONE, CP_IO_AGAIN, CP_IO_CLOSED, CP_IO_ERROR };
/* One send/recv call; *moved is the byte count on CP_IO_DONE and *error the
 * errno on CP_IO_ERROR (0 otherwise). */
enum cp_io cp_io_send(int fd, const void *, size_t, int flags, size_t *moved, int *error);
enum cp_io cp_io_recv(int fd, void *, size_t capacity, size_t *moved, int *error);
/* Move unsent bytes [*sent, *used) to the front of the output buffer. */
void cp_io_compact(unsigned char *, size_t *used, size_t *sent);
/* Compact, then append n bytes; 0 if they do not fit (unsent bytes kept). */
int cp_io_append(unsigned char *, size_t capacity, size_t *used, size_t *sent, const void *,
                 size_t n);
/* Drop n handled input bytes from the front and wipe the freed tail. */
void cp_io_consume(unsigned char *, size_t capacity, size_t *used, size_t n);
#endif
