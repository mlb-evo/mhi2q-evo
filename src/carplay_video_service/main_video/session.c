#include "session.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static void close_network(struct wss_session *s) {
    if (s->network >= 0) {
        shutdown(s->network, SHUT_RDWR);
        close(s->network);
        s->network = -1;
    }
}
const char *wss_error_name(enum wss_error error) {
    switch (error) {
    case WSS_OK:
        return "none";
    case WSS_ARGUMENT:
        return "argument";
    case WSS_NETWORK_IO:
        return "network_io";
    case WSS_RECEIVE:
        return "receive";
    case WSS_DECODER:
        return "decoder_delivery";
    case WSS_IDLE:
        return "network_idle";
    case WSS_PARTIAL:
        return "partial_message_timeout";
    case WSS_CLOCK:
        return "clock";
    case WSS_IDR:
        return "idr_timeout";
    case WSS_CANCELLED:
        return "cancelled";
    default:
        return "unknown";
    }
}
static enum wss_state fail(struct wss_session *s, enum wss_error error) {
    s->failure.messages = s->rx.messages;
    s->failure.last_data_ms = s->last_data;
    s->failure.partial_age_ms = s->partial ? s->now - s->partial_since : 0;
    s->failure.header_bytes = s->rx.header_n;
    s->failure.body_bytes = s->rx.body_n;
    s->failure.body_length = s->rx.wanted;
    s->failure.kind_valid = s->rx.header_n > CV_FRAME_KIND_OFFSET;
    s->failure.kind = s->failure.kind_valid ? s->rx.header[CV_FRAME_KIND_OFFSET] : 0;
    if (s->rx.failure.error != WSR_OK)
        s->rx.failure.detected_at_ms = s->now;
    s->decoder_error = s->live.error;
    close_network(s);
    wsr_close(&s->rx);
    wsl_close(&s->live);
    s->error = error;
    s->state = WSS_FAILED;
    return s->state;
}
int wss_init_crypto(struct wss_session *s, int network, int decoder,
                    const struct cv_request *request, size_t capacity, uint64_t now) {
    int flags;
    if (!s) {
        if (network >= 0)
            close(network);
        if (decoder >= 0 && decoder != network)
            close(decoder);
        return 0;
    }
    memset(s, 0, sizeof(*s));
    s->network = network;
    s->live.fd = -1;
    s->now = s->last_data = now;
    if (network < 0 || decoder < 0 || network == decoder || !request) {
        if (decoder >= 0 && decoder != network)
            close(decoder);
        fail(s, WSS_ARGUMENT);
        return 0;
    }
    if (!wsl_init(&s->live, decoder, capacity, now)) {
        fail(s, WSS_DECODER);
        return 0;
    }
    flags = fcntl(network, F_GETFL, 0);
    if (flags < 0 || fcntl(network, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(network, F_SETFD, FD_CLOEXEC) < 0) {
        fail(s, WSS_NETWORK_IO);
        return 0;
    }
    if (!wsr_init_crypto(&s->rx, request, wsl_sink, &s->live)) {
        fail(s, WSS_RECEIVE);
        return 0;
    }
    s->state = WSS_RUNNING;
    return 1;
}
int wss_init(struct wss_session *s, int network, int decoder, const unsigned char shared[32],
             uint64_t id, size_t capacity, uint64_t now) {
    struct cv_request request = {0};
    request.mode = CV_CHACHA;
    request.connection_id = id;
    if (shared) {
        memcpy(request.key, shared, sizeof(request.key));
    }
    int rc = wss_init_crypto(s, network, decoder, shared ? &request : NULL, capacity, now);
    volatile unsigned char *p = request.key;
    for (unsigned i = 0; i < sizeof(request.key); i++) {
        p[i] = 0;
    }
    return rc;
}
/* Local startup policy. A short warmup can replay its initial GOP. For a
 * longer warmup request a fresh IDR instead of feeding a seconds-old backlog. */
enum { WSS_STARTUP_REPLAY_MS = 1000 };
static int prepare_decoder(void *arg) {
    struct wss_session *s = arg;
    if (s->state != WSS_RUNNING || !s->rx.idr_started) {
        return 1;
    }
    s->startup_discarded_bytes = wsl_discard_aged_startup(&s->live, WSS_STARTUP_REPLAY_MS);
    if (!s->startup_discarded_bytes) {
        return 1;
    }
    if (!wsr_restart_decoder_output(&s->rx)) {
        return 0;
    }
    s->idr_wait = 1;
    s->idr_since = s->now;
    return 1;
}
static int pump(struct wss_session *s, uint64_t now) {
    if (s->live.fd < 0)
        return s->state == WSS_DRAINING && s->live.error == WSL_OK;
    return wsl_pump_before_ready(&s->live, now, prepare_decoder, s);
}
enum wss_state wss_tick(struct wss_session *s, uint64_t now) {
    unsigned char input[4096];
    unsigned i;
    ssize_t n;
    uint64_t messages;
    if (!s)
        return WSS_FAILED;
    if (s->state == WSS_DONE || s->state == WSS_FAILED)
        return s->state;
    if (now < s->now)
        return fail(s, WSS_CLOCK);
    s->now = now;
    if (!pump(s, now))
        return fail(s, WSS_DECODER);
    if (s->state == WSS_DRAINING) {
        if (s->live.fd < 0)
            s->state = WSS_DONE;
        return s->state;
    }
    if (s->idr_wait && now - s->idr_since >= WSS_PARTIAL_MS)
        return fail(s, WSS_IDR);
    if (s->partial && now - s->partial_since >= WSS_PARTIAL_MS)
        return fail(s, WSS_PARTIAL);
    if (now - s->last_data >= WSS_IDLE_MS &&
        !(s->allow_static_video && s->rx.idr_started && s->live.ready))
        return fail(s, WSS_IDLE);
    for (i = 0; i < 16; i++) {
        n = recv(s->network, input, sizeof(input), 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                break;
            return fail(s, WSS_NETWORK_IO);
        }
        if (!n) {
            close_network(s);
            if (!wsr_finish(&s->rx))
                return fail(s, WSS_RECEIVE);
            s->state = WSS_DRAINING;
            if (!wsl_finish(&s->live))
                return fail(s, WSS_DECODER);
            break;
        }
        messages = s->rx.messages;
        if (!wsr_feed(&s->rx, input, (size_t)n))
            return fail(s, s->live.error == WSL_OK ? WSS_RECEIVE : WSS_DECODER);
        s->last_data = now;
        if (s->rx.width && !s->rx.idr_started) {
            if (!s->idr_wait)
                s->idr_since = now;
            s->idr_wait = 1;
        } else
            s->idr_wait = 0;
        if (s->rx.header_n) {
            if (!s->partial || messages != s->rx.messages)
                s->partial_since = now;
            s->partial = 1;
        } else
            s->partial = 0;
    }
    if (!pump(s, now))
        return fail(s, WSS_DECODER);
    if (s->state == WSS_DRAINING && s->live.fd < 0)
        s->state = WSS_DONE;
    return s->state;
}
void wss_cancel(struct wss_session *s) {
    if (s && s->state != WSS_DONE && s->state != WSS_FAILED)
        fail(s, WSS_CANCELLED);
}
