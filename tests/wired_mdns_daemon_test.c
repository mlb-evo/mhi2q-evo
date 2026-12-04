#define _POSIX_C_SOURCE 200809L
#include "wired_mdns_daemon_fixture.h"
#include "../src/carplay_manager/usb/airplay/mdns.h"
#include "../src/common/async_log.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static struct usb_airplay_mdns mdns;
static uint64_t now_ms(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
}
static void pause_tick(void) {
    struct timespec t = {0, 1000000L};
    nanosleep(&t, NULL);
}
int main(int argc, char **argv) {
    assert((argc == 2 || argc == 3) && !cp_log_start(STDERR_FILENO, "wired_mdns_daemon_test"));
    if (argc == 3) {
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
    }
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    address.sin6_scope_id = 7;
    assert(inet_pton(AF_INET6, "fe80::1234", &address.sin6_addr) == 1);
    struct carplay_info_device info;
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    assert(carplay_info_device_init(&info, mac));
    int descriptor = open("/dev/null", O_RDONLY);
    assert(descriptor >= 0 && dup2(descriptor, 42) == 42);
    assert(dup2(descriptor, 43) == 43);
    close(descriptor);
    assert(fcntl(42, F_SETFD, FD_CLOEXEC) >= 0);
    unlink(WIRED_MDNS_PIDFILE);
    for (unsigned ignore = 0; ignore < 2; ignore++) {
        unlink(WIRED_MDNS_RUNTIME "/ready");
        unlink(WIRED_MDNS_RUNTIME "/ignore-term");
        if (!ignore) {
            assert(!rmdir(WIRED_MDNS_RUNTIME)); /* Real clean-boot directory recreation. */
        }
        if (ignore) {
            int f = open(WIRED_MDNS_RUNTIME "/ignore-term", O_CREAT | O_WRONLY | O_EXCL, 0600);
            assert(f >= 0);
            close(f);
        }
        assert(usb_airplay_mdns_open(&mdns, argv[1], &address, 5000, &info));
        assert(usb_airplay_mdns_tick(&mdns, now_ms()) && mdns.daemon.child > 0);
        assert(getpgid(mdns.daemon.child) == getpgrp());
        uint64_t end = now_ms() + 4000;
        while (access(WIRED_MDNS_RUNTIME "/ready", F_OK)) {
            assert(now_ms() < end);
            pause_tick();
        }
        usb_airplay_mdns_stop(&mdns, now_ms());
        usb_airplay_mdns_stop(&mdns, now_ms());
        while (!usb_airplay_mdns_reap(&mdns, now_ms())) {
            assert(now_ms() < end);
            pause_tick();
        }
    }
    unlink(WIRED_MDNS_RUNTIME "/ready");
    unlink(WIRED_MDNS_RUNTIME "/ignore-term");
    FILE *pidfile = fopen(WIRED_MDNS_PIDFILE, "w");
    assert(pidfile && fprintf(pidfile, "%ld\n", (long)getpid()) > 0 && !fclose(pidfile));
    assert(usb_airplay_mdns_open(&mdns, argv[1], &address, 5000, &info));
    assert(usb_airplay_mdns_tick(&mdns, now_ms()) && !mdns.daemon.child && !mdns.dns.published);
    usb_airplay_mdns_stop(&mdns, now_ms());
    assert(usb_airplay_mdns_reap(&mdns, now_ms()));
    unlink(WIRED_MDNS_PIDFILE);
    close(42);
    close(43);
    int status;
    assert(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD);
    cp_log_puts("Wired daemon: real spawn, inherited group/CLOEXEC, TERM/KILL/reap and borrowed "
                "owner passed");
    cp_log_stop();
    return 0;
}
