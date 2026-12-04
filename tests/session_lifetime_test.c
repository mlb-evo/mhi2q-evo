#include "../src/carplay_manager/session/lifetime.h"
#include <assert.h>
#include <string.h>
struct fixture {
    struct cp_session_lifetime state;
    unsigned drain_calls, clock_calls;
    int drained;
    uint64_t now;
};
static int drained(void *context) {
    struct fixture *f = context;
    ++f->drain_calls;
    return f->drained;
}
static uint64_t now(void *context) {
    struct fixture *f = context;
    ++f->clock_calls;
    return f->now;
}
int main(void) {
    struct cp_record_state record = {0};
    assert(cp_record_status(0) == 200 && cp_record_status(1) == 400);
    assert(!cp_record_due(&record, 1000) && !cp_record_finish(&record, 1));
    cp_record_queued(&record, 100, 10);
    assert(record.accepted && !record.delivered && record.queued_at == 10 &&
           record.write_end == 100);
    assert(!cp_record_due(&record, 99) && cp_record_due(&record, 100));
    assert(cp_record_finish(&record, 15) && record.delivered && record.delivered_at == 15);
    cp_record_queued(&record, 200, 20);
    assert(record.queued_at == 10 && record.write_end == 200 && record.delivered_at == 15);
    assert(!cp_record_due(&record, 200) && !cp_record_finish(&record, 30));
    cp_record_reset(&record);
    assert(!record.accepted && !record.delivered && !record.queued_at && !record.delivered_at &&
           !record.write_end);
    /* Drain decisions; whole TEARDOWN itself is covered by session_engine_test. */
    struct fixture f = {0};
    f.state.phase = CP_PHASE_CLOSING;
    f.state.deadline = 1234;
    f.now = 2000;
    f.drained = 1;
    assert(cp_session_drain(&f.state, drained, now, &f) == CP_SESSION_DRAINED &&
           f.drain_calls == 1 && !f.clock_calls);
    f.drained = 0;
    f.now = 1233;
    assert(cp_session_drain(&f.state, drained, now, &f) == CP_SESSION_DRAINING &&
           f.clock_calls == 1);
    f.now = 1234;
    assert(cp_session_drain(&f.state, drained, now, &f) == CP_SESSION_DRAIN_TIMEOUT &&
           f.clock_calls == 2);
    f.state.phase = CP_PHASE_IDLE;
    assert(cp_session_drain(&f.state, drained, now, &f) == CP_SESSION_OPEN && f.drain_calls == 3 &&
           f.clock_calls == 2);
    /* Establish idle: 45000 ms literal, strict, only before session SETUP. */
    assert(!cp_control_establish_expired(1000, 46000, 0));
    assert(cp_control_establish_expired(1000, 46001, 0));
    assert(!cp_control_establish_expired(1000, 900000, 1));
    assert(!cp_control_establish_expired(2000, 1000, 0));
    return 0;
}
