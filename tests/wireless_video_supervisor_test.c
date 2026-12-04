#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_video_service/main_video/supervisor.h"
#include "../src/carplay_video_decoder/media.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
int vp_log(const char *format, ...) {
    (void)format;
    return 0;
}
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
static void delay(void) {
    struct timespec t = {0, 1000000};
    nanosleep(&t, NULL);
}
static int start(struct wvs_supervisor *s, const char *path, int log, unsigned seconds) {
    static unsigned starts;
    int f[2];
    unsigned i;
    unsigned char shared[32];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    if (++starts & 1u)
        assert(!fcntl(f[0], F_SETFD, FD_CLOEXEC));
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    assert(wvs_start(s, f[0], path, log, seconds, shared, UINT64_MAX, 8192, 0) == WVS_RUNNING);
    assert(fcntl(s->session.network, F_GETFD, 0) & FD_CLOEXEC);
    return f[1];
}
static void ready(struct wvs_supervisor *s) {
    unsigned i;
    for (i = 0; i < 2000 && !s->session.live.ready; i++) {
        assert(wvs_tick(s, i) == WVS_RUNNING);
        delay();
    }
    assert(s->session.live.ready);
}
static void terminal(struct wvs_supervisor *s, uint64_t now) {
    unsigned i;
    for (i = 0; i < 3000 && s->state != WVS_DONE && s->state != WVS_FAILED; i++) {
        wvs_tick(s, now + i);
        delay();
    }
    assert(s->state == WVS_DONE || s->state == WVS_FAILED);
    assert(!s->child.pid && s->session.network < 0 && s->session.live.fd < 0 &&
           !s->session.rx.codec.active);
}
int main(int argc, char **argv) {
    struct wvs_supervisor s;
    unsigned char wire[4096];
    size_t n;
    FILE *f;
    int net, log;
    unsigned i;
    if (argc == 6 && !strcmp(argv[1], "--live")) {
        assert(!strcmp(argv[4], "--display") && !strcmp(argv[5], "--no-overlay"));
        VPStream vp;
        uint8_t *out;
        size_t size;
        unsigned frames = 0;
        int rc;
        assert(!strcmp(argv[2], "--stream-fd=3"));
        if (!strcmp(argv[3], "--seconds=12"))
            return 7;
        if (!strcmp(argv[3], "--seconds=10")) {
            signal(SIGTERM, SIG_IGN);
            assert(write(3, "R", 1) == 1);
            for (;;)
                pause();
        }
        assert(!vp_stream_from_fd(&vp, 3));
        for (;;) {
            rc = vp_stream_next(&vp, &out, &size);
            if (rc == 3) {
                delay();
                continue;
            }
            if (rc == 0) {
                assert(size == 13);
                frames++;
                continue;
            }
            if (rc == 1)
                continue;
            break;
        }
        vp_stream_close(&vp);
        return rc == 2 && frames == 2 ? 0 : 8;
    }
    assert(argc == 3);
    log = open("/dev/null", O_WRONLY);
    assert(log >= 0);
    f = fopen(argv[2], "rb");
    assert(f);
    n = fread(wire, 1, sizeof(wire), f);
    assert(feof(f));
    fclose(f);
    net = start(&s, argv[1], log, 11);
    ready(&s);
    assert(write(net, wire, n) == (ssize_t)n);
    shutdown(net, SHUT_WR);
    terminal(&s, s.now + 1);
    assert(s.state == WVS_DONE && s.error == WVS_OK);
    close(net);
    wvs_cancel(&s, s.now);
    assert(wvs_tick(&s, s.now) == WVS_DONE);
    net = start(&s, argv[1], log, 12);
    terminal(&s, 1);
    assert(s.state == WVS_FAILED);
    close(net);
    net = start(&s, argv[1], log, 10);
    ready(&s);
    wvs_cancel(&s, s.now);
    assert(s.state == WVS_STOPPING && s.child.pid > 0 && !s.session.rx.codec.active);
    {
        struct pollfd p = {net, POLLIN, 0};
        char byte;
        assert(poll(&p, 1, 1000) == 1);
        assert(read(net, &byte, 1) == 0);
    }
    terminal(&s, s.now + 1001);
    assert(s.state == WVS_FAILED && s.error == WVS_CANCELLED && s.child.killed);
    close(net);
    /* Closing an owner reaps even a child ignoring TERM before returning. */
    net = start(&s, argv[1], log, 10);
    ready(&s);
    wvs_close(&s);
    assert(!s.active && !s.child.pid && s.child.killed && s.error == WVS_CANCELLED);
    assert(s.session.network < 0 && s.session.live.fd < 0 && !s.session.rx.codec.active);
    wvs_close(&s);
    close(net);
    net = start(&s, argv[1], log, 11);
    ready(&s);
    wire[n - 1] ^= 1;
    assert(write(net, wire, n) == (ssize_t)n);
    wire[n - 1] ^= 1;
    terminal(&s, s.now + 1);
    assert(s.state == WVS_FAILED && s.error == WVS_SESSION);
    close(net);
    /* A decoder ignoring shutdown after queued bytes reach its socket buffer. */
    net = start(&s, argv[1], log, 10);
    ready(&s);
    assert(write(net, wire, n) == (ssize_t)n);
    shutdown(net, SHUT_WR);
    for (i = 0; i < 10 && s.state == WVS_RUNNING; i++)
        wvs_tick(&s, s.now + 1);
    assert(s.state == WVS_WAIT_EXIT);
    wvs_tick(&s, s.now + 5000);
    assert(s.state == WVS_STOPPING && s.error == WVS_EXIT_TIMEOUT);
    terminal(&s, s.now + 1001);
    assert(s.child.killed);
    close(net);
    net = start(&s, argv[1], log, 10);
    ready(&s);
    wvs_tick(&s, s.now + 10);
    wvs_tick(&s, s.now - 1);
    assert(s.error == WVS_CLOCK);
    terminal(&s, s.now + 1001);
    close(net);
    {
        int pair[2];
        unsigned char key[32] = {0};
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
        assert(wvs_start(&s, pair[0], "/nonexistent/decoder", log, 11, key, 1, 8192, 0) ==
               WVS_FAILED);
        assert(s.error == WVS_LAUNCH && !s.child.pid && fcntl(pair[0], F_GETFD, 0) < 0);
        assert(!strcmp(s.start_operation, "decoder_launch") && s.start_errno == ENOENT);
        close(pair[1]);
    }
    {
        int pair[2];
        unsigned char key[32] = {0};
        assert(!pipe(pair));
        assert(wvs_start(&s, pair[0], argv[1], log, 11, key, 1, 8192, 0) == WVS_FAILED);
        assert(s.error == WVS_ARGUMENT && !s.child.pid && fcntl(pair[0], F_GETFD, 0) < 0);
        assert(!strcmp(s.start_operation, "getsockopt_so_type") && s.start_errno == ENOTSOCK);
        close(pair[1]);
    }
    {
        unsigned char key[32] = {0};
        errno = EDOM;
        assert(wvs_start(&s, -1, argv[1], log, 11, key, 1, 8192, 0) == WVS_FAILED);
        assert(!strcmp(s.start_operation, "network_fd") && s.start_errno == 0);
    }
    {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        unsigned char key[32] = {0};
        assert(fd >= 0);
        close(fd);
        assert(wvs_start(&s, fd, argv[1], log, 11, key, 1, 8192, 0) == WVS_FAILED);
        assert(!strcmp(s.start_operation, "fcntl_getfd") && s.start_errno == EBADF);
        fd = socket(AF_INET, SOCK_STREAM, 0);
        assert(fd >= 0);
        assert(wvs_start(&s, fd, argv[1], log, 11, key, 1, 8192, 0) == WVS_FAILED);
        assert(!strcmp(s.start_operation, "getpeername") && s.start_errno == ENOTCONN);
        assert(s.socket_type == SOCK_STREAM && s.socket_type_bytes == sizeof(int));
        assert(fcntl(fd, F_GETFD, 0) < 0);
    }
    {
        int pair[2];
        unsigned char key[32] = {0};
        assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
        errno = EDOM;
        assert(wvs_start(&s, pair[0], argv[1], log, 11, key, 1, 8192, 0) == WVS_FAILED);
        assert(!strcmp(s.start_operation, "socket_type") && s.start_errno == 0);
        assert(s.socket_type == SOCK_DGRAM && fcntl(pair[0], F_GETFD, 0) < 0);
        close(pair[1]);
    }
    for (i = 0; i < 4; ++i) {
        int pair[2];
        unsigned char key[32] = {0};
        const char *operation = i == 0   ? "network_log_alias"
                                : i == 1 ? "shared_key_missing"
                                         : "queue_capacity";
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
        errno = EDOM;
        assert(wvs_start(&s, pair[0], argv[1], i == 0 ? pair[0] : log, 11, i == 1 ? NULL : key, 1,
                         i == 2   ? 0
                         : i == 3 ? WSL_LIMIT + 1
                                  : 8192,
                         0) == WVS_FAILED);
        assert(!strcmp(s.start_operation, operation) && s.start_errno == 0);
        assert(s.error == WVS_ARGUMENT && !s.child.pid && fcntl(pair[0], F_GETFD, 0) < 0);
        close(pair[1]);
    }
    close(log);
    puts("Video supervisor: parser child, normal EOF/reap, early exit, fault propagation, "
         "cancellation, kill and exit deadline passed");
    return 0;
}
