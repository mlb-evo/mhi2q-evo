#ifndef CP_CARPLAY_BOOTSTRAP_PATHS_H
#define CP_CARPLAY_BOOTSTRAP_PATHS_H
#include <stdint.h>
#include <sys/types.h>

enum { CP_WLAN_BOOTSTRAP_PATH_BYTES = 96 };
#define BT_HANDOFF_FRAMEWORK_JSON_SUFFIX ".json"
#define BT_HANDOFF_FRAMEWORK_RUNTIME_FORMAT                                                        \
    "/tmp/wcp-bt-framework-%s" BT_HANDOFF_FRAMEWORK_JSON_SUFFIX

struct cp_wlan_bootstrap_paths {
    char gate[CP_WLAN_BOOTSTRAP_PATH_BYTES];
    char sap[CP_WLAN_BOOTSTRAP_PATH_BYTES], audio[CP_WLAN_BOOTSTRAP_PATH_BYTES];
    char identity[CP_WLAN_BOOTSTRAP_PATH_BYTES], auth[CP_WLAN_BOOTSTRAP_PATH_BYTES];
    char wifi[CP_WLAN_BOOTSTRAP_PATH_BYTES], handoff[CP_WLAN_BOOTSTRAP_PATH_BYTES];
    char framework[CP_WLAN_BOOTSTRAP_PATH_BYTES];
};

/* Both processes derive names from the BT owner and connection generation. */
int cp_wlan_bootstrap_paths_init(struct cp_wlan_bootstrap_paths *, pid_t owner,
                                 uint64_t generation);
#endif
