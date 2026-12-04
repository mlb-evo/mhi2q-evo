#include "../src/carplay_manager/session/io.h"
#include <assert.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
int main(void) {
    unsigned char out[8], in[8];
    size_t used = 0, sent = 0, n;
    int error, fds[2];
    /* Append compacts sent bytes first and refuses what does not fit. */
    assert(cp_io_append(out, sizeof(out), &used, &sent, "abcdef", 6) && used == 6);
    sent = 4;
    assert(cp_io_append(out, sizeof(out), &used, &sent, "ghijkl", 6));
    assert(used == 8 && !sent && !memcmp(out, "efghijkl", 8));
    assert(!cp_io_append(out, sizeof(out), &used, &sent, "m", 1) && used == 8);
    /* Consume drops handled input and wipes the freed tail. */
    memcpy(in, "12345678", 8);
    size_t in_used = 8;
    cp_io_consume(in, sizeof(in), &in_used, 3);
    assert(in_used == 5 && !memcmp(in, "45678", 5) && !in[5] && !in[7]);
    /* Socket results: data, retry, closed. */
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, fds));
    assert(fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) | O_NONBLOCK) >= 0);
    assert(cp_io_recv(fds[1], in, sizeof(in), &n, &error) == CP_IO_AGAIN && !n && !error);
    assert(cp_io_send(fds[0], "xyz", 3, 0, &n, &error) == CP_IO_DONE && n == 3 && !error);
    assert(cp_io_recv(fds[1], in, sizeof(in), &n, &error) == CP_IO_DONE && n == 3);
    assert(!memcmp(in, "xyz", 3));
    close(fds[0]);
    assert(cp_io_recv(fds[1], in, sizeof(in), &n, &error) == CP_IO_CLOSED && !n);
    close(fds[1]);
    assert(cp_io_recv(-1, in, sizeof(in), &n, &error) == CP_IO_ERROR && error);
    return 0;
}
