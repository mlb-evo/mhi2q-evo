/* Unified manager bootstrap. Included by bt_rfcomm.c after its private config. */
#include "../common/iap2/iap2_carplay_control.h"
#include "../common/async_log.h"
#include "../common/carplay_usb_target.h"
#include "../common/carplay_name_target.h"
#include "bt_iap2_wireless_identity.h"
#include "bt_remote_name.h"
#include "bt_wireless_images.h"
#include "bt_bootstrap_client.h"
#include "../common/carplay_bootstrap_paths.h"
#include "../common/carplay_video/receiver_ipc.h"
static int bw_splash_fd = -1;
static unsigned bw_splash_attempted;
static int bw_splash_errno;
static void bt_wireless_runtime_splash_close(void) {
    if (bw_splash_fd >= 0) {
        cv_client_close(bw_splash_fd);
        bw_splash_fd = -1;
    }
}
#include <sys/stat.h>
#include "bt_ap_address.h"
static struct iap2_carplay_state bw_control;
static unsigned bw_info_bt_match; /* 0 unknown, 1 matched, 2 mismatch */
static struct iap2_control_endpoint bw_endpoint;
static char bw_token[33];
static struct cp_wlan_bootstrap_paths bw_paths;
static const char *bw_authorization_wait;
static unsigned bw_iap_identity_saved, bw_phone_saved, bw_usb_id_saved, bw_name_saved;
static unsigned bw_name_wait_reported;
static char bw_public_key[65], bw_ip_string[32];
static unsigned bw_alive, bw_gate_ready, bw_bootstrap_ready, bw_ap_ready;
static struct bt_bootstrap_client bw_bootstrap_client = {.fd = -1};
static unsigned bw_bootstrap_client_initialized, bw_bootstrap_acked;
static uint64_t bw_link_generation;
static unsigned bw_service_ready;
static uint64_t bw_service_generation;
static unsigned bw_manager_gate;
static uint64_t bw_manager_ready_at;
/* Diagnostics only: bind immutable SDK slots to the Start's original attempt. */
static uint64_t bw_start_generation, bw_start_tx_generation[IAP2_BT_LINK_TX];
static uint64_t bw_start_wait_generation;
static unsigned bw_start_wait_slot;
static const char *bw_error = "none";
static struct bt_wifi_config bw_wifi;
#include "../common/wireless_file.h"
static struct wf_error bw_file_error;
static int bt_wireless_runtime_write_new(const char *path, const unsigned char *data, size_t n,
                                         unsigned mode) {
    return wf_new(path, data, n, mode, !strncmp(path, "/mnt/persist/", 13), &bw_file_error);
}
static void bt_wireless_runtime_file_report(FILE *out) {
    bt_diag_printf(
        out, "wireless_ap_address_source=live_uap0\nwireless_ap_credentials_source=" BT_WIFI_SOURCE
             "\n");
    bt_diag_printf(out,
                   "wireless_identity_source=independent_provider\nwireless_identity_name_source="
                   "config_displayName\n");
    if (bw_file_error.number) {
        bt_diag_printf(out,
                       "wireless_file_path=%s\nwireless_file_operation=%s\nwireless_file_errno=%"
                       "d\nwireless_file_written=%lu\n",
                       bw_file_error.path, bw_file_error.operation, bw_file_error.number,
                       (unsigned long)bw_file_error.written);
    }
}
static int bt_wireless_runtime_read_small(const char *path, unsigned char *out, size_t cap,
                                          size_t *used) {
    struct stat before, after;
    int fd;
    ssize_t n;
    *used = 0;
    if (lstat(path, &before) || !S_ISREG(before.st_mode) || before.st_size < 0 ||
        (uint64_t)before.st_size > cap) {
        return 0;
    }
    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        return 0;
    }
    if (fstat(fd, &after) || before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
        close(fd);
        return 0;
    }
    while (*used < cap) {
        n = read(fd, out + *used, cap - *used);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            close(fd);
            return 0;
        }
        if (!n) {
            break;
        }
        *used += (size_t)n;
    }
    close(fd);
    return *used == (size_t)before.st_size;
}
static void *bt_wireless_runtime_reap(void *arg) {
    pid_t pid = (pid_t)(intptr_t)arg;
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return NULL;
}
#include "bt_identity_provider.h"
/* Transport/bootstrap resources have no dependency on a live receiver.
 * Keep these paths/token/endpoints stable for the later SI owner transfer. */
static int bt_wireless_runtime_prepare_bootstrap(const char *token) {
    unsigned tries;
    struct timespec delay = {0, 100000000};
    if (!token || strlen(token) != 32) {
        return 0;
    }
    if (!bt_wireless_runtime_prepare_identity()) {
        bw_error = "live_identity_provider";
        return 0;
    }
    /* Boot may bring up uap0 after btstack. Worker only; no SDK mutex held. */
    for (tries = 0; tries < 750; tries++) {
        if (bt_ap_current_address(bw_ip_string, sizeof(bw_ip_string))) {
            break;
        }
        nanosleep(&delay, NULL);
    }
    if (tries == 750) {
        bw_error = "live_ap_ipv4_unavailable";
        return 0;
    }
    memset(&bw_wifi, 0, sizeof(bw_wifi));
    if (!bt_wifi_config_read(&bw_wifi)) {
        bw_error = "live_wifi_provider";
        return 0;
    }
    if (!cp_wlan_bootstrap_paths_init(&bw_paths, getpid(), rf_generation)) {
        bw_error = "bootstrap_paths";
        return 0;
    }
    memcpy(bw_token, token, 33);
    if (!bt_wireless_runtime_write_new(bw_paths.audio, bw_audio_image, sizeof(bw_audio_image),
                                       0700)) {
        bw_error = "audio_helper_upload";
        return 0;
    }
    {
        struct iap2_control_endpoint wifi = {0};
        unsigned char encoded[IAP2_CONTROL_MAX_FRAME];
        size_t size;
        wifi.ssid.data = bw_wifi.ssid;
        wifi.ssid.size = bw_wifi.ssid_size;
        wifi.passphrase.data = bw_wifi.password;
        wifi.passphrase.size = bw_wifi.password_size;
        wifi.channel = bw_wifi.channel;
        size = iap2_control_encode(IAP2_CONTROL_WIFI_RESPONSE, &wifi, encoded, sizeof(encoded));
        int saved = size && bt_wireless_runtime_write_new(bw_paths.wifi, encoded, size, 0400);
        memset(encoded, 0, sizeof(encoded));
        if (!saved) {
            bw_error = "network_wifi_config";
            return 0;
        }
    }
    if (!bt_wireless_runtime_write_new(bw_paths.auth, bw_auth_image, sizeof(bw_auth_image), 0700)) {
        bw_error = "iap_helper_upload";
        return 0;
    }
    /* Copy the complete reviewed project configuration, without rewriting fields. */
    if (!bt_wireless_runtime_write_new(bw_paths.handoff, bw_handoff_image, sizeof(bw_handoff_image),
                                       0700) ||
        !bt_wireless_runtime_write_new(bw_paths.framework, bw_handoff_config_image,
                                       sizeof(bw_handoff_config_image), 0400)) {
        bw_error = "handoff_dependency_upload";
        return 0;
    }
    if (!bt_wireless_runtime_write_new(bw_paths.sap, bw_sap_image, sizeof(bw_sap_image), 0700)) {
        bw_error = "dependency_upload";
        return 0;
    }
#define BW_TEXT(field, array)                                                                      \
    bw_endpoint.field.data = array;                                                                \
    bw_endpoint.field.size = sizeof(array)
    bw_endpoint.ssid.data = bw_wifi.ssid;
    bw_endpoint.ssid.size = bw_wifi.ssid_size;
    bw_endpoint.passphrase.data = bw_wifi.password;
    bw_endpoint.passphrase.size = bw_wifi.password_size;
    BW_TEXT(device_id, bw_device_id);
    BW_TEXT(source_version, bw_source_version);
#undef BW_TEXT
    bw_endpoint.addresses[0].data = (const unsigned char *)bw_ip_string;
    bw_endpoint.addresses[0].size = strlen(bw_ip_string);
    bw_endpoint.address_count = 1;
    bw_endpoint.public_key.data = (const unsigned char *)bw_public_key;
    bw_endpoint.public_key.size = 64;
    bw_endpoint.channel = bw_wifi.channel;
    bw_bootstrap_ready = bw_ap_ready = 1;
    return 1;
}
/* Worker preparation; SI consumes the bootstrap and owns session processes. */
static int bt_wireless_runtime_prepare(const char *token) {
    /* Helper/AP/identity preparation only. SI is the sole session process owner. */
    return bt_wireless_runtime_prepare_bootstrap(token);
}
enum {
    BT_BOOTSTRAP_HEX_PER_BYTE = 2,
    BT_BOOTSTRAP_HEX_BITS = CP_BT_OCTET_BITS / BT_BOOTSTRAP_HEX_PER_BYTE,
    BT_BOOTSTRAP_FIRST_LETTER_VALUE = 10
};
typedef char bt_public_key_hex_fits
    [sizeof(bw_public_key) == CP_BT_PUBLIC_KEY_BYTES * BT_BOOTSTRAP_HEX_PER_BYTE + 1 ? 1 : -1];
/* Worker-only publisher. SI owns the receiver and its session lifetime. */
static void bt_wireless_runtime_bootstrap_update(unsigned ready, const unsigned char *serial,
                                                 size_t serial_size, const char *phone,
                                                 uint64_t generation) {
    struct cp_bt_bootstrap b;
    unsigned char record[WCN_RECORD_MAX_BYTES];
    char path[sizeof(bw_paths.gate) + sizeof(WCN_TARGET_SUFFIX)];
    char current_phone[WCC_ID_HEX_BYTES + 1], saved_phone[WCC_ID_HEX_BYTES + 1];
    char device[WCC_ID_HEX_BYTES + 1];
    size_t size;
    unsigned i;
    memset(&b, 0, sizeof(b));
    if (!bw_bootstrap_client_initialized) {
        if (!bt_bootstrap_client_init(&bw_bootstrap_client, CP_BT_SOCKET_PATH, geteuid())) {
            return;
        }
        bw_bootstrap_client_initialized = 1;
    }
    if (!ready || !serial_size || serial_size > sizeof(b.serial) ||
        !wcc_normalize_id((const unsigned char *)phone, strlen(phone), current_phone) ||
        !wcc_normalize_id(bw_device_id, sizeof(bw_device_id), device) ||
        inet_pton(AF_INET, bw_ip_string, b.ip) != 1) {
        goto unavailable;
    }
    snprintf(path, sizeof(path), "%s%s", bw_paths.gate, WCC_TARGET_SUFFIX);
    if (!bt_wireless_runtime_read_small(path, record, sizeof(record), &size) ||
        size != WCC_TARGET_BYTES || memcmp(record, bw_token, WCC_TOKEN_BYTES) ||
        record[WCC_TOKEN_BYTES] != '\n' || record[WCC_TARGET_BYTES - 1] != '\n' ||
        !wcc_normalize_id(record + WCC_TOKEN_BYTES + 1, WCC_ID_HEX_BYTES, saved_phone) ||
        strcmp(saved_phone, current_phone)) {
        goto unavailable;
    }
    snprintf(path, sizeof(path), "%s%s", bw_paths.gate, WCN_TARGET_SUFFIX);
    if (!bt_wireless_runtime_read_small(path, record, sizeof(record), &size) ||
        !wcn_decode(bw_token, record, size, b.name, sizeof(b.name), &b.name_size)) {
        goto unavailable;
    }
    memcpy(b.token, bw_token, sizeof(b.token));
    memcpy(b.address, rf_local_address, sizeof(b.address));
    for (i = 0; i < CP_BT_MAC_BYTES; ++i) {
        unsigned hi = (unsigned char)device[i * BT_BOOTSTRAP_HEX_PER_BYTE],
                 lo = (unsigned char)device[i * BT_BOOTSTRAP_HEX_PER_BYTE + 1];
        hi = hi <= '9' ? hi - '0' : hi - 'A' + BT_BOOTSTRAP_FIRST_LETTER_VALUE;
        lo = lo <= '9' ? lo - '0' : lo - 'A' + BT_BOOTSTRAP_FIRST_LETTER_VALUE;
        b.device[i] = (unsigned char)((hi << BT_BOOTSTRAP_HEX_BITS) | lo);
    }
    b.serial_size = serial_size;
    memcpy(b.serial, serial, serial_size);
    unsigned acked =
        bt_bootstrap_client_step(&bw_bootstrap_client, generation, &b, bt_rfcomm_now_ms());
    if (acked && !bw_bootstrap_acked) {
        cp_log_printf("[bt-bootstrap] ownership=si-unified-manager-v1\n");
    }
    if (acked && !bw_bootstrap_acked) {
        cp_log_printf("[bt-bootstrap] accepted si_pid=%ld generation=%llu\n",
                      (long)bw_bootstrap_client.channel.peer.peer.pid,
                      (unsigned long long)generation);
    }
    bw_bootstrap_acked = acked;
    memset(&b, 0, sizeof(b));
    return;
unavailable:
    bt_bootstrap_client_step(&bw_bootstrap_client, 0, NULL, bt_rfcomm_now_ms());
    bw_bootstrap_acked = 0;
}
/* Worker only, outside SDK mutex: publish authorization after both proven
 * exchanges. Receiver refuses pairing/discovery until this exact token exists. */
static int bt_wireless_runtime_peer_read(void *unused, uint32_t address, void *data, size_t size) {
    ssize_t n;
    (void)unused;
    if (rf_memory_fd < 0 || address > UINT32_MAX - size) {
        return 0;
    }
    do {
        n = pread(rf_memory_fd, data, size, (off_t)address);
    } while (n < 0 && errno == EINTR);
    return n == (ssize_t)size;
}
/* Storage is never reused, even after timeout/disconnect: SDK can complete late. */
static struct brn_request bw_name_initial, *bw_name_current = &bw_name_initial;
#define bw_name_request (*bw_name_current)
static pthread_mutex_t bw_name_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t bw_name_deadline_ms;
static unsigned bw_name_result_reported;
#ifndef BW_REMOTE_NAME_REQUEST
#define BW_REMOTE_NAME_REQUEST ((unsigned char (*)(void *))(uintptr_t)BRN_REQUEST_ADDRESS)
#endif
static void bt_wireless_runtime_name_complete(const unsigned char *event) {
    if (pthread_mutex_lock(&bw_name_lock)) {
        return;
    }
    brn_complete(&bw_name_request, (uint32_t)(uintptr_t)bw_name_request.command, event,
                 bt_wireless_runtime_peer_read, NULL);
    pthread_mutex_unlock(&bw_name_lock);
}
/* Called under SDK mutex. Only this worker submits; callback copies its borrowed
 * result under a separate lock. Do not hold that lock across synchronous SDK callbacks. */
static int bt_wireless_runtime_peer_name(const char *phone, unsigned char *name, size_t *size) {
    unsigned submit = 0;
    enum brn_state state;
    if (pthread_mutex_lock(&bw_name_lock)) {
        return 0;
    }
    if (bw_name_request.state == BRN_IDLE) {
        submit = brn_prepare(&bw_name_request, phone,
                             (uint32_t)(uintptr_t)bt_wireless_runtime_name_complete);
        if (submit) {
            bw_name_deadline_ms = bt_rfcomm_now_ms() + BRN_REQUEST_TIMEOUT_MS;
        }
    }
    pthread_mutex_unlock(&bw_name_lock);
    if (submit) {
        unsigned result = BW_REMOTE_NAME_REQUEST(bw_name_request.command);
        cp_log_printf("wireless_phone_name stage=request_submitted source=bt_remote_name rc=%u\n",
                      result);
        if (pthread_mutex_lock(&bw_name_lock)) {
            return 0;
        }
        if (result != BRN_SUBMIT_PENDING && bw_name_request.state == BRN_PENDING) {
            bw_name_request.state = BRN_FAILED;
        }
        pthread_mutex_unlock(&bw_name_lock);
    }
    if (pthread_mutex_lock(&bw_name_lock)) {
        return 0;
    }
    if (bw_name_request.state == BRN_PENDING && bt_rfcomm_now_ms() >= bw_name_deadline_ms) {
        bw_name_request.state = BRN_RETIRED;
    }
    state = bw_name_request.state;
    if (state == BRN_READY && !strcmp(phone, bw_name_request.phone)) {
        memcpy(name, bw_name_request.name, bw_name_request.size);
        *size = bw_name_request.size;
    } else if (state == BRN_READY) {
        bw_name_request.state = state = BRN_RETIRED;
    }
    pthread_mutex_unlock(&bw_name_lock);
    if ((state == BRN_FAILED || state == BRN_RETIRED) && !bw_name_result_reported) {
        bw_name_result_reported = 1;
        cp_log_printf("wireless_phone_name stage=request_failed state=%u\n", (unsigned)state);
    }
    return state == BRN_READY;
}
static void bt_wireless_runtime_poll(FILE *out) {
    /* Revoke before any failed mutex acquisition or socket work. Only a full
     * fresh SDK snapshot below may reopen the START gate. */
    __sync_lock_test_and_set(&bw_manager_gate, 0);
    unsigned auth = 0, alive = 0, identity_n = 0;
    char phone[WCC_ID_HEX_BYTES + 1];
    unsigned char identity[1024];
    unsigned char usb_id[WCU_ID_MAX_BYTES];
    size_t usb_id_n = 0, name_n = 0;
    unsigned name_seen = 0, transport_seen;
    uint64_t bootstrap_generation;
    unsigned char name[WCN_NAME_MAX_BYTES];
    unsigned paired_link = 0;
    if (!rf_mutex || pthread_mutex_trylock(rf_mutex)) {
        return;
    }
    auth = rf_link.core.identify_accepted && rf_link.core.auth_success &&
           !rf_link.core.auth_failure && !iap2_bt_link_auth_stop_code(&rf_link);
    auth = auth && !rf_closed && !__sync_fetch_and_add(&rf_abort, 0);
    bootstrap_generation = bw_link_generation;
    paired_link = rf_connected && !rf_closed;
    if (auth && rf_link.core.identity_size <= sizeof(identity)) {
        identity_n = rf_link.core.identity_size;
        memcpy(identity, rf_link.core.identity, identity_n);
    }
    transport_seen = bw_control.transport;
    memcpy(phone, bw_control.phone_id, sizeof(phone));
    if (bw_control.usb_transport_id_size <= sizeof(usb_id)) {
        usb_id_n = bw_control.usb_transport_id_size;
        memcpy(usb_id, bw_control.usb_transport_id, usb_id_n);
    }
    if ((!auth || rf_closed || __sync_fetch_and_add(&rf_abort, 0)) &&
        !pthread_mutex_lock(&bw_name_lock)) {
        if (bw_name_request.state != BRN_IDLE) {
            bw_name_request.state = BRN_RETIRED;
        }
        pthread_mutex_unlock(&bw_name_lock);
    }
    if (auth && phone[0] && !bw_name_saved) {
        name_seen = bt_wireless_runtime_peer_name(phone, name, &name_n);
    }
    pthread_mutex_unlock(rf_mutex);
    /* Only the worker performs bounded IPC, never the SDK callback/mutex owner.
     * The connected iAP2 BT link starts splash before MFi/Java/media readiness. */
    if (paired_link && !bw_splash_attempted) {
        bw_splash_attempted = 1;
        bw_splash_fd = cv_client_splash();
        bw_splash_errno = bw_splash_fd < 0 ? errno : 0;
        bt_diag_printf(out, "wireless_splash=%s errno=%d\n",
                       bw_splash_fd >= 0 ? "started" : "failed", bw_splash_errno);
        bt_diag_flush(out);
    } else if (!paired_link) {
        bt_wireless_runtime_splash_close();
    }
    (void)out;
    char current_ip[sizeof(bw_ip_string)];
    unsigned publish_ready = bw_bootstrap_ready &&
                             bt_ap_current_address(current_ip, sizeof(current_ip)) &&
                             !strcmp(current_ip, bw_ip_string);
    if (auth && publish_ready && !bw_iap_identity_saved) {
        if (!identity_n ||
            !bt_wireless_runtime_write_new(bw_paths.identity, identity, identity_n, 0600)) {
            bw_error = "iap_identity_write";
            alive = 0;
        } else {
            bw_iap_identity_saved = 1;
        }
    }
    memset(identity, 0, sizeof(identity));
    if (auth && publish_ready && phone[0] && !bw_phone_saved) {
        char path[sizeof(bw_paths.gate) + sizeof(WCC_TARGET_SUFFIX)];
        unsigned char record[WCC_TARGET_BYTES];
        snprintf(path, sizeof(path), "%s%s", bw_paths.gate, WCC_TARGET_SUFFIX);
        memcpy(record, bw_token, WCC_TOKEN_BYTES);
        record[WCC_TOKEN_BYTES] = '\n';
        memcpy(record + WCC_TOKEN_BYTES + 1, phone, WCC_ID_HEX_BYTES);
        record[WCC_TARGET_BYTES - 1] = '\n';
        if (bt_wireless_runtime_write_new(path, record, sizeof(record), 0600)) {
            bw_phone_saved = 1;
            bt_diag_printf(out, "wireless_carplay_control_target=published\n");
            bt_diag_flush(out);
        } else {
            bw_error = "phone_target_write";
        }
    }
    if (auth && publish_ready && usb_id_n && !bw_usb_id_saved) {
        char path[sizeof(bw_paths.gate) + sizeof(WCU_TARGET_SUFFIX)];
        unsigned char record[WCU_RECORD_MAX_BYTES];
        size_t record_n = wcu_encode(bw_token, usb_id, usb_id_n, record, sizeof(record));
        snprintf(path, sizeof(path), "%s%s", bw_paths.gate, WCU_TARGET_SUFFIX);
        if (record_n && bt_wireless_runtime_write_new(path, record, record_n, 0600)) {
            bw_usb_id_saved = 1;
        } else {
            bw_error = "usb_target_write";
        }
        memset(record, 0, sizeof(record));
    }
    if (auth && publish_ready && phone[0] && !bw_name_saved && !name_seen &&
        !bw_name_wait_reported) {
        bw_name_wait_reported = 1;
        cp_log_puts("wireless_phone_name stage=await_reply source=bt_remote_name");
    }
    if (auth && publish_ready && name_seen && !bw_name_saved) {
        char path[sizeof(bw_paths.gate) + sizeof(WCN_TARGET_SUFFIX)];
        unsigned char record[WCN_RECORD_MAX_BYTES];
        size_t record_n = wcn_encode(bw_token, name, name_n, record, sizeof(record));
        snprintf(path, sizeof(path), "%s%s", bw_paths.gate, WCN_TARGET_SUFFIX);
        if (record_n && bt_wireless_runtime_write_new(path, record, record_n, 0600)) {
            bw_name_saved = 1;
            cp_log_printf("wireless_phone_name stage=published source=bt_remote_name bytes=%lu\n",
                          (unsigned long)name_n);
        } else {
            bw_error = "name_target_write";
        }
        memset(record, 0, sizeof(record));
    }
    memset(name, 0, sizeof(name));
    if (auth && publish_ready && bw_iap_identity_saved && bw_usb_id_saved && bw_name_saved &&
        !bw_gate_ready) {
        unsigned char data[33];
        memcpy(data, bw_token, 32);
        data[32] = '\n';
        if (!bt_wireless_runtime_write_new(bw_paths.gate, data, sizeof(data), 0600)) {
            bw_error = "authorize_file";
            alive = 0;
        } else {
            bw_gate_ready = 1;
        }
    }
    const char *wait = NULL;
    if (auth) {
        if (!publish_ready) {
            wait = "ap_snapshot";
        } else if (!bw_iap_identity_saved) {
            wait = "iap_identity";
        } else if (!usb_id_n) {
            wait = transport_seen ? "usb_id_missing" : "transport_notification";
        } else if (!bw_usb_id_saved) {
            wait = "usb_id_write";
        } else if (!phone[0]) {
            wait = "bt_id_missing";
        } else if (!bw_name_saved) {
            wait = name_seen ? "phone_name_write" : "phone_name_reply";
        } else if (!bw_gate_ready) {
            wait = "gate_write";
        } else {
            wait = "ready";
        }
    }
    if (wait && (!bw_authorization_wait || strcmp(wait, bw_authorization_wait))) {
        cp_log_printf("bt_startup stage=authorization_gate mono_ms=%llu wait=%s "
                      "transport_seen=%u bt_id_present=%u usb_id_present=%u error=%s\n",
                      (unsigned long long)bt_rfcomm_now_ms(), wait, transport_seen, phone[0] != 0,
                      usb_id_n != 0, bw_error);
    }
    bw_authorization_wait = wait;
    bt_wireless_runtime_bootstrap_update(auth && publish_ready && bw_gate_ready, usb_id, usb_id_n,
                                         phone, bootstrap_generation);
    memset(usb_id, 0, sizeof(usb_id));
    const struct cp_bt_channel *manager_channel = &bw_bootstrap_client.channel;
    unsigned service_ready = auth && publish_ready && bw_gate_ready && bw_bootstrap_acked &&
                             manager_channel->state == CP_BT_CHANNEL_ACTIVE &&
                             manager_channel->listener_ready;
    uint64_t service_generation = service_ready ? manager_channel->listener.launch : 0;
    char manager_key[sizeof(bw_public_key)] = {0};
    if (service_ready) {
        static const char hex[] = "0123456789abcdef";
        for (unsigned i = 0; i < CP_BT_PUBLIC_KEY_BYTES; ++i) {
            unsigned byte = manager_channel->listener.public_key[i];
            manager_key[i * BT_BOOTSTRAP_HEX_PER_BYTE] = hex[byte >> BT_BOOTSTRAP_HEX_BITS];
            manager_key[i * BT_BOOTSTRAP_HEX_PER_BYTE + 1] =
                hex[byte & ((1u << BT_BOOTSTRAP_HEX_BITS) - 1)];
        }
    }
    alive = service_ready;
    if (!pthread_mutex_trylock(rf_mutex)) {
        bw_endpoint.port = service_ready ? manager_channel->listener.port : 0;
        memcpy(bw_public_key, manager_key, sizeof(bw_public_key));
        if (alive != bw_alive || service_ready != bw_service_ready ||
            (service_ready && service_generation != bw_service_generation)) {
            cp_log_printf("bt_startup stage=service_gate mono_ms=%llu si_generation=%llu "
                          "previous_generation=%llu ready=%u receiver_alive=%u\n",
                          (unsigned long long)bt_rfcomm_now_ms(),
                          (unsigned long long)service_generation,
                          (unsigned long long)bw_service_generation, service_ready, alive);
        }
        if (service_ready && service_generation != bw_service_generation) {
            iap2_carplay_restart(&bw_control);
            bw_service_generation = service_generation;
        }
        bw_service_ready = service_ready;
        bw_ap_ready = publish_ready;
        bw_alive = alive;
        bw_manager_ready_at = service_ready ? bt_rfcomm_now_ms() : 0;
        __sync_lock_test_and_set(&bw_manager_gate, service_ready && bw_manager_ready_at);
        pthread_mutex_unlock(rf_mutex);
    }
}
static unsigned bt_wireless_runtime_build_identity(unsigned char *out, unsigned capacity,
                                                   const unsigned char address[6]) {
    unsigned at, n = bt_iap2_build_identity(out, capacity, bw_live_identity,
                                            (unsigned)bw_live_identity_size, address);
    bw_info_bt_match = 2;
    for (at = 0; at + 6 <= sizeof(bw_info_bt_addresses); at += 6) {
        if (!memcmp(address, bw_info_bt_addresses + at, 6)) {
            bw_info_bt_match = 1;
        }
    }
    if (!n) {
        return 0;
    }
    unsigned char component[IAP2_CONTROL_MAX_FRAME];
    size_t component_size = iap2_identity_wireless_component(bw_wifi.ssid, bw_wifi.ssid_size,
                                                             component, sizeof(component));
    if (!component_size) {
        return 0;
    }
    return bt_iap2_extend_wireless_identity(out, n, capacity, component, (unsigned)component_size);
}
static void bt_wireless_runtime_message(struct iap2_bt_link *p, unsigned id,
                                        const unsigned char *body, unsigned n) {
    if (!p->core.identify_accepted || !p->core.auth_success) {
        return;
    }
    iap2_carplay_receive(&bw_control, id, body, n);
    if (bw_control.error) {
        iap2_bt_link_stop_auth(p, IAP2_BT_ERROR_CONTROL_APPLICATION);
    }
    /* An already submitted SDK packet retains its owner until completion.
     * Close the epoch on revocation instead of continuing queued credentials. */
    if (bw_control.unavailable) {
        iap2_bt_link_stop_auth(p, IAP2_BT_ERROR_WIRELESS_UNAVAILABLE);
        p->core.reply_size = p->core.reply_offset = 0;
    }
}
/* Native discovery still requires exact serial. Wi-Fi credentials require
 * the authenticated BT link and prepared AP/bootstrap, independently of a
 * receiver. START additionally requires live listener and native service. */
static void bt_wireless_runtime_tick(struct iap2_bt_link *p) {
    size_t n;
    if (!p->core.identify_accepted || !p->core.auth_success || !bw_bootstrap_ready ||
        !bw_ap_ready || rf_closed || __sync_fetch_and_add(&rf_abort, 0) || p->core.reply_size ||
        p->core.waiting || iap2_bt_link_auth_stop_code(p) || iap2_bt_link_error_code(p)) {
        return;
    }
    unsigned listener_ready = bw_alive && bw_service_ready && bw_gate_ready;
    uint64_t now = bt_rfcomm_now_ms();
    listener_ready = listener_ready && __sync_fetch_and_add(&bw_manager_gate, 0) &&
                     bw_manager_ready_at && now >= bw_manager_ready_at &&
                     now - bw_manager_ready_at < CP_BT_LEASE_TIMEOUT_MS;
    n = iap2_carplay_next_gated(&bw_control, 1, 1, listener_ready, &bw_endpoint, p->core.reply,
                                sizeof(p->core.reply));
    if (n) {
        p->core.reply_size = (unsigned)n;
        p->core.reply_offset = 0;
        p->core.reply_id =
            iap2_bt_link_read_u16(p->core.reply + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
        if (p->core.reply_id == IAP2_CONTROL_CARPLAY_START) {
            bw_start_generation = bw_service_generation;
            cp_log_printf("bt_startup stage=start_queued mono_ms=%llu si_generation=%llu "
                          "message_id=0x%04x bytes=%lu\n",
                          (unsigned long long)bt_rfcomm_now_ms(),
                          (unsigned long long)bw_start_generation, p->core.reply_id,
                          (unsigned long)n);
        }
    }
}
static void bt_wireless_runtime_report(FILE *out) {
    bt_diag_printf(out, "wireless_splash_attempted=%u\nwireless_splash_errno=%d\n",
                   bw_splash_attempted, bw_splash_errno);
    bt_diag_printf(
        out,
        "wireless_probe=v1\nwireless_receiver_alive=%u\nwireless_authorized=%u\nwireless_"
        "subscriptions=%u\nwireless_wifi_pre=%u\nwireless_wifi_post=%u\nwireless_starts=%"
        "u\nwireless_control_error=%u\nwireless_backend_error=%s\n",
        bw_alive, bw_gate_ready, bw_control.subscriptions, bw_control.pre_wifi,
        bw_control.post_wifi, bw_control.starts, bw_control.error, bw_error);
    bt_diag_printf(out, "wireless_finishing=%u\nwireless_stops=%u\n", bw_control.finishing,
                   bw_control.stops);
    bt_wireless_runtime_file_report(out);
    /* Closing the source channel lets SI stop its child. Helper inputs
     * remain boot-local until exit/reboot. */
}
