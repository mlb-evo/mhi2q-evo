#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/common/carplay_bt_channel.h"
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
extern unsigned cp_positive_setters;
enum test_case { NORMAL, CLOSE_BEFORE_ACK, REPLAY, EXPIRE };
static uint64_t now_ms(void) {
    struct timespec ts;
    assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void wait_state(struct cp_bt_channel *c, enum cp_bt_channel_state target) {
    uint64_t end = now_ms() + 3000;
    do {
        enum cp_bt_channel_state state = cp_bt_channel_pump(c, now_ms());
        if (state == target)
            return;
        assert(state != CP_BT_CHANNEL_FAILED);
        struct timespec pause = {0, 1000000};
        nanosleep(&pause, NULL);
    } while (now_ms() < end);
    assert(0);
}
static struct cp_bt_bootstrap bootstrap(void) {
    struct cp_bt_bootstrap b = {0};
    memset(b.token, 'a', sizeof(b.token));
    b.ip[0] = 192;
    b.ip[1] = 168;
    b.ip[3] = 1;
    b.device[0] = 2;
    b.address[0] = 4;
    b.serial[0] = 'S';
    b.serial_size = 1;
    memcpy(b.name, "Phone", 5);
    b.name_size = 5;
    return b;
}
static void child_run(enum test_case mode, const char *path) {
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
    struct cp_bt_channel c;
    assert(cp_bt_channel_init(&c, fd, CP_BT_CHANNEL_CLIENT, geteuid()));
    assert(c.peer.peer.pid == getppid());
    struct cp_bt_bootstrap b = bootstrap();
    assert(cp_bt_channel_offer(&c, 1, &b));
    assert(!cp_bt_channel_heartbeat(&c));
    if (mode == CLOSE_BEFORE_ACK) {
        while (cp_bt_channel_wants_write(&c))
            assert(cp_bt_channel_pump(&c, now_ms()));
    } else if (mode == EXPIRE) {
        wait_state(&c, CP_BT_CHANNEL_FAILED);
    } else {
        wait_state(&c, CP_BT_CHANNEL_ACTIVE);
        assert(!cp_bt_channel_offer(&c, 1, &b));
        if (mode == REPLAY) {
            struct cp_bt_message replay = {0};
            replay.opcode = CP_BT_HEARTBEAT;
            replay.generation = 1;
            replay.sequence = 1;
            unsigned char wire[CP_BT_FRAME_MAX_BYTES];
            size_t size = cp_bt_encode(&replay, wire, sizeof(wire));
            assert(size && send(fd, wire, size, 0) == (ssize_t)size);
        } else {
            assert(cp_bt_channel_heartbeat(&c));
            assert(!cp_bt_channel_heartbeat(&c));
            uint64_t end = now_ms() + 1000;
            while (c.awaiting_heartbeat) {
                assert(now_ms() < end);
                assert(cp_bt_channel_pump(&c, now_ms()));
            }
            b.name[0] = 'X';
            assert(cp_bt_channel_offer(&c, 2, &b));
            wait_state(&c, CP_BT_CHANNEL_ACTIVE);
        }
    }
    close(fd);
}
static void run_case(enum test_case mode) {
    struct cp_process_identity self;
    assert(cp_process_identity_read(getpid(), &self));
    char directory[] = "/tmp/carplay-bt-channel.XXXXXX";
    assert(mkdtemp(directory));
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !listen(listener, 1));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(listener);
        child_run(mode, address.sun_path);
        _exit(0);
    }
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    struct cp_bt_channel c;
    assert(!cp_bt_channel_init(&c, fd, CP_BT_CHANNEL_SERVER, geteuid() + 1));
    assert(c.state == CP_BT_CHANNEL_FAILED && c.error == EACCES && c.admission_stage &&
           !strcmp(c.admission_stage, "peer_identity_policy"));
    assert(cp_bt_channel_init(&c, fd, CP_BT_CHANNEL_SERVER, geteuid()));
    assert(!c.admission_stage);
    assert(c.peer.peer.pid == child && cp_positive_setters >= 2);
    assert((fcntl(fd, F_GETFL, 0) & O_NONBLOCK) && (fcntl(fd, F_GETFD, 0) & FD_CLOEXEC));
    wait_state(&c, CP_BT_CHANNEL_OFFERED);
    assert(c.generation == 1 && c.bootstrap.serial[0] == 'S' && c.bootstrap.name[0] == 'P');
    int status;
    if (mode == CLOSE_BEFORE_ACK) {
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        assert(!cp_bt_channel_accept(&c, now_ms()) && c.state == CP_BT_CHANNEL_FAILED);
    } else {
        if (mode == EXPIRE) {
            assert(cp_bt_channel_pump(&c, c.last_rx + CP_BT_LEASE_TIMEOUT_MS) ==
                   CP_BT_CHANNEL_FAILED);
            assert(c.error == ETIMEDOUT);
            close(fd);
            fd = -1;
        } else {
            assert(cp_bt_channel_accept(&c, now_ms()));
            if (mode == NORMAL) {
                wait_state(&c, CP_BT_CHANNEL_OFFERED);
                assert(c.generation == 2 && c.bootstrap.name[0] == 'X');
                assert(cp_bt_channel_accept(&c, now_ms()));
            }
            wait_state(&c, CP_BT_CHANNEL_FAILED);
            if (mode == REPLAY)
                assert(c.error == EPROTO);
        }
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    }
    if (fd >= 0)
        close(fd);
    close(listener);
    assert(!unlink(address.sun_path) && !rmdir(directory));
}
int main(void) {
    for (enum test_case mode = NORMAL; mode <= EXPIRE; ++mode)
        run_case(mode);
    return 0;
}
