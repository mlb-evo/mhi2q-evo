#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/airplay/control.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static struct usb_airplay_control c;
static struct cp_session session;
/* Each control session starts from a fresh session phase. */
static void control_lifetime(void) {
    memset(&session, 0, sizeof(session));
    c.session = &session;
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
static int zero(const void *p, size_t n) {
    const unsigned char *b = p;
    while (n--)
        if (*b++)
            return 0;
    return 1;
}
static void finish(struct usb_airplay_control_owner owner, enum usb_airplay_control_state state) {
    uint64_t end = now_ms() + 5000;
    while (c.state != state) {
        usb_airplay_control_poll(&c, owner, now_ms());
        assert(now_ms() < end &&
               (c.state != WIRED_CONTROL_FAILED || state == WIRED_CONTROL_FAILED));
        pause_tick();
    }
}
static void cleanup(struct usb_airplay_control_owner owner) {
    usb_airplay_control_stop(&c, now_ms());
    finish(owner, WIRED_CONTROL_DETACHED);
    assert(!c.security.client.pid && c.security.client.fd == -1);
    assert(zero(c.channel.input, sizeof(c.channel.input)) &&
           zero(c.channel.tx, sizeof(c.channel.tx)));
    assert(zero(c.security.key, sizeof(c.security.key)));
}
static void consume(struct usb_airplay_control_owner owner) {
    const unsigned char *p;
    size_t n;
    assert(usb_airplay_control_tx(&c, owner, now_ms(), &p, &n) && n > 1);
    assert(usb_airplay_control_sent(&c, owner, 1, now_ms()));
    assert(usb_airplay_control_tx(&c, owner, now_ms(), &p, &n));
    assert(usb_airplay_control_sent(&c, owner, n, now_ms()));
    assert(!cp_channel_pending(&c.channel) && zero(c.channel.tx, sizeof(c.channel.tx)));
}
/* The control channel forwards session requests; the session layer (the
 * shared engine) answers. A queued reply returns the channel to its phase
 * state at once. */
static void session_answer(struct usb_airplay_control_owner owner, const char *path,
                           unsigned status, enum usb_airplay_control_state resume) {
    const struct ap_http_request *sq;
    const unsigned char *sbody, *p;
    size_t n;
    assert(usb_airplay_control_poll(&c, owner, now_ms()) &&
           c.state == WIRED_CONTROL_SESSION_PENDING);
    assert(usb_airplay_control_session_request(&c, owner, &sq, &sbody, now_ms()) &&
           !strcmp(sq->path, path));
    assert(usb_airplay_control_session_response(&c, owner, status, NULL, 0, now_ms()) &&
           c.state == resume);
    assert(usb_airplay_control_tx(&c, owner, now_ms(), &p, &n));
    assert(usb_airplay_control_sent(&c, owner, n, now_ms()) && c.state == resume);
}
int main(int argc, char **argv) {
    assert(argc == 4);
    assert(!cp_log_start(STDERR_FILENO, "wired_control_test"));
    struct usb_airplay_control_owner owner = {11, 7, 1};
    const char *mode = argv[3];
    usb_airplay_control_init(&c);
    control_lifetime();
    if (!strcmp(mode, "gate")) {
        owner.usb_authenticated = 0;
        assert(!usb_airplay_control_open(&c, argv[1], owner, now_ms()));
        assert(!c.security.client.pid && c.state == WIRED_CONTROL_DETACHED);
        goto done;
    }
    assert(usb_airplay_control_open(&c, argv[1], owner, now_ms()));
    if (!strcmp(mode, "clock") || !strcmp(mode, "idle")) {
        uint64_t tick = !strcmp(mode, "clock")
                            ? c.now_ms - 1
                            : c.now_ms + CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS + 1;
        assert(!usb_airplay_control_poll(&c, owner, tick));
        assert(c.state == WIRED_CONTROL_FAILED && !c.security.client.pid);
        cleanup(owner);
        goto done;
    }
    unsigned char setup[AP_HTTP_MAX], auth[256];
    FILE *f = fopen(argv[2], "rb");
    assert(f);
    size_t setup_n = fread(setup, 1, sizeof(setup), f);
    assert(!ferror(f) && feof(f) && !fclose(f));
    int h = snprintf((char *)auth, sizeof(auth),
                     "POST /auth-setup %s\r\nCSeq: 1\r\nContent-Length: 33\r\n\r\n",
                     !strcmp(mode, "rtsp") ? "RTSP/1.0" : "HTTP/1.1");
    assert(h > 0 && (unsigned)h + MFI_SAP_REQUEST_SIZE <= sizeof(auth));
    memset(auth + h, 0, MFI_SAP_REQUEST_SIZE);
    auth[h] = 1;
    size_t auth_n = (unsigned)h + MFI_SAP_REQUEST_SIZE;
    if (!strcmp(mode, "framing")) {
        static const unsigned char bad[] =
            "POST /auth-setup HTTP/1.1\r\nContent-Length: 33\r\nContent-Length: 33\r\n\r\n";
        assert(usb_airplay_control_feed(&c, owner, bad, sizeof(bad) - 1, now_ms()));
        assert(!usb_airplay_control_poll(&c, owner, now_ms()) && c.state == WIRED_CONTROL_FAILED);
        cleanup(owner);
        goto done;
    }
    if (!strcmp(mode, "beforeauth")) {
        /* Before authentication the session layer refuses (403); the
         * control session stays in WAIT_AUTH. */
        assert(usb_airplay_control_feed(&c, owner, setup, setup_n, now_ms()));
        session_answer(owner, "/session", 403, WIRED_CONTROL_WAIT_AUTH);
        assert(session.lifetime.phase == CP_PHASE_CONNECTED && !c.security.client.pid);
        cleanup(owner);
        goto done;
    }
    for (size_t i = 0; i < auth_n; ++i) {
        assert(usb_airplay_control_feed(&c, owner, auth + i, 1, now_ms()));
        assert(usb_airplay_control_poll(&c, owner, now_ms()));
        if (i + 1 < auth_n)
            assert(c.state == WIRED_CONTROL_WAIT_AUTH && !c.security.client.pid);
    }
    if (!strcmp(mode, "cancelpending")) {
        assert(c.state == WIRED_CONTROL_AUTH_PENDING);
        assert(!usb_airplay_control_open(&c, argv[1], owner, now_ms()));
        cleanup(owner);
        control_lifetime(); /* A new control session starts a new session phase. */
        assert(usb_airplay_control_open(&c, argv[1], owner, now_ms()));
        cleanup(owner);
        goto done;
    }
    /* The auth reply is queued and the session is authenticated at once. */
    finish(owner, WIRED_CONTROL_WAIT_SETUP);
    assert(session.lifetime.phase == CP_PHASE_AUTHENTICATED);
    const unsigned char *p;
    size_t n;
    assert(usb_airplay_control_tx(&c, owner, now_ms(), &p, &n));
    struct ap_http_request q;
    assert(ap_http_parse(p, n, &q) == 1 && q.response &&
           q.body == (!strcmp(mode, "max") ? MFI_SAP_RESPONSE_MAX : MFI_SAP_RESPONSE_MIN) &&
           !strcmp(q.cseq, "1"));
    assert(!memcmp(p, !strcmp(mode, "rtsp") ? "RTSP/1.0" : "HTTP/1.1", 8));
    for (size_t i = q.head; i < n; ++i)
        assert(p[i] == 'R');
    if (!strcmp(mode, "staleusb") || !strcmp(mode, "stalecontrol") || !strcmp(mode, "revoked")) {
        assert(usb_airplay_control_sent(&c, owner, 1, now_ms()));
        if (!strcmp(mode, "staleusb"))
            owner.usb_epoch++;
        if (!strcmp(mode, "stalecontrol"))
            owner.control_epoch++;
        if (!strcmp(mode, "revoked"))
            owner.usb_authenticated = 0;
        assert(!usb_airplay_control_tx(&c, owner, now_ms(), &p, &n) && !p && !n);
        assert(c.state == WIRED_CONTROL_FAILED && zero(c.channel.tx, sizeof(c.channel.tx)));
        cleanup(owner);
        goto done;
    }
    if (!strcmp(mode, "writebound")) {
        assert(!usb_airplay_control_sent(&c, owner, n + 1, now_ms()));
        assert(c.state == WIRED_CONTROL_FAILED);
        cleanup(owner);
        goto done;
    }
    if (!strcmp(mode, "inputbound")) {
        assert(!usb_airplay_control_feed(&c, owner, setup, sizeof(c.channel.input) + 1, now_ms()));
        assert(c.state == WIRED_CONTROL_FAILED && zero(c.channel.input, sizeof(c.channel.input)));
        cleanup(owner);
        goto done;
    }
    if (strcmp(mode, "partial"))
        consume(owner);
    if (!strcmp(mode, "replay")) {
        assert(usb_airplay_control_feed(&c, owner, auth, auth_n, now_ms()));
        assert(usb_airplay_control_poll(&c, owner, now_ms()));
        assert(c.state == WIRED_CONTROL_AUTH_PENDING);
        finish(owner, WIRED_CONTROL_WAIT_SETUP);
        consume(owner);
    }
    if (!strcmp(mode, "presession")) {
        /* After auth-setup and before the session SETUP, RECORD and /command
         * go to the session layer and the channel returns to WAIT_SETUP. */
        static const unsigned char record[] =
            "RECORD rtsp://receiver RTSP/1.0\r\nCSeq: 3\r\nContent-Length: 0\r\n\r\n";
        static const unsigned char command[] =
            "POST /command RTSP/1.0\r\nCSeq: 4\r\nContent-Length: 0\r\n\r\n";
        assert(c.state == WIRED_CONTROL_WAIT_SETUP &&
               session.lifetime.phase == CP_PHASE_AUTHENTICATED);
        assert(usb_airplay_control_feed(&c, owner, record, sizeof(record) - 1, now_ms()));
        session_answer(owner, "rtsp://receiver", 455, WIRED_CONTROL_WAIT_SETUP);
        assert(usb_airplay_control_feed(&c, owner, command, sizeof(command) - 1, now_ms()));
        session_answer(owner, "/command", 200, WIRED_CONTROL_WAIT_SETUP);
        cleanup(owner);
        goto done;
    }
    /* A complete pipelined SETUP runs while the auth reply is still being
     * written (WLAN rule): the reply stays queued ahead of later output. */
    assert(usb_airplay_control_feed(&c, owner, setup, setup_n, now_ms()));
    if (!strcmp(mode, "partial")) {
        assert(usb_airplay_control_sent(&c, owner, 1, now_ms()));
        finish(owner, WIRED_CONTROL_SETUP_PREPARED);
        assert(cp_channel_pending(&c.channel) == n - 1);
        consume(owner);
    }
    if (!strcmp(mode, "invalid")) {
        assert(!usb_airplay_control_poll(&c, owner, now_ms()));
        assert(c.state == WIRED_CONTROL_FAILED);
        cleanup(owner);
        goto done;
    }
    if (!strcmp(mode, "refused")) {
        /* A stream SETUP or unparsable body is not the session SETUP: the
         * session layer answers (400) and the channel returns to WAIT_SETUP. */
        session_answer(owner, "/session", 400, WIRED_CONTROL_WAIT_SETUP);
        assert(session.lifetime.phase == CP_PHASE_AUTHENTICATED);
        cleanup(owner);
        goto done;
    }
    if (!strcmp(mode, "decryptfail")) {
        finish(owner, WIRED_CONTROL_FAILED);
        assert(!cp_channel_pending(&c.channel) && zero(c.security.key, sizeof(c.security.key)));
        cleanup(owner);
        goto done;
    }
    finish(owner, WIRED_CONTROL_SETUP_PREPARED);
    assert(!usb_airplay_control_tx(&c, owner, now_ms(), &p, &n));
    unsigned char key[WIRED_SCREEN_KEY_BYTES], iv[WIRED_SCREEN_IV_BYTES];
    assert(usb_airplay_control_screen_keys(&c, owner, 77, key, iv, now_ms()));
    /* Independent vector checked by Python through protocol-data stdout. */
    assert(fwrite(key, 1, sizeof(key), stdout) == sizeof(key));
    assert(fwrite(iv, 1, sizeof(iv), stdout) == sizeof(iv));
    mss_wipe(key, sizeof(key));
    mss_wipe(iv, sizeof(iv));
    if (!strcmp(mode, "keyrevoke")) {
        owner.usb_epoch++;
        memset(key, 0x55, sizeof(key));
        memset(iv, 0x55, sizeof(iv));
        assert(!usb_airplay_control_screen_keys(&c, owner, 77, key, iv, now_ms()));
        assert(zero(key, sizeof(key)) && zero(iv, sizeof(iv)) &&
               zero(c.security.key, sizeof(c.security.key)));
        cleanup(owner);
        goto done;
    }
    /* Test-only caller response: no listener/resource allocation is implied. */
    static const unsigned char trailing[] =
        "SETUP /stream RTSP/1.0\r\nCSeq: 3\r\nContent-Length: 0\r\n\r\n";
    assert(usb_airplay_control_feed(&c, owner, trailing, sizeof(trailing) - 1, now_ms()));
    /* Reuse the independent request's valid dictionary as a synthetic response body. */
    assert(ap_http_parse(setup, setup_n, &q) == 1);
    assert(usb_airplay_control_setup_response(&c, owner, setup + q.head, q.body, now_ms()));
    assert(c.state == WIRED_CONTROL_READY && session.lifetime.phase == CP_PHASE_SESSION);
    assert(c.channel.input_n == sizeof(trailing) - 1);
    consume(owner);
    assert(usb_airplay_control_poll(&c, owner, now_ms()));
    const struct ap_http_request *session_request;
    const unsigned char *session_body;
    assert(
        usb_airplay_control_session_request(&c, owner, &session_request, &session_body, now_ms()));
    assert(!strcmp(session_request->method, "SETUP") && session_request->body == 0);
    assert(usb_airplay_control_session_response(&c, owner, AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT,
                                                NULL, 0, now_ms()));
    assert(!c.channel.input_n && !c.session->record.delivered && c.state == WIRED_CONTROL_READY);
    consume(owner);
    static const unsigned char record[] =
        "RECORD /session RTSP/1.0\r\nCSeq: 4\r\nContent-Length: 0\r\n\r\n";
    assert(usb_airplay_control_feed(&c, owner, record, sizeof(record) - 1, now_ms()));
    assert(usb_airplay_control_poll(&c, owner, now_ms()));
    assert(usb_airplay_control_session_response(&c, owner, AP_HTTP_RESPONSE_OK, NULL, 0, now_ms()));
    /* RECORD delivery is the engine's (cp_session_control_written). */
    consume(owner);
    assert(c.state == WIRED_CONTROL_READY);
    cleanup(owner);
done:
    cp_log_stop();
    return 0;
}
