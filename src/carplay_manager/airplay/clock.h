#ifndef AIRPLAY_CLOCK_H
#define AIRPLAY_CLOCK_H
#include <stddef.h>
#include <stdint.h>
/* AirPlay timing wire constants and transport-independent clock policy. */
#define AP_TIME_NS_PER_SECOND 1000000000ULL
#define AP_TIME_NS_PER_MS 1000000ULL
#define AP_TIME_MS_PER_SECOND 1000ULL
#define AP_TIME_NTP_EPOCH_SECONDS 2208988800ULL
#define AP_TIME_NTP_SCALE 4294967296ULL
#define AP_TIME_TIMING_VERSION 0x80u
#define AP_TIME_TIMING_REQUEST 210u
#define AP_TIME_TIMING_RESPONSE 211u
enum {
    AP_TIME_TIMING_VERSION_OFFSET = 0,
    AP_TIME_TIMING_TYPE_OFFSET = 1,
    AP_TIME_TIMING_RESERVED_OFFSET = 2,
    AP_TIME_TIMING_LENGTH_OFFSET = 3,
    AP_TIME_TIMING_RESERVED = 0
};
#define AP_TIME_STAMP_BYTES 8u
#define AP_TIME_TIMING_PREFIX_BYTES 8u
#define AP_TIME_RTCP_WORD_BYTES 4u
#define AP_TIME_ORIGINATE_OFFSET AP_TIME_TIMING_PREFIX_BYTES
#define AP_TIME_RECEIVE_OFFSET (AP_TIME_ORIGINATE_OFFSET + AP_TIME_STAMP_BYTES)
#define AP_TIME_TRANSMIT_OFFSET (AP_TIME_RECEIVE_OFFSET + AP_TIME_STAMP_BYTES)
#define AP_TIME_TIMING_BYTES (AP_TIME_TRANSMIT_OFFSET + AP_TIME_STAMP_BYTES)
#define AP_TIME_TIMING_LENGTH_WORDS (AP_TIME_TIMING_BYTES / AP_TIME_RTCP_WORD_BYTES - 1u)
/* Local clock policy, following the reference's sampling/filtering choices. */
#define AP_CLOCK_DELAY_WINDOW 8u
#define AP_CLOCK_PICK_COUNT 2u
#define AP_CLOCK_STEP_SECONDS 0.128
#define AP_CLOCK_SLEW_DIVISOR 8.0
/* Receiver polling policy for its own timing requests; not a wire limit. */
#define AP_CLOCK_REQUEST_INTERVAL_MS 1000u
struct airplay_clock {
    uint64_t mono_ns, ntp, pending;
    unsigned initialized, pending_valid, synced, picks, delay_index;
    double best_rtt, best_offset, delays[AP_CLOCK_DELAY_WINDOW];
};
/* Monotonic host time; zero indicates clock_gettime failure. */
uint64_t airplay_clock_now_ms(void);
uint64_t airplay_clock_now_ns(void);
int airplay_clock_init(struct airplay_clock *clock);
uint64_t airplay_clock_ntp(const struct airplay_clock *clock, uint64_t ns);
void airplay_clock_write_stamp(unsigned char *, uint64_t);
uint64_t airplay_clock_read_stamp(const unsigned char *p);
double airplay_clock_difference(uint64_t a, uint64_t b);
void airplay_clock_adjust(struct airplay_clock *clock, const unsigned char *p, uint64_t ns);
/* The type (AP_TIME_TIMING_REQUEST or _RESPONSE) of a well-formed timing
 * packet: exact size, version, reserved byte and length; 0 otherwise. */
unsigned airplay_clock_timing_type(const unsigned char *, size_t);
/* Answers a timing request in place (one rule for USB and WLAN): the reply
 * echoes its transmit time as originate; receive = transmit = now. 0 when
 * the clock has no time for now_ns. */
int airplay_clock_timing_reply(const struct airplay_clock *, unsigned char *, uint64_t now_ns);
/* Builds a timing request (one rule for USB and WLAN) carrying now as its
 * transmit time and records that time as the pending originate. The caller
 * sets pending_valid only after the request was sent. 0 without a clock. */
int airplay_clock_timing_request(struct airplay_clock *, unsigned char *, uint64_t now_ns);
#endif
