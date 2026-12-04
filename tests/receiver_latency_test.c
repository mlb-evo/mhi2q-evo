#include "../src/carplay_manager/wlan/receiver_latency.h"
#include <assert.h>
int main(void) {
    struct rx_latency m = {0};
    rx_latency_reset(&m, 100);
    rx_latency_loop(&m, 100);
    rx_latency_mark(&m, RX_LATENCY_VIDEO, 100);
    rx_latency_mark(&m, RX_LATENCY_RESOURCE, 150);
    rx_latency_mark(&m, RX_LATENCY_SELECT, 160);
    rx_latency_mark(&m, RX_LATENCY_WAKE, 260);
    /* A continue closes its last stage on the next loop boundary. */
    rx_latency_loop(&m, 280);
    rx_latency_mark(&m, RX_LATENCY_VIDEO, 280);
    rx_latency_mark(&m, RX_LATENCY_RESOURCE, 300);
    assert(m.stage[RX_LATENCY_VIDEO].calls == 2);
    assert(m.stage[RX_LATENCY_VIDEO].total_ns == 70);
    assert(m.stage[RX_LATENCY_VIDEO].max_ns == 50);
    assert(m.stage[RX_LATENCY_VIDEO].max_at_ns == 100);
    assert(m.stage[RX_LATENCY_SELECT].max_ns == 100);
    assert(m.stage[RX_LATENCY_WAKE].total_ns == 20);
    assert(m.loop.calls == 1 && m.loop.max_ns == 180);
    assert(!rx_latency_due(&m, 100 + RX_LATENCY_REPORT_INTERVAL_NS - 1));
    assert(rx_latency_due(&m, 100 + RX_LATENCY_REPORT_INTERVAL_NS));
    rx_latency_reset(&m, 300);
    assert(!m.loop.calls && !m.stage[RX_LATENCY_VIDEO].calls);
    rx_latency_mark(&m, RX_LATENCY_APPLICATION, 320);
    assert(m.stage[RX_LATENCY_RESOURCE].total_ns == 20);
    struct rx_latency_sample sample = {0};
    rx_latency_add(&sample, 100, 99);
    rx_latency_add(&sample, 0, 99);
    assert(!sample.calls); /* Failed/reversed clock observations never underflow. */
    return 0;
}
