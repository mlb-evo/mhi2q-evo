#ifndef CM_WLAN_BOOTSTRAP_H
#define CM_WLAN_BOOTSTRAP_H
#include "../common/carplay_bootstrap_paths.h"
#include "../common/carplay_session_channel.h"
#include "../common/local_process.h"
#include "profile/info.h"
#include "wlan/receiver.h"
/* Stable configuration storage for the borrowed receiver core. Paths are derived
 * only from the SI-attested, kernel-revalidated BT owner; no wire paths. */
enum { CM_WIRELESS_MAC_TEXT_BYTES = WI_MAC_TEXT_BYTES };
struct cm_wlan_config {
    struct wlan_receiver_config receiver;
    struct cp_wlan_bootstrap_paths paths;
    char device[CM_WIRELESS_MAC_TEXT_BYTES + 1], token[CP_BT_TOKEN_BYTES + 1];
    char bluetooth[CM_WIRELESS_MAC_TEXT_BYTES + 1];
};
int cm_wlan_bootstrap_owner(const struct cp_session_bootstrap *, struct cp_process_identity *);
int cm_wlan_config_init(struct cm_wlan_config *, const struct cp_session_bootstrap *,
                        uint64_t generation);
#endif
