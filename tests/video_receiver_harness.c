/* Real receive module in a separate process; fake decoder consumes private APV1.
 * The full controller/socketpair/spawn path has a separate integration test. */
#include "../src/carplay_video_service/receiver.h"
#include "../src/common/async_log.h"
#include <sys/socket.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <poll.h>
#include <stdlib.h>
static volatile sig_atomic_t stopping;
static void stop(int sig) {
    (void)sig;
    stopping = 1;
}
int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    if (cp_log_start(STDERR_FILENO, "VS") || atexit(cp_log_stop))
        return 1;
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    signal(SIGPIPE, SIG_IGN);
    VSReceiver *r = vs_receiver_open();
    if (!r)
        return 1;
    int fd = -1;
    FILE *out = NULL;
    uint64_t epoch = 0;
    int view_requested = 0;
    while (!stopping) {
        uint64_t current = vs_receiver_active_epoch(r);
        if (current != epoch) {
            if (fd >= 0)
                close(fd);
            fd = -1;
            if (out)
                fclose(out);
            out = NULL;
            epoch = current;
            view_requested = 0;
            if (epoch) {
                fd = vs_receiver_attach_decoder(r, epoch);
                if (fd < 0)
                    break;
                out = fopen(argv[1], "wb");
                if (!out)
                    break;
                fcntl(fd, F_SETFL, O_NONBLOCK);
                if (send(fd, "R", 1, 0) != 1)
                    break;
            }
        }
        if (fd >= 0 && !view_requested && vs_receiver_video_epoch(r) == epoch) {
            if (send(fd, "S", 1, 0) != 1)
                break;
            view_requested = 1;
        }
        struct pollfd p = {fd, POLLIN, 0};
        poll(&p, 1, 10);
        if (fd >= 0 && (p.revents & POLLIN)) {
            uint8_t bytes[65536];
            ssize_t n = recv(fd, bytes, sizeof(bytes), 0);
            if (n > 0) {
                fwrite(bytes, 1, (size_t)n, out);
                fflush(out);
            } else if (n == 0) {
                close(fd);
                fd = -1;
            }
        }
    }
    if (fd >= 0)
        close(fd);
    if (out)
        fclose(out);
    vs_receiver_close(r);
    return 0;
}
