/* Actual unified worker/tick; SDK snapshot and channel publisher are mocks.
 * There are deliberately no receiver spawn/readiness/service-marker readers. */
#include "../src/common/carplay_bootstrap_paths.h"
#include "../src/common/iap2/iap2_carplay_control.h"
#include "../src/common/carplay_usb_target.h"
#include "../src/common/carplay_name_target.h"
#include "../src/common/async_log.h"
#include "../src/hook_btstack/bt_remote_name.h"
#include "../src/hook_btstack/bt_bootstrap_client.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "../src/hook_btstack/bt_diagnostics.h"
#include <errno.h>
static unsigned rf_connected, bw_splash_attempted;
static int bw_splash_fd = -1, bw_splash_errno;
static int cv_client_splash(void) {
    return -1;
}
static void bt_wireless_runtime_splash_close(void) {
    bw_splash_fd = -1;
}
struct iap2_bt_link {
    struct {
        unsigned identify_accepted, auth_success, auth_failure, reply_size, waiting, reply_offset,
            reply_id, identity_size;
        unsigned char reply[1024], identity[1024];
    } core;
};
static pthread_mutex_t sdk_mutex = PTHREAD_MUTEX_INITIALIZER, *rf_mutex = &sdk_mutex;
static pthread_mutex_t bw_name_lock = PTHREAD_MUTEX_INITIALIZER;
static struct brn_request bw_name_request;
static struct iap2_bt_link rf_link;
static struct iap2_carplay_state bw_control;
static struct iap2_control_endpoint bw_endpoint;
static struct bt_bootstrap_client bw_bootstrap_client;
static unsigned bw_bootstrap_acked, rf_closed, rf_abort, bw_alive, bw_service_ready, bw_ap_ready;
static unsigned bw_bootstrap_ready = 1, bw_gate_ready = 1, bw_iap_identity_saved = 1,
                bw_phone_saved = 1, bw_usb_id_saved = 1, bw_name_saved = 1, bw_name_wait_reported;
static unsigned bw_manager_gate;
static uint64_t bw_manager_ready_at;
static uint64_t test_now = 12345;
static uint64_t bw_link_generation = 7, bw_service_generation, bw_start_generation;
static struct cp_wlan_bootstrap_paths bw_paths = {.gate = "/tmp/test-auth",
                                                  .identity = "/tmp/test-identity"};
static char bw_token[] = "0123456789abcdef0123456789abcdef";
static char bw_public_key[65], bw_ip_string[] = "192.0.2.1";
static const char *bw_error = "none";
static const char *bw_authorization_wait;
static unsigned test_ack, test_ready, test_ap = 1;
enum {
    BT_BOOTSTRAP_HEX_PER_BYTE = 2,
    BT_BOOTSTRAP_HEX_BITS = CP_BT_OCTET_BITS / BT_BOOTSTRAP_HEX_PER_BYTE
};
static uint64_t bt_rfcomm_now_ms(void) {
    return test_now;
}
static unsigned iap2_bt_link_auth_stop_code(struct iap2_bt_link *p) {
    (void)p;
    return 0;
}
static unsigned iap2_bt_link_error_code(struct iap2_bt_link *p) {
    (void)p;
    return 0;
}
static unsigned iap2_bt_link_read_u16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}
static int bt_ap_current_address(char *out, size_t size) {
    assert(size >= sizeof(bw_ip_string));
    memcpy(out, bw_ip_string, sizeof(bw_ip_string));
    return test_ap;
}
static int bt_wireless_runtime_peer_name(const char *p, unsigned char *n, size_t *s) {
    (void)p;
    (void)n;
    (void)s;
    return 0;
}
static int bt_wireless_runtime_write_new(const char *p, const unsigned char *b, size_t n,
                                         unsigned mode) {
    (void)p;
    (void)b;
    (void)n;
    (void)mode;
    assert(0);
    return 0;
}
static void bt_wireless_runtime_bootstrap_update(unsigned ready, const unsigned char *serial,
                                                 size_t size, const char *phone,
                                                 uint64_t generation) {
    (void)serial;
    (void)size;
    (void)phone;
    assert(generation == 7);
    assert(!pthread_mutex_trylock(rf_mutex));
    pthread_mutex_unlock(rf_mutex);
    bw_bootstrap_acked = ready && test_ack;
    bw_bootstrap_client.channel.state =
        bw_bootstrap_acked ? CP_BT_CHANNEL_ACTIVE : CP_BT_CHANNEL_FAILED;
    bw_bootstrap_client.channel.listener_ready = ready && test_ready;
}
#include "bt_unified_worker_under_test.h"
int main(void) {
    struct iap2_bt_link p = {0};
    p.core.identify_accepted = p.core.auth_success = 1;
    rf_link.core.identify_accepted = rf_link.core.auth_success = 1;
    const unsigned char text[] = "synthetic";
    struct iap2_control_text field = {text, sizeof(text) - 1};
    bw_endpoint.ssid = bw_endpoint.passphrase = bw_endpoint.device_id = bw_endpoint.source_version =
        field;
    bw_endpoint.public_key =
        (struct iap2_control_text){(const unsigned char *)bw_public_key, sizeof(bw_public_key) - 1};
    bw_endpoint.addresses[0] =
        (struct iap2_control_text){(const unsigned char *)bw_ip_string, sizeof(bw_ip_string) - 1};
    bw_endpoint.address_count = 1;
    bw_endpoint.channel = 1;
    const unsigned char availability[] = {0,   26,  0,   1,   0,   5,   0,   0,   1,
                                          0,   17,  0,   1,   'A', 'A', 'B', 'B', 'C',
                                          'C', 'D', 'D', 'E', 'E', 'F', 'F', 0};
    iap2_carplay_receive(&bw_control, 0x5702, NULL, 0);
    iap2_carplay_receive(&bw_control, 0x4300, availability, sizeof(availability));
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(!bw_alive && !bw_service_ready && p.core.reply_size && p.core.reply[4] == 0x57);
    p.core.reply_size = 0;
    test_ack = 1;
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(!bw_alive && !p.core.reply_size && !bw_control.starts);
    struct cp_bt_listener *l = &bw_bootstrap_client.channel.listener;
    l->pid = 4242;
    l->launch = 11;
    l->port = 7000;
    l->public_key[0] = 1;
    test_ready = 1;
    bt_wireless_runtime_poll(NULL);
    assert(bw_alive && bw_service_ready && bw_service_generation == 11 &&
           bw_endpoint.port == 7000 && !strncmp(bw_public_key, "01", 2));
    bt_wireless_runtime_tick(&p);
    assert(p.core.reply_size && p.core.reply[4] == 0x43 && p.core.reply[5] == 1 &&
           bw_control.starts == 1);
    p.core.reply_size = 0;
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(!p.core.reply_size && bw_control.starts == 1);
    test_ready = 0;
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(!bw_alive && !bw_service_ready && !bw_endpoint.port && !bw_public_key[0] &&
           !p.core.reply_size);
    test_ready = 1;
    l->launch = 12;
    l->port = 7001;
    l->public_key[0] = 2;
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(bw_service_generation == 12 && bw_endpoint.port == 7001 &&
           !strncmp(bw_public_key, "02", 2));
    assert(p.core.reply_size && p.core.reply[4] == 0x43 && p.core.reply[5] == 1);
    p.core.reply_size = 0;
    iap2_carplay_restart(&bw_control);
    test_now += CP_BT_LEASE_TIMEOUT_MS;
    bt_wireless_runtime_tick(&p);
    assert(!p.core.reply_size); /* Stale worker snapshot cannot START. */
    test_now = 12345;
    assert(!pthread_mutex_lock(rf_mutex));
    bt_wireless_runtime_poll(NULL); /* Revokes gate even when SDK lock is busy. */
    assert(!bw_manager_gate);
    pthread_mutex_unlock(rf_mutex);
    bt_wireless_runtime_tick(&p);
    assert(!p.core.reply_size);
    test_ap = 0;
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(!bw_ap_ready && !bw_alive && !bw_endpoint.port && !p.core.reply_size);
    test_ap = 1;
    rf_closed = 1;
    bt_wireless_runtime_poll(NULL);
    bt_wireless_runtime_tick(&p);
    assert(!bw_bootstrap_acked && !bw_service_ready && !p.core.reply_size);
    return 0;
}
