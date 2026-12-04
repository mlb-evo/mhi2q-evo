#ifndef CARPLAY_MANAGER_H
#define CARPLAY_MANAGER_H
#include <stdint.h>
#include <pthread.h>
#include <sys/types.h>
#include "../common/smartphone_app_protocol.h"
#include "../common/carplay_session_descriptor.h"
/* P5092 smartphone-app enums. Separate from transport milestones. */
enum cm_service_state {
    CM_SETUP_COMPLETED = CP_SMARTPHONE_SETUP_COMPLETED,
    CM_SETUP_FAILED = CP_SMARTPHONE_SETUP_FAILED,
    CM_STARTED = CP_SMARTPHONE_STARTED,
    CM_TEARDOWN_COMPLETE = CP_SMARTPHONE_TEARDOWN_COMPLETE,
    CM_STOPPED = CP_SMARTPHONE_STOPPED,
    CM_ERROR = CP_SMARTPHONE_ERROR
};
enum cm_watchdog {
    CM_WATCHDOG_UNKNOWN = CP_SMARTPHONE_WATCHDOG_UNKNOWN,
    CM_WATCHDOG_OK = CP_SMARTPHONE_WATCHDOG_OK,
    CM_WATCHDOG_NOK = CP_SMARTPHONE_WATCHDOG_NOK
};
enum cm_connector {
    CM_CONNECTOR_OLD = CP_SESSION_CONNECTOR_OLD,
    CM_CONNECTOR_NEW = CP_SESSION_CONNECTOR_NEW
};
/* Parent network callback result, distinct from smartphone-app wire states. */
enum cm_network_result { CM_NETWORK_FAILED, CM_NETWORK_RUNNING, CM_NETWORK_ENDED };
enum cm_progress {
    CM_USB_OPEN = 1,
    CM_USB_DETECTED = 2,
    CM_USB_LINK_READY = 3,
    CM_USB_IDENTIFIED = 4,
    CM_USB_SESSION_READY = 5
};
enum {
    CM_EXIT_LOGGER_UNAVAILABLE = 70,
    CM_ATTEMPT_LIMIT = 3,
    CM_ATTEMPT_TIMEOUT_MS = 8000,
    CM_SESSION_TIMEOUT_MS = 75000,
    CM_RETRY_DELAY_MS = 250,
    CM_CHILD_STOP_MS = 500,
    CM_POLL_MS = 20,
    CM_START_TIMEOUT_SECONDS = 5,
    CM_STATUS_BYTES = 4,
    CM_WORKER_STATUS_FD = 3,
    CM_DEVICE_BYTES = 0x20,
    CM_DEVICE_CONNECTOR_OFFSET = 0x0c
};
#define CM_USB_ENDPOINT "/dev/otg-cinemo"
#define CM_FRAMEWORK "/etc/eso/production/framework.json"
#define CM_AGENT "dio_manager"
#define CM_SERVICE "asi.media.smartphoneapp.ISmartPhoneApp"
#define CM_AGENT_ENDPOINT "/dev/eso/dio_manager"
#define CM_IDENTITY_HELPER "/mnt/app/root/hooks/identity_provider"
#define CM_AUTH_HELPER "/mnt/app/root/hooks/mfi_auth_helper"
#ifndef CM_LOG_PATH
#define CM_LOG_PATH "/tmp/carplay-manager.log"
#endif
/* The shared log appends across sessions in RAM-backed /tmp. A manager start
 * truncates a larger log in place (rename is unusable in /tmp on P5092). */
#define CM_LOG_LIMIT_BYTES (4L * 1024L * 1024L)
struct cm_manager {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    unsigned epoch, setup, setup_seen, cancel, stop, initialized, connector;
    unsigned started, start_failed, progress, attempts, session_ready, bootstrap_timeout;
    int child_status_fd;
    pid_t child;
    uint64_t child_started, retry_after;
    const char *executable;
    void *native;
    struct cp_session_descriptor session;
    unsigned session_bound, wireless_core_bound, wired_record_ready;
    int (*owner_alive)(void *);
    void *owner_context;
    /* Same-thread parent network owner; initialized by the unified runtime. */
    struct {
        int (*vehicle_identity)(void *, unsigned epoch, unsigned *engine);
        int (*authenticated)(void *, unsigned epoch);
        int (*tick)(void *, unsigned epoch);
        void (*stop)(void *);
        void *context;
    } usb_network;
};
/* Before native context init/setup: immutable descriptor supplied by the
 * SI IPC adapter, whose connection/provenance checks are separate. Duplicate
 * identical delivery is harmless; another session needs completed teardown. */
int cm_bind_session(struct cm_manager *, const struct cp_session_descriptor *);
uint64_t cm_now_ms(void);
int cm_native_start(struct cm_manager *);
void cm_native_stop(struct cm_manager *);
/* Process-local shared Agent attachment. Caller owns an already started native
 * Agent and unchanged stock configuration, and keeps manager/context alive.
 * No second lock, OSAL/Util init, Agent ctor/start or config override is created.
 * Withdraw before owner shutdown; detach only AFTER owner Agent shutdown joins
 * its callbacks. Failed detach retains dependencies and forbids owner disposal. */
int cm_native_attach(struct cm_manager *, void *agent);
void cm_native_withdraw(struct cm_manager *);
int cm_native_detach(struct cm_manager *);
/* USB-owned request, dispatched on the existing stock Agent AO. */
int cm_native_bluetooth_request(struct cm_manager *, unsigned epoch, const char *address);
void cm_native_bluetooth_poll(struct cm_manager *);
void cm_native_bluetooth_release(struct cm_manager *, unsigned epoch);
/* Native AO delivery checks epoch again, including client loss/init changes. */
void cm_native_state(struct cm_manager *, unsigned epoch, enum cm_service_state);
int cm_usb_worker(const char *endpoint);
int cm_usb_session_worker(const char *, const char *, const char *);
#endif
