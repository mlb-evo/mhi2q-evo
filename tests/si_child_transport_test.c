#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/hook_smartphone_integrator/child_transport.h"
#include "../src/common/carplay_session_channel.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static unsigned parameter_events, lost_events;
static uint64_t now_ms(void) {
    struct timespec ts;
    assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void stock(void *p, enum si_callback_kind k, uint32_t a, uint32_t b) {
    (void)p;
    (void)k;
    (void)a;
    (void)b;
    assert(0);
}
static int wake(void *p) {
    (void)p;
    return 1;
}
static void owned(void *p, const struct si_callback_source *s, enum si_callback_kind k, uint32_t a,
                  uint32_t b) {
    (void)p;
    assert(s->launch && s->revision && !a && !b);
    if (k == SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED) {
        ++parameter_events;
    } else {
        assert(k == SI_CALLBACK_CHILD_CHANNEL_LOST);
        ++lost_events;
    }
}
static void pause_poll(void) {
    struct timespec delay = {0, 1000000L};
    nanosleep(&delay, NULL);
}
static void wait_queue(struct si_callback_gate *g, unsigned count) {
    for (unsigned i = 0; i < 5000; ++i) {
        pthread_mutex_lock(&g->mutex);
        unsigned queued = g->count;
        pthread_mutex_unlock(&g->mutex);
        if (queued >= count)
            return;
        pause_poll();
    }
    assert(!"missing transport event");
}
static void byte_in(int fd) {
    char value;
    struct pollfd p = {fd, POLLIN, 0};
    assert(poll(&p, 1, 5000) == 1 && read(fd, &value, 1) == 1);
}
static void byte_out(int fd) {
    assert(write(fd, "x", 1) == 1);
}
static void reach(struct cp_session_channel *c, enum cp_session_channel_state target) {
    for (unsigned i = 0; i < 5000; ++i) {
        assert(cp_session_channel_pump(c) != CP_SESSION_CHANNEL_FAILED);
        if (c->state == target)
            return;
        pause_poll();
    }
    assert(!"client timeout");
}
static void run(unsigned scenario) {
    unsigned kind = scenario % 3;
    char directory[] = "/tmp/si-child-transport.XXXXXX";
    struct sockaddr_un address;
    int pc[2], cp[2];
    assert(mkdtemp(directory) && !pipe(pc) && !pipe(cp));
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    struct si_callback_gate gate;
    const struct si_callback_api api = {stock, wake, NULL};
    assert(si_callback_gate_init(&gate, &api) && si_callback_gate_set_owned(&gate, owned, NULL));
    const char *stage = "sentinel";
    assert(!si_child_transport_start_diagnostic(NULL, address.sun_path, &stage) &&
           !strcmp(stage, "transport_arguments") && errno == EINVAL);
    struct si_child_channel *t =
        si_child_transport_start_diagnostic(&gate, address.sun_path, &stage);
    assert(t && !stage);
    assert(!si_child_transport_start_diagnostic(&gate, address.sun_path, &stage) &&
           !strcmp(stage, "transport_bind") && errno == EADDRINUSE);
    assert(!si_child_transport_start(&gate, address.sun_path));
    for (unsigned i = 0; i < 5000 && si_child_transport_ready(t) == SI_CHILD_TRANSPORT_PREPARING;
         ++i)
        pause_poll();
    assert(si_child_transport_ready(t) == SI_CHILD_TRANSPORT_READY);
    assert(si_callback_gate_set_registration_validator(&gate, si_child_transport_validate, t));
    assert(si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 9));
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    struct si_callback_source source;
    assert(si_callback_gate_capture_source(&gate, 100, &source));
    pid_t parent = getpid(), child = fork();
    assert(child >= 0);
    if (!child) {
        close(pc[1]);
        close(cp[0]);
        byte_in(pc[0]);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
        struct cp_session_channel c;
        assert(cp_session_channel_client(&c, fd, parent, geteuid()));
        reach(&c, CP_SESSION_CHANNEL_OFFERED);
        assert(c.has_bootstrap == (scenario == 3));
        if (scenario == 3)
            assert(c.bootstrap.owner_pid == (uint32_t)parent &&
                   c.bootstrap.bootstrap.serial[0] == 'S');
        byte_out(cp[1]);
        byte_in(pc[0]);
        assert(cp_session_channel_confirm(&c));
        reach(&c, CP_SESSION_CHANNEL_ACTIVE);
        if (scenario == 3) {
            const unsigned char key[CP_BT_PUBLIC_KEY_BYTES] = {1};
            assert(cp_session_channel_listener(&c, 7000, key, 1));
            while (cp_session_channel_wants_write(&c))
                assert(cp_session_channel_pump(&c) != CP_SESSION_CHANNEL_FAILED);
        }
        byte_out(cp[1]);
        byte_in(pc[0]);
        close(fd);
        byte_out(cp[1]);
        _exit(0);
    }
    close(pc[0]);
    close(cp[1]);
    struct cp_session_descriptor d = {CP_SESSION_USB,
                                      (uint32_t)child,
                                      9,
                                      CP_SESSION_CONNECTOR_NEW,
                                      1,
                                      source.launch,
                                      source.revision,
                                      1,
                                      1};
    if (scenario == 3) {
        struct cp_session_bootstrap b = {0};
        b.owner_pid = parent;
        b.owner_uid = geteuid();
        b.owner_gid = getegid();
        b.owner_birth = 123;
        memset(b.bootstrap.token, 'a', sizeof(b.bootstrap.token));
        b.bootstrap.ip[0] = 192;
        b.bootstrap.ip[3] = 1;
        b.bootstrap.device[0] = 2;
        b.bootstrap.address[0] = 4;
        b.bootstrap.serial[0] = 'S';
        b.bootstrap.serial_size = 1;
        d.transport = CP_SESSION_WLAN;
        d.usb_slot = CP_SESSION_NO_USB_SLOT;
        assert(si_child_transport_publish_bootstrap(t, &source, &d, geteuid(), &b));
        b.bootstrap.serial[0] = 'X';
    } else {
        assert(si_child_transport_publish(t, &source, &d, geteuid()));
    }
    assert(!si_child_transport_publish(t, &source, &d, geteuid()));
    /* Same-UID parent is foreign to the actual launched child grant. */
    int foreign = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(foreign >= 0 && !connect(foreign, (struct sockaddr *)&address, sizeof(address)));
    struct pollfd unauthorized = {foreign, POLLIN, 0};
    char forbidden;
    assert(poll(&unauthorized, 1, 5000) == 1 && recv(foreign, &forbidden, 1, 0) == 0);
    close(foreign);
    byte_out(pc[1]);
    byte_in(cp[0]);
    assert(si_callback_gate_drain(&gate) && !parameter_events && !lost_events);
    byte_out(pc[1]);
    byte_in(cp[0]);
    wait_queue(&gate, 1);
    if (scenario == 3) {
        struct cp_bt_listener listener;
        unsigned ready = 0;
        uint64_t end = now_ms() + 3000;
        while (!si_child_transport_listener(t, &source, &listener, &ready)) {
            assert(now_ms() < end);
            struct timespec pause = {0, 1000000};
            nanosleep(&pause, NULL);
        }
        assert(ready && listener.pid == (uint32_t)child && listener.launch == source.launch &&
               listener.port == 7000);
        struct si_callback_source stale = source;
        ++stale.launch;
        assert(!si_child_transport_listener(t, &stale, &listener, &ready));
    }
    if (kind == 0) {
        assert(si_callback_gate_drain(&gate) && parameter_events == 1 && !lost_events);
    } else if (kind == 2) {
        assert(si_child_transport_retire(t, &source));
    }
    byte_out(pc[1]);
    byte_in(cp[0]);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    if (kind != 2)
        wait_queue(&gate, kind == 0 ? 1 : 2);
    assert(si_callback_gate_drain(&gate));
    assert(parameter_events == (kind == 0) && lost_events == (kind != 2));
    assert(si_child_transport_retire(t, &source));
    for (unsigned i = 0; i < 5000 && !si_child_transport_drained(t); ++i)
        pause_poll();
    assert(si_child_transport_drained(t));
    si_callback_gate_retire_source(&gate, 100);
    assert(si_callback_gate_drain(&gate));
    /* Never remove a foreign replacement at the owned pathname. */
    assert(!unlink(address.sun_path));
    int replacement = open(address.sun_path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(replacement >= 0);
    close(replacement);
    assert(si_child_transport_stop(t) && si_child_transport_stop(t));
    struct stat node;
    assert(!lstat(address.sun_path, &node) && S_ISREG(node.st_mode));
    assert(si_child_transport_destroy(t));
    pthread_mutex_destroy(&gate.mutex);
    close(pc[1]);
    close(cp[0]);
    assert(!unlink(address.sun_path) && !rmdir(directory));
    parameter_events = lost_events = 0;
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "child-transport-test"));
    for (unsigned i = 0; i < 4; ++i)
        run(i);
    cp_log_stop();
    return 0;
}
