#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/common/carplay_session_channel.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static void byte_out(int fd) {
    assert(write(fd, "x", 1) == 1);
}
static void byte_in(int fd) {
    char value;
    struct pollfd p = {fd, POLLIN, 0};
    assert(poll(&p, 1, 5000) == 1 && read(fd, &value, 1) == 1);
}
static void reach(struct cp_session_channel *c, enum cp_session_channel_state state) {
    for (unsigned i = 0; i < 5000; ++i) {
        if (cp_session_channel_pump(c) == state)
            return;
        assert(c->state != CP_SESSION_CHANNEL_FAILED);
        struct pollfd p = {c->fd, POLLIN, 0};
        if (cp_session_channel_wants_write(c))
            p.events |= POLLOUT;
        assert(poll(&p, 1, 1) >= 0);
    }
    assert(!"channel timeout");
}
static struct cp_session_descriptor descriptor(pid_t pid) {
    struct cp_session_descriptor d = {
        CP_SESSION_USB, (uint32_t)pid, 9, CP_SESSION_CONNECTOR_NEW, 1, 11, 12, 13, 14};
    return d;
}
static void flags_ok(int fd) {
    assert(fcntl(fd, F_GETFL, 0) & O_NONBLOCK);
    assert(fcntl(fd, F_GETFD, 0) & FD_CLOEXEC);
}
enum scenario {
    NORMAL,
    WLAN,
    FRAGMENTED_ACK,
    BAD_ACK,
    EXTRA_ACK,
    BAD_PID,
    BAD_UID,
    BAD_OFFER,
    EXTRA_OFFER,
    SHORT_OFFER,
    CLOSED_SEND,
    SCENARIOS
};
static void run(enum scenario mode) {
    char directory[] = "/tmp/session-channel.XXXXXX";
    struct sockaddr_un address;
    int pc[2], cp[2];
    assert(mkdtemp(directory) && !pipe(pc) && !pipe(cp));
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !listen(listener, 1));
    pid_t parent = getpid(), child = fork();
    assert(child >= 0);
    if (!child) {
        close(listener);
        close(pc[1]);
        close(cp[0]);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
        struct cp_session_channel c;
        if (mode == BAD_PID || mode == BAD_UID) {
            byte_in(pc[0]);
        } else if (mode == CLOSED_SEND) {
            byte_in(pc[0]);
            close(fd);
            fd = -1;
            byte_out(cp[1]);
            byte_in(pc[0]);
        } else if (mode == FRAGMENTED_ACK || mode == BAD_ACK || mode == EXTRA_ACK) {
            unsigned char wire[CP_SESSION_WIRE_BYTES + 1];
            for (unsigned i = 0; i < CP_SESSION_WIRE_BYTES; ++i)
                assert(read(fd, wire + i, 1) == 1);
            if (mode == BAD_ACK)
                wire[CP_SESSION_LAUNCH_OFFSET] ^= 1;
            if (mode == EXTRA_ACK)
                wire[CP_SESSION_WIRE_BYTES] = 1;
            unsigned count = CP_SESSION_WIRE_BYTES + (mode == EXTRA_ACK);
            for (unsigned i = 0; i < count; ++i)
                assert(write(fd, wire + i, 1) == 1);
            byte_out(cp[1]);
            byte_in(pc[0]);
        } else {
            assert(cp_session_channel_client(&c, fd, parent, geteuid()));
            flags_ok(fd);
            assert(!cp_session_channel_confirm(&c));
            if (mode == BAD_OFFER || mode == EXTRA_OFFER || mode == SHORT_OFFER) {
                reach(&c, CP_SESSION_CHANNEL_FAILED);
                assert(c.error == EPROTO || (mode == SHORT_OFFER && c.error == ECONNRESET));
                assert(!cp_session_channel_confirm(&c));
                byte_out(cp[1]);
            } else {
                reach(&c, CP_SESSION_CHANNEL_OFFERED);
                assert(c.descriptor.pid == (uint32_t)getpid());
                assert(c.descriptor.transport == (mode == WLAN ? CP_SESSION_WLAN : CP_SESSION_USB));
                byte_out(cp[1]);
                byte_in(pc[0]);
                assert(cp_session_channel_confirm(&c));
                assert(!cp_session_channel_confirm(&c));
                reach(&c, CP_SESSION_CHANNEL_ACTIVE);
                byte_out(cp[1]);
                byte_in(pc[0]);
            }
        }
        if (fd >= 0)
            close(fd);
        _exit(0);
    }
    close(pc[0]);
    close(cp[1]);
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    struct cp_session_channel c;
    struct cp_session_descriptor d = descriptor(child);
    if (mode == WLAN) {
        d.transport = CP_SESSION_WLAN;
        d.usb_slot = CP_SESSION_NO_USB_SLOT;
    }
    if (mode == BAD_PID)
        d.pid = parent;
    if (mode == BAD_PID || mode == BAD_UID) {
        assert(!cp_session_channel_server(&c, fd, &d, mode == BAD_UID ? (uid_t)-1 : geteuid()));
        assert(c.state == CP_SESSION_CHANNEL_FAILED);
        assert(cp_session_channel_pump(&c) == CP_SESSION_CHANNEL_FAILED);
        byte_out(pc[1]);
    } else if (mode == BAD_OFFER || mode == EXTRA_OFFER || mode == SHORT_OFFER) {
        unsigned char wire[CP_SESSION_WIRE_BYTES + 1];
        assert(cp_session_descriptor_encode(&d, wire, CP_SESSION_WIRE_BYTES) ==
               CP_SESSION_WIRE_BYTES);
        if (mode == BAD_OFFER)
            wire[CP_SESSION_PID_OFFSET] ^= 1;
        wire[CP_SESSION_WIRE_BYTES] = 1;
        size_t length = mode == SHORT_OFFER ? 7 : CP_SESSION_WIRE_BYTES + (mode == EXTRA_OFFER);
        assert(write(fd, wire, length) == (ssize_t)length);
        if (mode == SHORT_OFFER)
            assert(!shutdown(fd, SHUT_WR));
        byte_in(cp[0]);
    } else {
        assert(cp_session_channel_server(&c, fd, &d, geteuid()));
        flags_ok(fd);
        if (mode == CLOSED_SEND) {
            byte_out(pc[1]);
            byte_in(cp[0]);
            assert(cp_session_channel_pump(&c) == CP_SESSION_CHANNEL_FAILED);
            byte_out(pc[1]);
        } else {
            cp_session_channel_pump(&c);
            assert(c.sent == CP_SESSION_WIRE_BYTES);
            byte_in(cp[0]);
            if (mode == NORMAL || mode == WLAN) {
                assert(cp_session_channel_pump(&c) == CP_SESSION_CHANNEL_EXCHANGING);
                byte_out(pc[1]);
                byte_in(cp[0]);
            }
            reach(&c, mode == BAD_ACK || mode == EXTRA_ACK ? CP_SESSION_CHANNEL_FAILED
                                                           : CP_SESSION_CHANNEL_ACTIVE);
            if (c.state == CP_SESSION_CHANNEL_FAILED)
                assert(c.error == EPROTO);
            byte_out(pc[1]);
        }
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    if (mode == NORMAL || mode == WLAN || mode == FRAGMENTED_ACK) {
        assert(cp_session_channel_pump(&c) == CP_SESSION_CHANNEL_FAILED);
        assert(c.error == ECONNRESET);
    }
    close(fd);
    close(listener);
    close(pc[1]);
    close(cp[0]);
    assert(!unlink(address.sun_path) && !rmdir(directory));
}
/* Additional CSW1 cases use real parent/child credentials and an independent
 * literal wire layout. BT identity here is a codec fixture, not attestation. */
enum bootstrap_scenario {
    BOOTSTRAP_OK,
    BOOTSTRAP_FRAGMENTED,
    BOOTSTRAP_PADDING,
    BOOTSTRAP_GENERATION,
    BOOTSTRAP_OWNER,
    BOOTSTRAP_ACK,
    BOOTSTRAP_TRUNCATED,
    BOOTSTRAP_STATUS,
    BOOTSTRAP_STATUS_BAD_PID,
    BOOTSTRAP_STATUS_BAD_LAUNCH,
    BOOTSTRAP_STATUS_REPLAY,
    BOOTSTRAP_SCENARIOS
};
static void run_bootstrap(enum bootstrap_scenario mode) {
    char directory[] = "/tmp/session-bootstrap.XXXXXX";
    struct sockaddr_un address = {0};
    int pc[2], cp[2];
    assert(mkdtemp(directory) && !pipe(pc) && !pipe(cp));
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !listen(listener, 1));
    pid_t parent = getpid(), child = fork();
    assert(child >= 0);
    if (!child) {
        close(listener);
        close(pc[1]);
        close(cp[0]);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
        if (mode == BOOTSTRAP_ACK) {
            unsigned char wire[660];
            for (size_t i = 0; i < sizeof(wire); ++i)
                assert(read(fd, wire + i, 1) == 1);
            assert(!memcmp(wire, "CSW1", 4) && !memcmp(wire + 76, "CBT1", 4));
            assert(wire[80] == 2 && wire[81] == 1 && wire[89] == 14 && wire[97] == 1);
            wire[150] ^= 1; /* Actual serial lies after descriptor, owner and CBT1 header. */
            assert(write(fd, wire, sizeof(wire)) == sizeof(wire));
            byte_out(cp[1]);
            byte_in(pc[0]);
        } else {
            struct cp_session_channel c;
            assert(cp_session_channel_client(&c, fd, parent, geteuid()));
            if (mode == BOOTSTRAP_PADDING || mode == BOOTSTRAP_GENERATION ||
                mode == BOOTSTRAP_OWNER || mode == BOOTSTRAP_TRUNCATED) {
                reach(&c, CP_SESSION_CHANNEL_FAILED);
                assert(c.error == EPROTO || (mode == BOOTSTRAP_TRUNCATED && c.error == ECONNRESET));
                assert(!cp_session_channel_confirm(&c));
                byte_out(cp[1]);
            } else {
                reach(&c, CP_SESSION_CHANNEL_OFFERED);
                assert(c.has_bootstrap && c.wire_size == 660 && c.descriptor.generation == 14);
                assert(c.bootstrap.owner_pid == (uint32_t)parent &&
                       c.bootstrap.owner_birth == 0x0102030405060708ULL);
                assert(c.bootstrap.bootstrap.serial_size == 3 &&
                       !memcmp(c.bootstrap.bootstrap.serial, "USB", 3));
                assert(c.bootstrap.bootstrap.name_size == 5 &&
                       !memcmp(c.bootstrap.bootstrap.name, "Phone", 5));
                byte_out(cp[1]);
                byte_in(pc[0]);
                assert(cp_session_channel_confirm(&c));
                reach(&c, CP_SESSION_CHANNEL_ACTIVE);
                if (mode >= BOOTSTRAP_STATUS) {
                    const unsigned char key[CP_BT_PUBLIC_KEY_BYTES] = {1};
                    assert(cp_session_channel_listener(&c, 7000, key, 1));
                    if (mode == BOOTSTRAP_STATUS_BAD_PID)
                        c.status_tx[CP_BT_LISTENER_PID_OFFSET] ^= 1;
                    if (mode == BOOTSTRAP_STATUS_BAD_LAUNCH)
                        c.status_tx[CP_BT_LISTENER_LAUNCH_OFFSET] ^= 1;
                    if (mode == BOOTSTRAP_STATUS_REPLAY)
                        c.status_tx[CP_BT_SEQUENCE_OFFSET + CP_BT_COUNTER_BYTES - 1] = 0;
                    while (cp_session_channel_wants_write(&c))
                        assert(cp_session_channel_pump(&c) != CP_SESSION_CHANNEL_FAILED);
                }
                byte_out(cp[1]);
                byte_in(pc[0]);
                if (mode == BOOTSTRAP_STATUS) {
                    assert(cp_session_channel_listener(&c, 0, NULL, 0));
                    while (cp_session_channel_wants_write(&c))
                        assert(cp_session_channel_pump(&c) != CP_SESSION_CHANNEL_FAILED);
                    assert(!cp_session_channel_listener(
                        &c, 7000, (const unsigned char[CP_BT_PUBLIC_KEY_BYTES]){1}, 1));
                    byte_out(cp[1]);
                    byte_in(pc[0]);
                }
            }
        }
        close(fd);
        _exit(0);
    }
    close(pc[0]);
    close(cp[1]);
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    struct cp_session_descriptor d = descriptor(child);
    d.transport = CP_SESSION_WLAN;
    d.usb_slot = CP_SESSION_NO_USB_SLOT;
    struct cp_session_bootstrap b = {0};
    b.owner_pid = parent;
    b.owner_uid = geteuid();
    b.owner_gid = getegid();
    b.owner_birth = 0x0102030405060708ULL;
    memset(b.bootstrap.token, 'a', sizeof(b.bootstrap.token));
    b.bootstrap.ip[0] = 192;
    b.bootstrap.ip[3] = 1;
    b.bootstrap.device[0] = 2;
    b.bootstrap.address[0] = 4;
    memcpy(b.bootstrap.serial, "USB", 3);
    b.bootstrap.serial_size = 3;
    memcpy(b.bootstrap.name, "Phone", 5);
    b.bootstrap.name_size = 5;
    struct cp_session_channel c;
    assert(cp_session_channel_server_bootstrap(&c, fd, &d, geteuid(), &b));
    assert(c.wire_size == 660 && !memcmp(c.wire, "CSW1", 4) && !memcmp(c.wire + 76, "CBT1", 4));
    const unsigned char birth[] = {1, 2, 3, 4, 5, 6, 7, 8};
    assert(!memcmp(c.wire + 68, birth, 8));
    if (mode == BOOTSTRAP_PADDING)
        c.wire[659] = 1;
    if (mode == BOOTSTRAP_GENERATION)
        c.wire[89] = 15;
    if (mode == BOOTSTRAP_OWNER)
        memset(c.wire + 56, 0, 4);
    if (mode == BOOTSTRAP_FRAGMENTED) {
        for (size_t i = 0; i < c.wire_size; ++i)
            assert(write(fd, c.wire + i, 1) == 1);
        c.sent = c.wire_size;
    } else if (mode == BOOTSTRAP_TRUNCATED) {
        assert(write(fd, c.wire, 80) == 80 && !shutdown(fd, SHUT_WR));
    } else
        cp_session_channel_pump(&c);
    byte_in(cp[0]);
    if (mode == BOOTSTRAP_OK || mode == BOOTSTRAP_FRAGMENTED || mode >= BOOTSTRAP_STATUS) {
        assert(c.state == CP_SESSION_CHANNEL_EXCHANGING);
        byte_out(pc[1]);
        byte_in(cp[0]);
        if (mode > BOOTSTRAP_STATUS) {
            reach(&c, CP_SESSION_CHANNEL_FAILED);
            assert(c.error == EPROTO);
        } else {
            reach(&c, CP_SESSION_CHANNEL_ACTIVE);
            if (mode == BOOTSTRAP_STATUS) {
                for (unsigned i = 0; !c.listener_ready && i < 5000; ++i)
                    cp_session_channel_pump(&c);
                assert(c.listener_ready && c.listener.pid == (uint32_t)child &&
                       c.listener.launch == d.launch && c.listener.port == 7000);
                byte_out(pc[1]);
                byte_in(cp[0]);
                for (unsigned i = 0; c.listener_ready && i < 5000; ++i)
                    cp_session_channel_pump(&c);
                assert(!c.listener_ready && c.listener_sequence == 2);
            }
        }
        byte_out(pc[1]);
    } else if (mode == BOOTSTRAP_ACK) {
        reach(&c, CP_SESSION_CHANNEL_FAILED);
        assert(c.error == EPROTO);
        byte_out(pc[1]);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    close(fd);
    close(listener);
    close(pc[1]);
    close(cp[0]);
    assert(!unlink(address.sun_path) && !rmdir(directory));
}
int main(void) {
    for (enum scenario s = NORMAL; s < SCENARIOS; ++s)
        run(s);
    for (enum bootstrap_scenario s = BOOTSTRAP_OK; s < BOOTSTRAP_SCENARIOS; ++s)
        run_bootstrap(s);
    return 0;
}
