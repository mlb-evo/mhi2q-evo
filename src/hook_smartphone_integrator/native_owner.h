#ifndef SI_NATIVE_OWNER_H
#define SI_NATIVE_OWNER_H
#include "records.h"
#include <stddef.h>
#include <stdint.h>

/* P5092 native SI owner context (DataProxy fields) and internal publication
 * reports used by the SI_CHILD backend. The project no longer writes these
 * fields through a separate external-receiver owner (removed 2026-11-09). */
enum {
    SI_OWNER_APP_OFFSET = 0x4d8,
    SI_OWNER_CORE_STATE_OFFSET = 0x4dc,
    SI_OWNER_DEVICE_OFFSET = 0x4e8,
    SI_OWNER_USB_INDEX_OFFSET = 0x4f4,
    SI_OWNER_TEARDOWN_OFFSET = 0x562,
    SI_OWNER_SERVICE_STARTED_OFFSET = 0x563,
    SI_OWNER_APP_CARPLAY = 0,
    SI_OWNER_DEVICE_NONE = 0,
    SI_OWNER_CORE_UNKNOWN = 0,
    SI_OWNER_CORE_INITIALIZED = 5,
    SI_OWNER_CORE_ERROR_SETUP = 11,
    SI_OWNER_CORE_ERROR_RUNTIME = 12,
    SI_OWNER_REPORT_DEINITIALIZED = 7,
    SI_OWNER_REPORT_SERVICE_STARTED = 3,
    SI_OWNER_REPORT_STOPPED = 9,
    SI_OWNER_REPORT_SERVICE_STOPPED = 10,
    SI_OWNER_NO_TEARDOWN = 0
};
#define SI_OWNER_APP_NONE UINT32_MAX
#define SI_OWNER_USB_NONE UINT32_MAX
#endif
