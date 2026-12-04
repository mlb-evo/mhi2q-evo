#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/airplay/screen_keys.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static volatile sig_atomic_t entered;
static void entered_backend(int signal_number) {
    (void)signal_number;
    entered = 1;
}
static uint64_t now_ms(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
}
static void pause_tick(void) {
    struct timespec t = {0, 1000000L};
    nanosleep(&t, NULL);
}
static int finish(struct usb_airplay_sap *s, uint64_t epoch) {
    uint64_t end = now_ms() + 5000;
    int result;
    do {
        result = usb_airplay_sap_poll(s, epoch, now_ms());
        assert(now_ms() < end);
        pause_tick();
    } while (!result);
    return result;
}
static void stop_and_reap(struct usb_airplay_sap *s) {
    usb_airplay_sap_stop(s, now_ms());
    uint64_t end = now_ms() + 3000;
    while (s->state == WIRED_SECURITY_CLOSING) {
        usb_airplay_sap_poll(s, s->epoch, now_ms());
        assert(now_ms() < end);
        pause_tick();
    }
    assert(s->state == WIRED_SECURITY_IDLE && !s->client.pid);
}
static int zero(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (p[i])
            return 0;
    return 1;
}
int main(int argc, char **argv) {
    assert(argc == 3);
    assert(!cp_log_start(STDERR_FILENO, "wired_security_test"));
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = entered_backend;
    sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGUSR1, &action, NULL));
    struct usb_airplay_sap s;
    unsigned char request[MFI_SAP_REQUEST_SIZE] = {1}, ekey[MSS_KEY_BYTES], iv[MSS_IV_BYTES];
    unsigned char out[MSS_PAYLOAD_MAX], key[MSS_KEY_BYTES], actual_iv[MSS_IV_BYTES];
    unsigned size;
    for (unsigned i = 0; i < sizeof(ekey); ++i)
        ekey[i] = (unsigned char)i;
    memset(iv, 0x33, sizeof(iv));
    usb_airplay_sap_init(&s);
    assert(!setenv("MSS_TEST_LEAK", "must_not_inherit", 1));
    int leak = open("/dev/null", O_RDONLY);
    assert(leak >= 0 && dup2(leak, 99) == 99);
    if (leak != 99)
        close(leak);
    if (!strcmp(argv[2], "spawnfail")) {
        assert(!usb_airplay_sap_auth(&s, argv[1], 7, request, sizeof(request), now_ms()));
        assert(!s.client.pid && s.client.error == ENOENT);
        assert(usb_airplay_sap_clear(&s));
        goto done;
    }
    assert(usb_airplay_sap_auth(&s, argv[1], 7, request, sizeof(request), now_ms()));
    if (!strcmp(argv[2], "deadline") || !strcmp(argv[2], "cancel") ||
        !strcmp(argv[2], "epochcancel") || !strcmp(argv[2], "clock")) {
        uint64_t end = now_ms() + 3000;
        while (!entered) {
            assert(usb_airplay_sap_poll(&s, 7, now_ms()) == 0);
            assert(now_ms() < end);
            pause_tick();
        }
        if (!strcmp(argv[2], "cancel")) {
            stop_and_reap(&s);
        } else if (!strcmp(argv[2], "epochcancel") || !strcmp(argv[2], "clock")) {
            uint64_t epoch = !strcmp(argv[2], "epochcancel") ? 8 : 7;
            uint64_t tick = epoch == 8 ? now_ms() : s.client.now_ms - 1;
            int result = usb_airplay_sap_poll(&s, epoch, tick);
            assert(!usb_airplay_sap_auth_response(&s, 7, out, sizeof(out), &size));
            while (!result) {
                result = usb_airplay_sap_poll(&s, epoch, now_ms());
                pause_tick();
            }
            assert(result == -1 && s.client.error == (epoch == 8 ? ESTALE : EINVAL));
            assert(zero(s.client.rx, sizeof(s.client.rx)));
            assert(usb_airplay_sap_clear(&s));
        } else {
            uint64_t future = s.client.request_ms + MSS_REQUEST_TIMEOUT_MS;
            assert(usb_airplay_sap_poll(&s, 7, future) == 0);
            assert(s.client.error == ETIMEDOUT);
            while (s.client.pid) {
                usb_airplay_sap_poll(&s, 7, future + MSS_STOP_GRACE_MS);
                pause_tick();
            }
            assert(s.state == WIRED_SECURITY_FAILED && s.client.error == ETIMEDOUT);
            assert(WIFSIGNALED(s.client.child_status) &&
                   WTERMSIG(s.client.child_status) == SIGKILL);
            assert(zero(s.client.rx, sizeof(s.client.rx)) && zero(s.key, sizeof(s.key)));
            assert(usb_airplay_sap_clear(&s));
        }
        goto done;
    }
    if (!strcmp(argv[2], "authfail")) {
        assert(finish(&s, 7) == -1 && s.state == WIRED_SECURITY_FAILED);
        assert(!usb_airplay_sap_auth_response(&s, 7, out, sizeof(out), &size));
        assert(usb_airplay_sap_clear(&s));
        goto done;
    }
    assert(finish(&s, 7) == 1 && s.state == WIRED_SECURITY_AUTH_READY);
    uint32_t auth_next = s.client.next_request;
    assert(usb_airplay_sap_auth(&s, argv[1], 7, request, sizeof(request), now_ms()));
    assert(s.client.next_request == auth_next && !s.client.busy);
    assert(usb_airplay_sap_auth_response(&s, 7, out, sizeof(out), &size));
    assert(size == (!strcmp(argv[2], "authmax") ? 8192u : 40u));
    for (unsigned i = 0; i < size; ++i)
        assert(out[i] == 'R');
    assert(!usb_airplay_sap_setup(&s, 7, 4, ekey, sizeof(ekey), iv, sizeof(iv), now_ms()));
    assert(errno == EINVAL && s.state == WIRED_SECURITY_AUTH_READY);
    assert(!usb_airplay_sap_setup(&s, 7, 16, ekey, sizeof(ekey), iv, sizeof(iv) - 1, now_ms()));
    assert(errno == EINVAL && s.state == WIRED_SECURITY_AUTH_READY);
    assert(usb_airplay_sap_setup(&s, 7, 16, ekey, sizeof(ekey), iv, sizeof(iv), now_ms()));
    if (!strcmp(argv[2], "keycancel")) {
        uint64_t end = now_ms() + 3000;
        while (!entered) {
            assert(usb_airplay_sap_poll(&s, 7, now_ms()) == 0);
            assert(now_ms() < end);
            pause_tick();
        }
        assert(!usb_airplay_sap_keys(&s, 7, key, actual_iv));
        stop_and_reap(&s);
        assert(zero(s.key, sizeof(s.key)) && zero(s.iv, sizeof(s.iv)));
        goto done;
    }
    if (!strcmp(argv[2], "decryptfail")) {
        assert(finish(&s, 7) == -1);
        assert(!usb_airplay_sap_keys(&s, 7, key, actual_iv));
        assert(zero(s.key, sizeof(s.key)) && zero(s.client.rx, sizeof(s.client.rx)));
        assert(usb_airplay_sap_clear(&s));
        goto done;
    }
    assert(finish(&s, 7) == 1 && usb_airplay_sap_keys(&s, 7, key, actual_iv));
    assert(zero(s.client.rx, sizeof(s.client.rx)));
    assert(zero(s.auth_request, sizeof(s.auth_request)));
    for (unsigned i = 0; i < sizeof(key); ++i)
        assert(key[i] == (unsigned char)(i ^ 0xa5));
    assert(!memcmp(iv, actual_iv, sizeof(iv)));
    /* Independent hashlib vectors for the synthetic decrypted master and ID77. */
    const unsigned char expected_screen_key[] = {0x4f, 0xf0, 0x13, 0xf3, 0xec, 0x3d, 0xed, 0x7f,
                                                 0xa9, 0xee, 0x69, 0x07, 0xd6, 0x52, 0x2d, 0x9c};
    const unsigned char expected_screen_iv[] = {0xcd, 0xbb, 0x10, 0x78, 0xf2, 0xeb, 0xe1, 0xd9,
                                                0x09, 0x12, 0x87, 0x0f, 0x73, 0x92, 0xbd, 0xff};
    unsigned char screen_key[WIRED_SCREEN_KEY_BYTES], screen_iv[WIRED_SCREEN_IV_BYTES];
    assert(usb_airplay_sap_screen_keys(&s, 7, 77, screen_key, screen_iv));
    assert(!memcmp(screen_key, expected_screen_key, sizeof(screen_key)));
    assert(!memcmp(screen_iv, expected_screen_iv, sizeof(screen_iv)));

    uint32_t next = s.client.next_request;
    assert(usb_airplay_sap_setup(&s, 7, 16, ekey, sizeof(ekey), iv, sizeof(iv), now_ms()));
    assert(s.client.next_request == next && !s.client.busy);
    ekey[0] ^= 1;
    assert(!usb_airplay_sap_setup(&s, 7, 16, ekey, sizeof(ekey), iv, sizeof(iv), now_ms()));
    assert(errno == EALREADY);
    assert(!usb_airplay_sap_keys(&s, 8, key, actual_iv));
    assert(!usb_airplay_sap_screen_keys(&s, 8, 77, screen_key, screen_iv));
    assert(zero(screen_key, sizeof(screen_key)) && zero(screen_iv, sizeof(screen_iv)));
    int result = usb_airplay_sap_poll(&s, 8, now_ms());
    assert(zero(s.key, sizeof(s.key)) && zero(s.iv, sizeof(s.iv)));
    while (!result) {
        result = usb_airplay_sap_poll(&s, 8, now_ms());
        pause_tick();
    }
    assert(result == -1 && s.client.error == ESTALE);
    assert(usb_airplay_sap_clear(&s));
    assert(usb_airplay_sap_auth(&s, argv[1], 8, request, sizeof(request), now_ms()));
    assert(finish(&s, 8) == 1);
    stop_and_reap(&s);
done:
    close(99);
    assert(!s.client.pid);
    int status;
    pid_t remaining = waitpid(-1, &status, WNOHANG);
#ifdef __APPLE__
    /* Failed posix_spawn can briefly expose Darwin's in-flight child cleanup.
     * Wait only for that no-child result, never reap/accept a leaked child. */
    if (!strcmp(argv[2], "spawnfail")) {
        uint64_t end = now_ms() + 1000;
        while (!remaining && now_ms() < end) {
            pause_tick();
            remaining = waitpid(-1, &status, WNOHANG);
        }
    }
#endif
    assert(remaining == -1 && errno == ECHILD);
    cp_log_stop();
    puts("wired SAP client/security scenario passed");
    return 0;
}
