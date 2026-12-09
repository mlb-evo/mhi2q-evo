#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/hook_smartphone_integrator/bt_bootstrap.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static unsigned wakes;
static int wake(void *p) {
    (void)p;
    __sync_add_and_fetch(&wakes, 1);
    return 1;
}
static uint64_t now_ms(void) {
    struct timespec ts;
    assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void pause_tick(void) {
    struct timespec ts = {0, 1000000};
    nanosleep(&ts, NULL);
}
static void wait_client(struct cp_bt_channel *c) {
    uint64_t end = now_ms() + 3000;
    do {
        assert(cp_bt_channel_pump(c, now_ms()));
        if (c->state == CP_BT_CHANNEL_ACTIVE)
            return;
        pause_tick();
    } while (now_ms() < end);
    assert(0);
}
static void child_run(const char *path, unsigned early_close) {
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
    struct cp_bt_channel c;
    assert(cp_bt_channel_init(&c, fd, CP_BT_CHANNEL_CLIENT, geteuid()));
    struct cp_bt_bootstrap b = {0};
    memset(b.token, 'b', sizeof(b.token));
    b.ip[0] = 192;
    b.ip[3] = 1;
    b.device[0] = 2;
    b.address[0] = 4;
    b.serial[0] = 'S';
    b.serial_size = 1;
    assert(cp_bt_channel_offer(&c, 1, &b));
    if (early_close) {
        while (cp_bt_channel_wants_write(&c))
            assert(cp_bt_channel_pump(&c, now_ms()));
    } else {
        wait_client(&c);
        assert(cp_bt_channel_heartbeat(&c));
        while (c.awaiting_heartbeat) {
            assert(cp_bt_channel_pump(&c, now_ms()));
            pause_tick();
        }
        b.serial[0] = 'N';
        assert(cp_bt_channel_offer(&c, 2, &b));
        wait_client(&c);
    }
    close(fd);
}
static void wait_event(struct si_bt_bootstrap *s, struct si_bt_event *event) {
    uint64_t end = now_ms() + 3000;
    while (!si_bt_bootstrap_take(s, event)) {
        assert(now_ms() < end);
        pause_tick();
    }
}
static void run(unsigned early_close) {
    char directory[] = "/tmp/si-bt-bootstrap.XXXXXX";
    assert(mkdtemp(directory));
    char path[100], old[100];
    assert(snprintf(path, sizeof(path), "%s/socket", directory) > 0);
    assert(snprintf(old, sizeof(old), "%s/old", directory) > 0);
    struct cp_process_identity image;
    assert(cp_process_identity_read(getpid(), &image));
    struct si_bt_bootstrap *s = si_bt_bootstrap_start(path, geteuid(), wake, NULL);
    assert(s && !si_bt_bootstrap_start(path, geteuid(), wake, NULL));
    /* The child stays alive until its offer is admitted: Linux reports an
     * exiting process's /proc entry as root-owned, which the peer identity
     * check rightly refuses. */
    int admitted[2];
    assert(!pipe(admitted));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(admitted[1]);
        child_run(path, early_close);
        char byte;
        while (read(admitted[0], &byte, 1) < 0 && errno == EINTR)
            ;
        _exit(0);
    }
    close(admitted[0]);
    struct si_bt_event event;
    wait_event(s, &event);
    close(admitted[1]);
    assert(event.kind == SI_BT_OFFER && event.source.epoch == 1 && event.source.generation == 1);
    assert(event.source.process.peer.pid == child && event.bootstrap.serial[0] == 'S');
    struct si_bt_source first = event.source;
    int status;
    if (early_close) {
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        uint64_t end = now_ms() + 1000;
        while (si_bt_bootstrap_current(s, &first)) {
            assert(now_ms() < end);
            pause_tick();
        }
        assert(!si_bt_bootstrap_accept(s, &first) && !si_bt_bootstrap_accepted(s, &first));
        wait_event(s, &event);
        assert(event.kind == SI_BT_LOST);
    } else {
        assert(si_bt_bootstrap_current(s, &first) && !si_bt_bootstrap_accepted(s, &first));
        assert(si_bt_bootstrap_accept(s, &first) && si_bt_bootstrap_accept(s, &first));
        wait_event(s, &event);
        assert(event.kind == SI_BT_OFFER && event.source.epoch == 1 &&
               event.source.generation == 2);
        assert(event.bootstrap.serial[0] == 'N' && !si_bt_bootstrap_current(s, &first));
        assert(!si_bt_bootstrap_accept(s, &first));
        assert(si_bt_bootstrap_accept(s, &event.source));
        struct si_bt_source second = event.source;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        uint64_t end = now_ms() + 1000;
        while (si_bt_bootstrap_current(s, &second)) {
            assert(now_ms() < end);
            pause_tick();
        }
        assert(!si_bt_bootstrap_accepted(s, &second));
        wait_event(s, &event);
        assert(event.kind == SI_BT_LOST && event.source.generation == 2);
    }
    /* Shutdown must not unlink a foreign replacement at the old socket path. */
    assert(!rename(path, old));
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    close(fd);
    assert(!si_bt_bootstrap_destroy(s));
    assert(si_bt_bootstrap_stop(s) && si_bt_bootstrap_stop(s));
    assert(si_bt_bootstrap_destroy(s));
    assert(!access(path, F_OK) && !unlink(path) && !unlink(old) && !rmdir(directory));
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "si-bt-test"));
    run(0);
    run(1);
    assert(__sync_fetch_and_add(&wakes, 0));
    cp_log_stop();
    return 0;
}
