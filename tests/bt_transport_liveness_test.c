/* Execute the real RFCOMM step with a prepared bootstrap and no SI manager.
 * SDK sends/closes and the later application tick are deterministic boundaries. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../src/common/async_log.h"
#include "../src/common/iap2/iap2_carplay_control.h"
struct iap2_bt_link;
static void bt_wireless_runtime_message(struct iap2_bt_link *, unsigned, const unsigned char *,
                                        unsigned);
#include "../src/common/iap2/iap2_bt_link.h"
static struct iap2_bt_link rf_link;
static struct iap2_carplay_state bw_control;
static unsigned rf_connected, rf_closed, rf_close_called, rf_expired, rf_fault, rf_credits;
static unsigned bw_alive, bw_bootstrap_ready;
static unsigned rf_channel[128], rf_packets[IAP2_BT_LINK_TX][64];
static unsigned rf_sent[IAP2_BT_LINK_TX], rf_done[IAP2_BT_LINK_TX];
static int rf_credit_rc, rf_send_rc[IAP2_BT_LINK_TX];
static uint64_t rf_opened_at, rf_auth_success_at, bw_start_generation, bw_start_wait_generation;
static uint64_t rf_marker_submitted_at;
static unsigned marker_diagnostics;
static void bt_rfcomm_marker_diagnostic(const char *stage, int status, uint64_t now) {
    assert(status == -1 && now == 100);
    assert(!strcmp(stage, "submit") || !strcmp(stage, "result"));
    ++marker_diagnostics;
}
static uint64_t bw_start_tx_generation[IAP2_BT_LINK_TX];
static unsigned bw_start_wait_slot, sends, closes;
static uint64_t bt_rfcomm_now_ms(void) {
    return 100;
}
static void bt_rfcomm_request_close(void) {
    closes++;
    rf_close_called = 1;
}
static int fake_credit(void *channel, unsigned char count) {
    (void)channel;
    (void)count;
    return 0;
}
static int fake_send(void *channel, void *packet) {
    assert(channel == rf_channel && packet == rf_packets[0]);
    sends++;
    return 2; /* Independent SDK pending-result vector. */
}
#define RF_CREDIT fake_credit
#define RF_SEND fake_send
static void bt_rfcomm_record(unsigned kind, unsigned status, const void *data, unsigned size) {
    (void)kind;
    (void)status;
    (void)data;
    (void)size;
}
static void bt_wireless_runtime_tick(struct iap2_bt_link *link) {
    (void)link;
}
static void bt_wireless_runtime_message(struct iap2_bt_link *link, unsigned message,
                                        const unsigned char *data, unsigned size) {
    (void)link;
    (void)message;
    (void)data;
    (void)size;
}
#include "bt_transport_step_under_test.h"
static void reset(void) {
    memset(rf_sent, 0, sizeof(rf_sent));
    memset(rf_done, 0, sizeof(rf_done));
    rf_connected = 1;
    rf_closed = rf_close_called = rf_expired = rf_fault = rf_credits = 0;
    sends = closes = 0;
    bw_alive = 0;
    bw_bootstrap_ready = 1;
    rf_opened_at = bt_rfcomm_now_ms();
    iap2_bt_link_init(&rf_link);
    rf_link.application_message = bt_wireless_runtime_message;
}
int main(void) {
    (void)iap2_bt_auth_backend_result; /* Backend callback is outside this transport test. */
    static const unsigned char detection[] = {0xff, 0x55, 0x02, 0x00, 0xee, 0x10};
    reset();
    assert(!rf_link.core.auth_success && !rf_link.core.identify_accepted);
    bt_rfcomm_step();
    assert(sends == 1 && !closes && !rf_expired && !bw_alive);
    assert(rf_link.tx_size[0] == sizeof(detection));
    assert(!memcmp(rf_link.tx[0], detection, sizeof(detection)));

    reset();
    bw_alive = 1;
    bt_rfcomm_step();
    assert(sends == 1 && !closes && !rf_expired);
    assert(!memcmp(rf_link.tx[0], detection, sizeof(detection)));
    reset();
    bw_bootstrap_ready = 0;
    bt_rfcomm_step();
    assert(!sends && closes == 1 && rf_expired);
    reset();
    bw_alive = 1;
    rf_link.core.auth_failure = 1;
    bt_rfcomm_step();
    assert(!sends && closes == 1 && rf_expired);
    return 0;
}
