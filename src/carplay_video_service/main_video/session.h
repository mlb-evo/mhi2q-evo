#ifndef WIRELESS_SCREEN_SESSION_H
#define WIRELESS_SCREEN_SESSION_H
#include "screen_parser.h"
#include "apv_delivery.h"
#define WSS_IDLE_MS 5000u
#define WSS_PARTIAL_MS 2000u
enum wss_state { WSS_RUNNING, WSS_DRAINING, WSS_DONE, WSS_FAILED };
enum wss_error {
    WSS_OK,
    WSS_ARGUMENT,
    WSS_NETWORK_IO,
    WSS_RECEIVE,
    WSS_DECODER,
    WSS_IDLE,
    WSS_PARTIAL,
    WSS_CLOCK,
    WSS_IDR,
    WSS_CANCELLED
};
/* One event-loop owner and one key epoch. Init consumes both connected fds,
 * even on failure. Do not initialize over a live object. No listener, spawn,
 * graphics, callbacks after close, or automatic reconnect. */
struct wss_session {
    struct wsr_stream rx;
    struct wsl_live live;
    int network;
    enum wss_state state;
    enum wss_error error;
    enum wsl_error decoder_error;
    uint64_t now, last_data, partial_since, idr_since;
    unsigned partial, idr_wait;
    size_t startup_discarded_bytes;
    /* Main presentation may remain static after a complete authenticated IDR. */
    unsigned allow_static_video;
    /* Retain framing progress before failure erases the receive/key state. */
    struct {
        uint64_t messages, last_data_ms, partial_age_ms;
        size_t header_bytes, body_bytes, body_length;
        unsigned kind_valid, kind;
    } failure;
};
const char *wss_error_name(enum wss_error);
int wss_init(struct wss_session *, int network_fd, int decoder_fd, const unsigned char shared[32],
             uint64_t connection_id, size_t queue_capacity, uint64_t now_ms);
int wss_init_crypto(struct wss_session *, int network_fd, int decoder_fd, const struct cv_request *,
                    size_t queue_capacity, uint64_t now_ms);
/* Nonblocking, at most 64 KiB input and two sender pump calls per tick.
 * Call regularly even with no readable fds so deadlines run. */
enum wss_state wss_tick(struct wss_session *, uint64_t now_ms);
void wss_cancel(struct wss_session *);
#endif
