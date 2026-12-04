#include "carplay_bootstrap_paths.h"
#include <stdio.h>

int cp_wlan_bootstrap_paths_init(struct cp_wlan_bootstrap_paths *paths, pid_t owner,
                                 uint64_t generation) {
    if (!paths || owner <= 1 || !generation) {
        return 0;
    }
    char suffix[48];
    int n =
        snprintf(suffix, sizeof(suffix), "%ld-%llu", (long)owner, (unsigned long long)generation);
    if (n <= 0 || (size_t)n >= sizeof(suffix)) {
        return 0;
    }
    const struct {
        char *out;
        const char *format;
    } entries[] = {
        {paths->gate, "/tmp/wcp-auth-%s"},
        {paths->sap, "/tmp/wcp-sap-%s"},
        {paths->audio, "/tmp/wcp-audio-%s"},
        {paths->identity, "/tmp/wcp-iap-identity-%s"},
        {paths->auth, "/tmp/wcp-iap-mfi-%s"},
        {paths->wifi, "/tmp/wcp-iap-wifi-%s"},
        {paths->handoff, "/tmp/wcp-bt-handoff-%s"},
        {paths->framework, BT_HANDOFF_FRAMEWORK_RUNTIME_FORMAT},
    };
    for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i) {
        n = snprintf(entries[i].out, CP_WLAN_BOOTSTRAP_PATH_BYTES, entries[i].format, suffix);
        if (n <= 0 || n >= CP_WLAN_BOOTSTRAP_PATH_BYTES) {
            return 0;
        }
    }
    return 1;
}
