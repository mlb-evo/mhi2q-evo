#ifndef BLUETOOTH_HANDOFF_FRAMEWORK_CONFIG_H
#define BLUETOOTH_HANDOFF_FRAMEWORK_CONFIG_H

#include "../common/carplay_bootstrap_paths.h"
#include <string.h>

/* P5092 Provider selects the FILE override format from the filename.
 * An extensionless override is ignored, even when its bytes are JSON. */
static inline int bt_handoff_framework_path_valid(const char *path) {
    size_t length, suffix_length = sizeof(BT_HANDOFF_FRAMEWORK_JSON_SUFFIX) - 1;
    if (!path || path[0] != '/')
        return 0;
    length = strlen(path);
    return length > suffix_length &&
           !strcmp(path + length - suffix_length, BT_HANDOFF_FRAMEWORK_JSON_SUFFIX);
}

#endif
