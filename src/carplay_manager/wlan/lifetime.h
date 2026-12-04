#ifndef WLAN_LIFETIME_H
#define WLAN_LIFETIME_H
#include <stdint.h>
/* Local experiment policy, not AirPlay protocol limits. Zero means service lifetime. */
#define WR_SERVICE_SECONDS 0
#define WR_MIN_PROBE_SECONDS 10u
#define WR_MAX_PROBE_SECONDS 600u
#define WR_ALARM_GRACE_SECONDS 5u
#define WR_SAP_BUDGET_MS 40000u
static inline uint64_t wr_lifetime_deadline(uint64_t start_ms, unsigned seconds) {
    return seconds ? start_ms + (uint64_t)seconds * 1000u : 0;
}
static inline int wr_lifetime_expired(uint64_t deadline_ms, uint64_t now_ms) {
    return deadline_ms && now_ms >= deadline_ms;
}
static inline int wr_lifetime_has_budget(uint64_t deadline_ms, uint64_t now_ms,
                                         uint64_t budget_ms) {
    return !deadline_ms || (now_ms < deadline_ms && deadline_ms - now_ms >= budget_ms);
}
#endif
