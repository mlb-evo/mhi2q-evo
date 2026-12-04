#ifndef SI_P5092_INTERCEPTS_H
#define SI_P5092_INTERCEPTS_H
#include "arm_intercepts.h"
enum si_p5092_intercept_slot {
    SI_INTERCEPT_DISPATCH,
    SI_INTERCEPT_RESOLVE,
    SI_INTERCEPT_HASH,
    SI_INTERCEPT_ATTACHED,
    SI_INTERCEPT_ADD,
    SI_INTERCEPT_MMI_DISCONNECT,
    SI_INTERCEPT_MMI_CONNECT,
    SI_INTERCEPT_MMI_DISCONNECT_CURRENT,
    SI_INTERCEPT_TIMER,
    SI_INTERCEPT_WATCHDOG,
    SI_INTERCEPT_APP_STATE,
    SI_INTERCEPT_PROCESS_DEAD,
    SI_INTERCEPT_SERVICE_JOB,
    SI_INTERCEPT_LOGS_WRITTEN,
    SI_INTERCEPT_SET_STATE,
    SI_INTERCEPT_APP_RUN_MODE,
    SI_INTERCEPT_REMOVE,
    SI_INTERCEPT_DEVICE_CHANGE,
    SI_INTERCEPT_FACTORY_REQUEST,
    SI_INTERCEPT_FACTORY_JOB,
    SI_INTERCEPT_FINALIZE_JOB,
    SI_INTERCEPT_UPDATE_JOB,
    SI_INTERCEPT_PROCESS_CALLBACK_CONSTRUCT,
    SI_INTERCEPT_PROCESS_CALLBACK,
    SI_INTERCEPT_PROCESS_CALLBACK_DELETE,
    SI_INTERCEPT_TIMER_ARM,
    SI_INTERCEPT_TIMER_CANCEL,
    SI_INTERCEPT_CHILD_LAUNCH,
    SI_INTERCEPT_USB_REMOVAL_EVENT,
    SI_INTERCEPT_USB_DEVICE_REMOVED,
    SI_INTERCEPT_USB_DEVICE_INSERTED,
    SI_INTERCEPT_PUBLISH_LIST,
    SI_INTERCEPT_COUNT
};
/* Constructor-only, before SI main. All targets must be aligned ARM functions.
 * Successful originals point at immutable RX trampolines for process lifetime.
 * Outputs remain unchanged on failure. FATAL requires shutdown before SI main.
 * No logger/worker startup here; the caller owns those and fatal termination.
 * This installer alone does not implement a wireless manager or load itself.
 */
int si_p5092_intercepts_install(const uint32_t targets[SI_INTERCEPT_COUNT],
                                uint32_t originals[SI_INTERCEPT_COUNT]);
/* Only after full loaded-image fingerprint: remove initial writable text. */
int si_p5092_host_readonly(uint32_t address, size_t size);

#endif
