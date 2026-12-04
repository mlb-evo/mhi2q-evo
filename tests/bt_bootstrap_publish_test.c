/* Actual publisher; SDK snapshot/file reader and channel are explicit mocks. */
#include "../src/common/carplay_bootstrap_paths.h"
#include "../src/hook_btstack/bt_bootstrap_client.h"
#include "../src/common/carplay_name_target.h"
#include "../src/common/async_log.h"
#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../src/hook_btstack/bt_diagnostics.h"
static struct bt_bootstrap_client bw_bootstrap_client;
static unsigned bw_bootstrap_client_initialized, bw_bootstrap_acked;
static struct cp_wlan_bootstrap_paths bw_paths = {.gate = "/tmp/test-gate"};
static char bw_token[] = "0123456789abcdef0123456789abcdef";
extern char bw_public_key[65]; /* Compile-time production buffer contract only. */
static char bw_ip_string[32] = "192.0.2.1";
static const unsigned char bw_device_id[] = {'0', '2', ':', 'A', 'B', ':', 'c', 'd', ':',
                                             '0', '4', ':', '0', '5', ':', '0', '6'};
static unsigned char rf_local_address[6] = {2, 7, 8, 9, 10, 11};
static unsigned char phone_record[WCC_TARGET_BYTES], name_record[WCN_RECORD_MAX_BYTES];
static size_t name_size;
static unsigned offers, withdrawals;
static struct cp_bt_bootstrap actual;
static uint64_t bt_rfcomm_now_ms(void) {
    return 12345;
}
int bt_bootstrap_client_init(struct bt_bootstrap_client *c, const char *path, uid_t uid) {
    (void)c;
    assert(!strcmp(path, CP_BT_SOCKET_PATH) && uid == geteuid());
    return 1;
}
int bt_bootstrap_client_step(struct bt_bootstrap_client *c, uint64_t generation,
                             const struct cp_bt_bootstrap *b, uint64_t now) {
    (void)c;
    assert(now == 12345);
    if (!b) {
        assert(!generation);
        ++withdrawals;
        return 0;
    }
    assert(generation == 7 && cp_bt_bootstrap_valid(b));
    actual = *b;
    ++offers;
    return 1;
}
static int bt_wireless_runtime_read_small(const char *path, unsigned char *out, size_t cap,
                                          size_t *used) {
    const unsigned char *bytes;
    if (strstr(path, WCC_TARGET_SUFFIX)) {
        bytes = phone_record;
        *used = sizeof(phone_record);
    } else {
        assert(strstr(path, WCN_TARGET_SUFFIX));
        bytes = name_record;
        *used = name_size;
    }
    assert(*used <= cap);
    memcpy(out, bytes, *used);
    return 1;
}
#include "bt_bootstrap_publish_under_test.h"
int main(void) {
    /* Literal independently framed phone association, not a production encoder. */
    memcpy(phone_record, "0123456789abcdef0123456789abcdef\n010203040506\n", sizeof(phone_record));
    name_size =
        wcn_encode(bw_token, (const unsigned char *)"Phone", 5, name_record, sizeof(name_record));
    const unsigned char serial[] = {'U', 'S', 'B', 'S', 'N'};
    bt_wireless_runtime_bootstrap_update(1, serial, sizeof(serial), "01:02:03:04:05:06", 7);
    const unsigned char expected_device[] = {2, 0xab, 0xcd, 4, 5, 6},
                        expected_ip[] = {192, 0, 2, 1};
    assert(offers == 1 && !withdrawals && actual.serial_size == 5 &&
           !memcmp(actual.serial, "USBSN", 5));
    assert(!memcmp(actual.device, expected_device, 6) &&
           !memcmp(actual.address, rf_local_address, 6) && !memcmp(actual.ip, expected_ip, 4));
    assert(actual.name_size == 5 && !memcmp(actual.name, "Phone", 5));
    bt_wireless_runtime_bootstrap_update(0, serial, sizeof(serial), "010203040506", 7);
    assert(withdrawals == 1 && !bw_bootstrap_acked);
    bt_wireless_runtime_bootstrap_update(1, serial, sizeof(serial), "010203040507", 7);
    assert(withdrawals == 2 && offers == 1);
    phone_record[0] = 'f';
    bt_wireless_runtime_bootstrap_update(1, serial, sizeof(serial), "010203040506", 7);
    assert(withdrawals == 3);
    phone_record[0] = '0';
    name_record[0] = 'f';
    bt_wireless_runtime_bootstrap_update(1, serial, sizeof(serial), "010203040506", 7);
    assert(withdrawals == 4);
    name_record[0] = '0';
    bt_wireless_runtime_bootstrap_update(1, serial, CP_BT_SERIAL_MAX_BYTES + 1, "010203040506", 7);
    assert(withdrawals == 5);
    name_size =
        wcn_encode(bw_token, (const unsigned char *)"", 0, name_record, sizeof(name_record));
    bt_wireless_runtime_bootstrap_update(1, serial, sizeof(serial), "010203040506", 7);
    assert(offers == 2 && actual.name_size == 0);
    strcpy(bw_ip_string, "invalid");
    bt_wireless_runtime_bootstrap_update(1, serial, sizeof(serial), "010203040506", 7);
    assert(withdrawals == 6 && offers == 2);
    return 0;
}
