#define _POSIX_C_SOURCE 200809L
#include "wlan_bootstrap.h"
#include "wlan/lifetime.h"
#include "profile/info.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
int cm_wlan_bootstrap_owner(const struct cp_session_bootstrap *b, struct cp_process_identity *out) {
    struct cp_process_identity process;
    if (!out || !cp_session_bootstrap_valid(b)) {
        errno = EINVAL;
        return 0;
    }
    if (!cp_process_identity_read((pid_t)b->owner_pid, &process)) {
        return 0;
    }
    if (b->owner_uid != (uint32_t)geteuid() || process.peer.pid != (pid_t)b->owner_pid ||
        process.peer.uid != (uid_t)b->owner_uid || process.peer.gid != (gid_t)b->owner_gid ||
        process.birth != b->owner_birth) {
        errno = EACCES;
        return 0;
    }
    *out = process;
    return 1;
}
static int mac(char *out, size_t size, const unsigned char *bytes) {
    int n = snprintf(out, size, "%02X:%02X:%02X:%02X:%02X:%02X", bytes[0], bytes[1], bytes[2],
                     bytes[3], bytes[4], bytes[5]);
    return n == CM_WIRELESS_MAC_TEXT_BYTES && (size_t)n < size;
}
int cm_wlan_config_init(struct cm_wlan_config *a, const struct cp_session_bootstrap *b,
                        uint64_t generation) {
    if (!a || !generation || !cp_session_bootstrap_valid(b)) {
        return 0;
    }
    memset(a, 0, sizeof(*a));
    if (!cp_wlan_bootstrap_paths_init(&a->paths, (pid_t)b->owner_pid, generation) ||
        !mac(a->device, sizeof(a->device), b->bootstrap.device) ||
        !mac(a->bluetooth, sizeof(a->bluetooth), b->bootstrap.address)) {
        return 0;
    }
    memcpy(a->token, b->bootstrap.token, CP_BT_TOKEN_BYTES);
    struct wlan_receiver_config *config = &a->receiver;
    memcpy(&config->bind_address.s_addr, b->bootstrap.ip, sizeof(config->bind_address.s_addr));
    config->identity_path = "/mnt/persist/wcp-receiver.identity";
    config->peer_path = "/mnt/persist/wcp-receiver.peer";
    config->device_id = a->device;
    config->bluetooth_id = a->bluetooth;
    config->token = a->token;
    config->gate_path = a->paths.gate;
    config->sap_helper = a->paths.sap;
    config->audio_helper = a->paths.audio;
    config->wifi_config = a->paths.wifi;
    config->iap_identity_path = a->paths.identity;
    config->iap_helper = a->paths.auth;
    /* The single supported profile: BT handoff, main+cluster video and an
     * unbounded service lifetime. */
    config->handoff_helper = a->paths.handoff;
    config->handoff_config = a->paths.framework;
    config->main_video = config->cluster_video = 1;
    config->duration_seconds = WR_SERVICE_SECONDS;
    return 1;
}
