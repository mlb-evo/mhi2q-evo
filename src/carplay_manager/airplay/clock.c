/* Monotonic/NTP clocks and AirPlay timing synchronization. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "clock.h"
#include <float.h>
#include <string.h>
#include <time.h>
#include <limits.h>
uint64_t airplay_clock_now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * AP_TIME_MS_PER_SECOND + (unsigned)t.tv_nsec / AP_TIME_NS_PER_MS;
}
uint64_t airplay_clock_now_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * AP_TIME_NS_PER_SECOND + (unsigned)t.tv_nsec;
}
uint64_t airplay_clock_ntp(const struct airplay_clock *clock, uint64_t ns) {
    uint64_t elapsed = ns >= clock->mono_ns ? ns - clock->mono_ns : 0;
    return clock->ntp + (elapsed / AP_TIME_NS_PER_SECOND) * AP_TIME_NTP_SCALE +
           (elapsed % AP_TIME_NS_PER_SECOND) * AP_TIME_NTP_SCALE / AP_TIME_NS_PER_SECOND;
}
int airplay_clock_init(struct airplay_clock *clock) {
    struct timespec wall;
    unsigned i;
    memset(clock, 0, sizeof(*clock));
    clock->mono_ns = airplay_clock_now_ns();
    if (!clock->mono_ns || clock_gettime(CLOCK_REALTIME, &wall))
        return 0;
    clock->ntp = ((uint64_t)wall.tv_sec + AP_TIME_NTP_EPOCH_SECONDS) * AP_TIME_NTP_SCALE +
                 (uint64_t)wall.tv_nsec * AP_TIME_NTP_SCALE / AP_TIME_NS_PER_SECOND;
    clock->best_rtt = DBL_MAX;
    clock->picks = AP_CLOCK_PICK_COUNT;
    for (i = 0; i < AP_CLOCK_DELAY_WINDOW; i++)
        clock->delays[i] = DBL_MAX;
    clock->initialized = 1;
    return 1;
}
void airplay_clock_write_stamp(unsigned char *p, uint64_t stamp) {
    unsigned i;
    for (i = 0; i < AP_TIME_STAMP_BYTES; i++)
        p[i] = (unsigned char)(stamp >> ((AP_TIME_STAMP_BYTES - 1 - i) * CHAR_BIT));
}
uint64_t airplay_clock_read_stamp(const unsigned char *p) {
    uint64_t stamp = 0;
    unsigned i;
    for (i = 0; i < AP_TIME_STAMP_BYTES; i++)
        stamp = (stamp << CHAR_BIT) | p[i];
    return stamp;
}
/* Modular NTP64 differences handle epoch rollover without signed overflow. */
double airplay_clock_difference(uint64_t a, uint64_t b) {
    uint64_t delta = a - b;
    return delta <= INT64_MAX ? (double)delta / AP_TIME_NTP_SCALE
                              : -(double)(0 - delta) / AP_TIME_NTP_SCALE;
}
void airplay_clock_adjust(struct airplay_clock *clock, const unsigned char *p, uint64_t ns) {
    uint64_t t1 = airplay_clock_read_stamp(p + AP_TIME_ORIGINATE_OFFSET);
    uint64_t t2 = airplay_clock_read_stamp(p + AP_TIME_RECEIVE_OFFSET);
    uint64_t t3 = airplay_clock_read_stamp(p + AP_TIME_TRANSMIT_OFFSET);
    uint64_t t4 = airplay_clock_ntp(clock, ns);
    double rtt, offset, applied;
    unsigned i, use = 1;
    if (!clock->pending_valid || t1 != clock->pending)
        return;
    clock->pending_valid = 0;
    rtt = airplay_clock_difference(t4, t1) - airplay_clock_difference(t3, t2);
    offset = (airplay_clock_difference(t2, t1) + airplay_clock_difference(t3, t4)) / 2.0;
    if (rtt < 0)
        return;
    if (rtt < clock->best_rtt) {
        clock->best_rtt = rtt;
        clock->best_offset = offset;
    }
    if (--clock->picks)
        return;
    for (i = 0; i < AP_CLOCK_DELAY_WINDOW; i++)
        if (clock->best_rtt > clock->delays[i])
            use = 0;
    clock->delays[clock->delay_index] = clock->best_rtt;
    clock->delay_index = (clock->delay_index + 1) % AP_CLOCK_DELAY_WINDOW;
    if (use) {
        offset = clock->best_offset;
        unsigned step =
            !clock->synced || offset > AP_CLOCK_STEP_SECONDS || offset < -AP_CLOCK_STEP_SECONDS;
        applied = step ? offset : offset / AP_CLOCK_SLEW_DIVISOR;
        /* Half-sum bounds the correction to the signed NTP64 range. */
        if (applied >= 0)
            clock->ntp += (uint64_t)(applied * AP_TIME_NTP_SCALE);
        else
            clock->ntp -= (uint64_t)(-applied * AP_TIME_NTP_SCALE);
        if (step) {
            for (i = 0; i < AP_CLOCK_DELAY_WINDOW; i++)
                clock->delays[i] = DBL_MAX;
            clock->delay_index = 0;
            clock->synced = 1;
        }
    }
    clock->best_rtt = DBL_MAX;
    clock->picks = AP_CLOCK_PICK_COUNT;
}
unsigned airplay_clock_timing_type(const unsigned char *p, size_t n) {
    if (n != AP_TIME_TIMING_BYTES || p[AP_TIME_TIMING_VERSION_OFFSET] != AP_TIME_TIMING_VERSION ||
        p[AP_TIME_TIMING_RESERVED_OFFSET] != AP_TIME_TIMING_RESERVED ||
        p[AP_TIME_TIMING_LENGTH_OFFSET] != AP_TIME_TIMING_LENGTH_WORDS ||
        (p[AP_TIME_TIMING_TYPE_OFFSET] != AP_TIME_TIMING_REQUEST &&
         p[AP_TIME_TIMING_TYPE_OFFSET] != AP_TIME_TIMING_RESPONSE)) {
        return 0;
    }
    return p[AP_TIME_TIMING_TYPE_OFFSET];
}
int airplay_clock_timing_reply(const struct airplay_clock *clock, unsigned char *p,
                               uint64_t now_ns) {
    uint64_t time =
        clock->initialized && now_ns >= clock->mono_ns ? airplay_clock_ntp(clock, now_ns) : 0;
    if (!time) {
        return 0;
    }
    p[AP_TIME_TIMING_TYPE_OFFSET] = AP_TIME_TIMING_RESPONSE;
    memcpy(p + AP_TIME_ORIGINATE_OFFSET, p + AP_TIME_TRANSMIT_OFFSET, AP_TIME_STAMP_BYTES);
    airplay_clock_write_stamp(p + AP_TIME_RECEIVE_OFFSET, time);
    airplay_clock_write_stamp(p + AP_TIME_TRANSMIT_OFFSET, time);
    return 1;
}
int airplay_clock_timing_request(struct airplay_clock *clock, unsigned char *p, uint64_t now_ns) {
    if (!clock->initialized || now_ns < clock->mono_ns) {
        return 0;
    }
    memset(p, 0, AP_TIME_TIMING_BYTES);
    p[AP_TIME_TIMING_VERSION_OFFSET] = AP_TIME_TIMING_VERSION;
    p[AP_TIME_TIMING_TYPE_OFFSET] = AP_TIME_TIMING_REQUEST;
    p[AP_TIME_TIMING_RESERVED_OFFSET] = AP_TIME_TIMING_RESERVED;
    p[AP_TIME_TIMING_LENGTH_OFFSET] = AP_TIME_TIMING_LENGTH_WORDS;
    clock->pending = airplay_clock_ntp(clock, now_ns);
    clock->pending_valid = 0;
    airplay_clock_write_stamp(p + AP_TIME_TRANSMIT_OFFSET, clock->pending);
    return 1;
}
