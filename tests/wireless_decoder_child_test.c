#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_video_service/main_video/decoder_child.h"
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include <poll.h>
static void reap(struct wdc_child *c, uint64_t now) {
    unsigned i;
    struct timespec delay = {0, 1000000};
    int rc = 0;
    for (i = 0; i < 2000 && !(rc = wdc_poll(c, now + i)); i++)
        nanosleep(&delay, NULL);
    assert(rc == 1 && !c->pid);
}
int main(int argc, char **argv) {
    struct wdc_child c;
    int fd, logfd;
    char b;
    struct pollfd p;
    if (argc == 6) {
        assert(!strcmp(argv[4], "--display") && !strcmp(argv[5], "--no-overlay"));
        assert(!strcmp(argv[1], "--live") && !strcmp(argv[2], "--stream-fd=3"));
        if (!strcmp(argv[3], "--seconds=10"))
            signal(SIGTERM, SIG_IGN);
        assert(write(3, "R", 1) == 1);
        if (!strcmp(argv[3], "--seconds=10"))
            for (;;)
                pause();
        while (read(3, &b, 1) > 0) {
        }
        return 0;
    }
    assert(argc == 2);
    logfd = open("/dev/null", O_WRONLY);
    assert(logfd >= 0);
    assert(wdc_launch(&c, argv[1], logfd, 11, 0, &fd));
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    assert(poll(&p, 1, 2000) == 1);
    assert(read(fd, &b, 1) == 1 && b == 'R');
    close(fd);
    reap(&c, 1);
    assert(WIFEXITED(c.status) && !WEXITSTATUS(c.status));
    wdc_stop(&c, c.now);
    assert(wdc_poll(&c, c.now) == 1);
    assert(wdc_launch(&c, argv[1], logfd, 10, 0, &fd));
    p.fd = fd;
    p.revents = 0;
    assert(poll(&p, 1, 2000) == 1);
    assert(read(fd, &b, 1) == 1);
    wdc_stop(&c, 1);
    assert(c.stopping);
    assert(wdc_poll(&c, 1001) == 0 && c.killed);
    reap(&c, 1002);
    assert(WIFSIGNALED(c.status) && WTERMSIG(c.status) == SIGKILL);
    close(fd);
    /* Session mode survives an elapsed duration and still ends on stream EOF. */
    assert(wdc_launch(&c, argv[1], logfd, 0, 0, &fd));
    p.fd = fd;
    p.revents = 0;
    assert(poll(&p, 1, 2000) == 1);
    assert(read(fd, &b, 1) == 1 && b == 'R');
    assert(wdc_poll(&c, 600000) == 0 && c.pid && !c.stopping);
    close(fd);
    reap(&c, 600001);
    assert(WIFEXITED(c.status) && !WEXITSTATUS(c.status));
    assert(!wdc_launch(&c, "/nonexistent/wireless-test-decoder", logfd, 11, 0, &fd));
    assert(fd == -1 && !c.pid && c.error);
    assert(!wdc_launch(&c, "relative", logfd, 11, 0, &fd));
    assert(fd == -1 && !c.pid);
    assert(fcntl(logfd, F_GETFD, 0) >= 0);
    close(logfd);
    puts("Decoder child: fd3 IPC, selected profile arguments, EOF exit/reap, TERM/KILL escalation "
         "and "
         "spawn failure passed");
    return 0;
}
