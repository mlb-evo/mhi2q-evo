#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/hook_btstack/bt_bootstrap_client.h"
#include "../src/hook_smartphone_integrator/bt_bootstrap.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static int wake(void *p) {
    (void)p;
    return 1;
}
static uint64_t now_ms(void) {
    struct timespec ts;
    assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void tick(void) {
    struct timespec ts = {0, 1000000};
    nanosleep(&ts, NULL);
}
static struct si_bt_source activate(struct si_bt_bootstrap *s, struct bt_bootstrap_client *c,
                                    uint64_t generation, const struct cp_bt_bootstrap *b) {
    struct si_bt_event e;
    struct si_bt_source source = {0};
    uint64_t end = now_ms() + 3000;
    for (;;) {
        int active = bt_bootstrap_client_step(c, generation, b, now_ms());
        while (si_bt_bootstrap_take(s, &e)) {
            if (e.kind == SI_BT_OFFER) {
                assert(e.source.generation == generation && e.source.process.peer.pid == getpid());
                assert(e.bootstrap.serial_size == b->serial_size &&
                       !memcmp(e.bootstrap.serial, b->serial, b->serial_size));
                source = e.source;
                assert(si_bt_bootstrap_current(s, &source));
                assert(si_bt_bootstrap_accept(s, &source));
            }
        }
        if (active) {
            assert(source.epoch && si_bt_bootstrap_accepted(s, &source));
            return source;
        }
        assert(now_ms() < end);
        tick();
    }
}
static void lost(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    uint64_t end = now_ms() + 3000;
    while (si_bt_bootstrap_current(s, source)) {
        assert(now_ms() < end);
        tick();
    }
    struct si_bt_event e;
    while (!si_bt_bootstrap_take(s, &e)) {
        assert(now_ms() < end);
        tick();
    }
    assert(e.kind == SI_BT_LOST && e.source.epoch == source->epoch);
    assert(!si_bt_bootstrap_accept(s, source));
}
int main(void) {
    int log = open("/dev/null", O_WRONLY);
    assert(log >= 0 && !cp_log_start(log, "bt-client-test"));
    char dir[] = "/tmp/bt-client.XXXXXX", path[100];
    assert(mkdtemp(dir));
    assert(snprintf(path, sizeof(path), "%s/socket", dir) > 0);
    struct cp_process_identity image;
    assert(cp_process_identity_read(getpid(), &image));
    struct bt_bootstrap_client c;
    assert(bt_bootstrap_client_init(&c, path, geteuid()));
    struct cp_bt_bootstrap b = {0};
    memset(b.token, 'a', sizeof(b.token));
    b.ip[0] = 192;
    b.ip[3] = 1;
    b.device[0] = 2;
    b.address[0] = 4;
    b.serial[0] = 'S';
    b.serial_size = 1;
    assert(!bt_bootstrap_client_step(&c, 1, &b, now_ms()) && c.fd < 0);
    struct si_bt_bootstrap *s = si_bt_bootstrap_start(path, geteuid(), wake, NULL);
    assert(s);
    struct si_bt_source first = activate(s, &c, 1, &b);
    struct cp_bt_listener listener = {0};
    listener.pid = 4242;
    listener.launch = 11;
    listener.port = 7000;
    listener.public_key[0] = 1;
    assert(si_bt_bootstrap_listener(s, &first, &listener, 1));
    uint64_t status_end = now_ms() + 3000;
    while (!c.channel.listener_ready) {
        assert(now_ms() < status_end && bt_bootstrap_client_step(&c, 1, &b, now_ms()));
        tick();
    }
    assert(c.channel.listener.pid == 4242 && c.channel.listener.launch == 11 &&
           c.channel.listener.port == 7000);
    struct cp_bt_listener withdrawn = listener;
    withdrawn.port = 0;
    memset(withdrawn.public_key, 0, sizeof(withdrawn.public_key));
    assert(si_bt_bootstrap_listener(s, &first, &withdrawn, 0));
    while (c.channel.listener_ready) {
        assert(now_ms() < status_end && bt_bootstrap_client_step(&c, 1, &b, now_ms()));
        tick();
    }
    assert(!si_bt_bootstrap_listener(s, &first, &listener, 1));
    uint64_t until = now_ms() + CP_BT_HEARTBEAT_INTERVAL_MS * 3;
    while (now_ms() < until) {
        assert(bt_bootstrap_client_step(&c, 1, &b, now_ms()));
        tick();
    }
    b.serial[0] = 'N';
    assert(!bt_bootstrap_client_step(&c, 1, &b, now_ms()) && c.error == EPROTO && c.fd < 0);
    lost(s, &first);
    assert(!bt_bootstrap_client_step(&c, 1, &b, now_ms()));
    struct si_bt_source second = activate(s, &c, 2, &b);
    assert(second.epoch > first.epoch && !c.channel.listener_ready && !c.channel.listener.launch);
    assert(!si_bt_bootstrap_listener(s, &first, &listener, 1));
    assert(!bt_bootstrap_client_step(&c, 0, NULL, now_ms()) && c.fd < 0);
    lost(s, &second);
    struct si_bt_source third = activate(s, &c, 3, &b);
    assert(third.epoch > second.epoch);
    b.serial[0] = 'Z';
    struct si_bt_source fourth = activate(s, &c, 4, &b);
    assert(fourth.epoch > third.epoch && !si_bt_bootstrap_current(s, &third));
    bt_bootstrap_client_close(&c);
    lost(s, &fourth);
    assert(si_bt_bootstrap_stop(s) && si_bt_bootstrap_destroy(s));
    assert(!rmdir(dir));
    cp_log_stop();
    close(log);
    return 0;
}
