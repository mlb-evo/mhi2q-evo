#ifndef WLAN_RECEIVER_LATENCY_H
#define WLAN_RECEIVER_LATENCY_H
/* Local diagnostic policy, not protocol fields. All times are CLOCK_MONOTONIC.
 * Stage elapsed time includes scheduling/preemption, not just CPU execution. */
#include <stdint.h>
#include <string.h>
#define RX_LATENCY_REPORT_INTERVAL_NS UINT64_C(2000000000)
enum rx_latency_stage {
    RX_LATENCY_IDLE,
    RX_LATENCY_NATIVE,
    RX_LATENCY_STARTUP,
    RX_LATENCY_SAP,
    RX_LATENCY_MDNS_TICK,
    RX_LATENCY_HANDOFF,
    RX_LATENCY_TIMING_SEND,
    RX_LATENCY_AUDIO,
    RX_LATENCY_VIDEO,
    RX_LATENCY_RESOURCE,
    RX_LATENCY_PRESELECT,
    RX_LATENCY_SELECT,
    RX_LATENCY_WAKE,
    RX_LATENCY_MDNS_IO,
    RX_LATENCY_ACCEPT,
    RX_LATENCY_CONTROL_READ,
    RX_LATENCY_CONTROL_WRITE,
    RX_LATENCY_EVENT_ACCEPT,
    RX_LATENCY_EVENT_READ,
    RX_LATENCY_EVENT_WRITE,
    RX_LATENCY_IAP_READ,
    RX_LATENCY_TIMING_READ,
    RX_LATENCY_APPLICATION,
    RX_LATENCY_TEARDOWN,
    RX_LATENCY_REPORT,
    RX_LATENCY_STAGE_COUNT
};
struct rx_latency_sample {
    uint64_t calls, total_ns, max_ns, max_at_ns;
};
struct rx_latency {
    struct rx_latency_sample stage[RX_LATENCY_STAGE_COUNT], loop;
    uint64_t stage_at_ns, loop_at_ns, report_at_ns;
    enum rx_latency_stage current;
};
static inline void rx_latency_add(struct rx_latency_sample *s, uint64_t begin, uint64_t end) {
    if (!begin || end < begin)
        return;
    uint64_t elapsed = end - begin;
    ++s->calls;
    s->total_ns += elapsed;
    if (elapsed > s->max_ns) {
        s->max_ns = elapsed;
        s->max_at_ns = begin;
    }
}
static inline void rx_latency_mark(struct rx_latency *m, enum rx_latency_stage next, uint64_t now) {
    if (m->stage_at_ns)
        rx_latency_add(&m->stage[m->current], m->stage_at_ns, now);
    m->current = next;
    m->stage_at_ns = now;
}
static inline void rx_latency_loop(struct rx_latency *m, uint64_t now) {
    rx_latency_add(&m->loop, m->loop_at_ns, now);
    m->loop_at_ns = now;
}
static inline int rx_latency_due(const struct rx_latency *m, uint64_t now) {
    return m->report_at_ns && now >= m->report_at_ns &&
           now - m->report_at_ns >= RX_LATENCY_REPORT_INTERVAL_NS;
}
static inline void rx_latency_reset(struct rx_latency *m, uint64_t now) {
    memset(m->stage, 0, sizeof(m->stage));
    memset(&m->loop, 0, sizeof(m->loop));
    m->report_at_ns = now;
}
#endif
