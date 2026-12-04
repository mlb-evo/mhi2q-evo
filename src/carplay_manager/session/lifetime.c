#include "lifetime.h"
#include "../airplay/http.h"
#include <string.h>
unsigned cp_record_status(size_t body_size) {
    return body_size ? AP_HTTP_RESPONSE_BAD_REQUEST : AP_HTTP_RESPONSE_OK;
}
void cp_record_reset(struct cp_record_state *record) {
    memset(record, 0, sizeof(*record));
}
void cp_record_queued(struct cp_record_state *record, uint64_t boundary, uint64_t now) {
    if (!record->accepted) {
        record->queued_at = now;
    }
    record->accepted = 1;
    record->write_end = boundary;
}
int cp_record_due(const struct cp_record_state *record, uint64_t written) {
    return record->accepted && !record->delivered && written >= record->write_end;
}
int cp_record_finish(struct cp_record_state *record, uint64_t now) {
    if (!record->accepted || record->delivered) {
        return 0;
    }
    record->delivered = 1;
    record->delivered_at = now;
    return 1;
}
enum cp_session_drain_result cp_session_drain(const struct cp_session_lifetime *lifetime,
                                              int (*drained)(void *), uint64_t (*now)(void *),
                                              void *context) {
    if (!cp_session_closing(lifetime)) {
        return CP_SESSION_OPEN;
    }
    if (drained(context)) {
        return CP_SESSION_DRAINED;
    }
    if (now(context) >= lifetime->deadline) {
        return CP_SESSION_DRAIN_TIMEOUT;
    }
    return CP_SESSION_DRAINING;
}
int cp_session_closing(const struct cp_session_lifetime *lifetime) {
    return lifetime->phase == CP_PHASE_CLOSING;
}
int cp_control_establish_expired(uint64_t progress, uint64_t now, unsigned setup_seen) {
    return !setup_seen && now >= progress && now - progress > CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS;
}
