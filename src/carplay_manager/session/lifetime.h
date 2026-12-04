#ifndef CARPLAY_SESSION_LIFETIME_H
#define CARPLAY_SESSION_LIFETIME_H
#include <stddef.h>
#include <stdint.h>
#include "phase.h"
/* RECORD delivery: the written byte count reaches the end of its queued
 * reply on the control channel (both transports). */
struct cp_record_state {
    unsigned accepted, delivered;
    uint64_t queued_at, delivered_at, write_end;
};
unsigned cp_record_status(size_t body_size);
void cp_record_reset(struct cp_record_state *);
void cp_record_queued(struct cp_record_state *, uint64_t boundary, uint64_t now);
int cp_record_due(const struct cp_record_state *, uint64_t written);
int cp_record_finish(struct cp_record_state *, uint64_t now);
/* Local policy, not an Apple limit: until the session SETUP arrives a control
 * connection must make progress (a complete request) within this time. After
 * SETUP only TEARDOWN or connection loss ends it (one rule for USB and WLAN
 * since 2026-11-08, the former WLAN one). */
#define CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS 45000u
int cp_control_establish_expired(uint64_t progress, uint64_t now, unsigned setup_seen);
/* The session phase is the single source of truth for authentication, the
 * accepted session SETUP and the whole-TEARDOWN drain (CLOSING). */
struct cp_session_lifetime {
    enum cp_session_phase phase;
    uint64_t deadline;
};
int cp_session_closing(const struct cp_session_lifetime *);
/* Whole-TEARDOWN reply drain bound (local policy, both transports). */
#define CP_SESSION_TEARDOWN_DRAIN_MS 2000u
enum cp_session_drain_result {
    CP_SESSION_OPEN,
    CP_SESSION_DRAINING,
    CP_SESSION_DRAINED,
    CP_SESSION_DRAIN_TIMEOUT
};
enum cp_session_drain_result cp_session_drain(const struct cp_session_lifetime *,
                                              int (*drained)(void *), uint64_t (*now)(void *),
                                              void *);
#endif
