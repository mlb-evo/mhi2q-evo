#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/audio_helper.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static void tick(void) {
    struct timespec delay = {0, 1000000};
    nanosleep(&delay, NULL);
}
static void ready(struct wai_helper *h) {
    struct wai_message m;
    int rc = 0;
    for (unsigned i = 0; i < 5000 && !rc; ++i) {
        rc = wai_receive(h->fd, &m, h->generation);
        if (!rc) {
            tick();
        }
    }
    assert(rc == 1 && m.op == WAI_READY);
}
static void reaped(struct wai_helper *h, uint64_t now) {
    int rc = 0;
    for (unsigned i = 0; i < 5000 && !rc; ++i) {
        rc = wai_helper_poll(h, now);
        if (!rc) {
            tick();
        }
    }
    assert(rc == 1 && h->pid == 0 && h->fd == -1 && !h->generation && !h->stopping);
    assert(!wai_helper_poll(h, now));
}
int main(int argc, char **argv) {
    struct wai_helper h = {.fd = -1};
    pid_t pid;
    int fd;
    assert(!cp_log_start(STDERR_FILENO, "audio-helper-test"));
    if (argc == 3) {
        struct wai_message m;
        assert(atoi(argv[1]) == WAI_CONTROL_FD);
        signal(SIGTERM, SIG_IGN);
        wai_init(&m, WAI_READY, strtoull(argv[2], NULL, 10));
        assert(wai_send(WAI_CONTROL_FD, &m) == 1);
        for (;;) {
            pause();
        }
    }
    assert(argc == 1);
    assert(!wai_helper_start(&h, argv[0], 0, 0) && errno == EOVERFLOW);
    assert(!wai_helper_start(&h, NULL, 1, 0) && errno == ENOENT);
    assert(!wai_helper_start(&h, "/nonexistent/carplay-audio-helper", 1, 0));
    assert(h.pid == 0 && h.fd == -1);
    assert(wai_helper_start(&h, argv[0], 2, 10));
    ready(&h);
    pid = h.pid;
    fd = h.fd;
    assert((fcntl(fd, F_GETFL) & O_NONBLOCK) && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
    assert(wai_helper_start(&h, argv[0], 3, 20));
    assert(h.pid == pid && h.fd == fd && h.generation == 2);
    wai_helper_stop(&h, 100);
    assert(h.pid == pid && h.fd == -1 && h.stopping && h.kill_at == 100 + WAI_CLOSE_MS);
    wai_helper_stop(&h, 200);
    assert(h.kill_at == 100 + WAI_CLOSE_MS);
    assert(!wai_helper_start(&h, argv[0], 3, 200));
    assert(!wai_helper_poll(&h, h.kill_at - 1) && kill(pid, 0) == 0);
    reaped(&h, h.kill_at);
    assert(wai_helper_start(&h, argv[0], 3, 1000));
    ready(&h);
    assert(kill(h.pid, SIGKILL) == 0);
    reaped(&h, 1000);
    assert(wai_helper_start(&h, argv[0], 4, 2000));
    ready(&h);
    pid = h.pid;
    assert(kill(pid, SIGKILL) == 0);
    assert(waitpid(pid, NULL, 0) == pid);
    reaped(&h, 2000);
    cp_log_stop();
    return 0;
}
