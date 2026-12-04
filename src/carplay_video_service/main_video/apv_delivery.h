#ifndef WIRELESS_SCREEN_LIVE_H
#define WIRELESS_SCREEN_LIVE_H
#include <stddef.h>
#include <stdint.h>
#define WSL_LIMIT (8u * 1024u * 1024u)
#define WSL_READY_MS 5000u
/* Delivery age starts at readiness for startup bytes, enqueue time thereafter. */
#define WSL_AGE_MS 500u
enum wsl_error {
    WSL_OK,
    WSL_ARGUMENT,
    WSL_IO,
    WSL_CLOSED,
    WSL_PROTOCOL,
    WSL_OVERFLOW,
    WSL_READY_TIMEOUT,
    WSL_STALE,
    WSL_CLOCK
};
/* Single event-loop owner. No worker thread, endpoint publication or reconnect.
 * fd belongs to this object even if init fails. Pump before feeding screen_rx;
 * queued bytes use the last pump's monotonic time (conservative age bound).
 * A new decoder connection requires a fresh stream/key epoch and IDR policy. */
struct wsl_live {
    int fd;
    unsigned char *queue;
    size_t capacity, head, used;
    uint64_t now, opened;
    struct {
        size_t bytes;
        uint64_t at;
    } ages[64];
    unsigned age_head, age_count, ready, finishing;
    /* Retained before queue destruction; timestamps use the owner's sampled clock. */
    uint64_t ready_at, failure_at, failure_oldest_age_ms, failure_delivery_age_ms;
    size_t failure_queued_bytes;
    enum wsl_error error;
};
int wsl_init(struct wsl_live *, int fd, size_t capacity, uint64_t now_ms);
/* Suitable as wsr_sink. Failure closes the fd and discards the entire queue. */
int wsl_sink(void *, const unsigned char *, size_t);
/* Nonblocking: consumes bounded control input and writes at most 64 KiB.
 * Only readiness R is supported; do not publish a v2 view-control endpoint. */
typedef int (*wsl_before_ready)(void *);
int wsl_pump_before_ready(struct wsl_live *, uint64_t now_ms, wsl_before_ready, void *);
static inline int wsl_pump(struct wsl_live *live, uint64_t now_ms) {
    return wsl_pump_before_ready(live, now_ms, NULL, NULL);
}
/* Only before the first ready transition, when no byte has been sent. */
size_t wsl_discard_aged_startup(struct wsl_live *, uint64_t replay_limit_ms);
/* Graceful EOF: reject further input, drain within the same deadlines, close. */
int wsl_finish(struct wsl_live *);
/* Immediate abort; queued bytes are discarded. */
void wsl_close(struct wsl_live *);
#endif
