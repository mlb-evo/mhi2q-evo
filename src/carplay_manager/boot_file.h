#ifndef CM_BOOT_FILE_H
#define CM_BOOT_FILE_H
#include <sys/types.h>
#include <sys/stat.h>
/* Saved P5092 /tmp PID/lock captures report 2, whereas ordinary host files
 * report 1. This is metadata compatibility, not proof of physical alias count.
 * Keep owner/mode/type and opened-object checks at the callers. */
#ifndef CM_QNX_TMP_METADATA
#ifdef __QNXNTO__
#define CM_QNX_TMP_METADATA 1
#else
#define CM_QNX_TMP_METADATA 0
#endif
#endif
enum { CM_HOST_FILE_LINK_COUNT = 1, CM_P5092_TMP_REPORTED_LINK_COUNT = 2 };
static inline int cm_boot_file_links_match_profile(nlink_t links) {
    return links == CM_HOST_FILE_LINK_COUNT ||
           (CM_QNX_TMP_METADATA && links == CM_P5092_TMP_REPORTED_LINK_COUNT);
}
#endif
