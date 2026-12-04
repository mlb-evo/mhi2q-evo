#define _POSIX_C_SOURCE 200809L
#include "../src/common/iap2/iap2_carplay_control.h"
#include "../src/hook_btstack/bt_wifi_config.h"
#include "../src/common/carplay_bootstrap_paths.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static const unsigned char bw_audio_image[] = {1}, bw_sap_image[] = {2}, bw_auth_image[] = {3};
static const unsigned char bw_handoff_image[] = {4}, bw_handoff_config_image[] = {5};
static const unsigned char bw_ssid[] = {'t', 'e', 's', 't'};
static const unsigned char bw_password[] = {'1', '2', '3', '4', '5', '6', '7', '8'};
static const unsigned char bw_device_id[] = {'i', 'd'}, bw_source_version[] = {'v'};
static struct bt_wifi_config bw_wifi;
static unsigned valid_wifi = 1;
int bt_wifi_config_read(struct bt_wifi_config *out) {
    memcpy(out->ssid, bw_ssid, sizeof(bw_ssid));
    memcpy(out->password, bw_password, sizeof(bw_password));
    out->ssid_size = sizeof(bw_ssid);
    out->password_size = sizeof(bw_password);
    out->channel = 1;
    return valid_wifi;
}
static struct iap2_control_endpoint bw_endpoint;
static char bw_token[33];
static struct cp_wlan_bootstrap_paths bw_paths;
static char bw_ip_string[32], bw_public_key[65];
static unsigned bw_bootstrap_ready, bw_ap_ready, writes, fail_write, valid_identity = 1;
static uint64_t rf_generation = 7;
static const char *bw_error;
static int bt_wireless_runtime_prepare_identity(void) {
    return valid_identity;
}
static int bt_ap_current_address(char *out, size_t size) {
    assert(size >= sizeof("127.0.0.1"));
    strcpy(out, "127.0.0.1");
    return 1;
}
static int bt_wireless_runtime_write_new(const char *path, const unsigned char *bytes, size_t size,
                                         unsigned mode) {
    assert(bytes && size && (mode == 0700 || mode == 0400));
    static const char *const prefixes[] = {
        "wcp-audio", "wcp-iap-wifi", "wcp-iap-mfi", "wcp-bt-handoff", "wcp-bt-framework", "wcp-sap",
    };
    char expected[96];
    assert(writes < sizeof(prefixes) / sizeof(prefixes[0]));
    int n = snprintf(expected, sizeof(expected), "/tmp/%s-%ld-%llu%s", prefixes[writes],
                     (long)getpid(), (unsigned long long)rf_generation, writes == 4 ? ".json" : "");
    assert(n > 0 && (size_t)n < sizeof(expected) && !strcmp(path, expected));
    ++writes;
    return writes != fail_write;
}
#include "bt_bootstrap_under_test.h"
int main(void) {
    const char token[] = "0123456789abcdef0123456789abcdef";
    assert(!bt_wireless_runtime_prepare_bootstrap(NULL));
    assert(!bt_wireless_runtime_prepare_bootstrap("short"));
    assert(!writes && !bw_bootstrap_ready);
    valid_identity = 0;
    assert(!bt_wireless_runtime_prepare_bootstrap(token));
    assert(!writes && !bw_bootstrap_ready);
    valid_identity = 1;
    valid_wifi = 0;
    assert(!bt_wireless_runtime_prepare_bootstrap(token));
    assert(!writes && !bw_bootstrap_ready);
    valid_wifi = 1;
    rf_generation = 0;
    assert(!bt_wireless_runtime_prepare_bootstrap(token));
    assert(!writes && !bw_bootstrap_ready && !strcmp(bw_error, "bootstrap_paths"));
    rf_generation = 7;
    for (fail_write = 1; fail_write <= 6; ++fail_write) {
        writes = 0;
        assert(!bt_wireless_runtime_prepare_bootstrap(token));
        assert(writes == fail_write && !bw_bootstrap_ready);
    }
    writes = fail_write = 0;
    assert(bt_wireless_runtime_prepare(token));
    assert(writes == 6 && bw_bootstrap_ready && bw_ap_ready && !strcmp(bw_token, token));
    assert(bw_endpoint.ssid.data == bw_wifi.ssid &&
           bw_endpoint.passphrase.data == bw_wifi.password);
    assert(bw_endpoint.address_count == 1 &&
           !strcmp((const char *)bw_endpoint.addresses[0].data, "127.0.0.1"));
    assert(!bw_endpoint.port && !bw_public_key[0]); /* No receiver readiness manufactured. */
    return 0;
}
