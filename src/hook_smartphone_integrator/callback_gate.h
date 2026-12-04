#ifndef SI_CALLBACK_GATE_H
#define SI_CALLBACK_GATE_H
#include <pthread.h>
#include <stdint.h>

/* Controller front-door callbacks. Pointer arguments are copied by the pinned
 * ABI wrapper before submission; this queue never borrows native pointers. */
enum si_callback_kind {
    SI_CALLBACK_TIMER,
    SI_CALLBACK_WATCHDOG,
    SI_CALLBACK_APP_STATE,
    SI_CALLBACK_PROCESS_DEAD,
    SI_CALLBACK_SERVICE_JOB,
    SI_CALLBACK_LOGS_WRITTEN,
    SI_CALLBACK_APP_RUN_MODE,
    SI_CALLBACK_SET_STATE,
    SI_CALLBACK_DEVICE_CHANGE,
    SI_CALLBACK_MMI_CONNECT,
    SI_CALLBACK_MMI_DISCONNECT,
    SI_CALLBACK_MMI_DISCONNECT_CURRENT,
    SI_CALLBACK_FACTORY_REQUEST,
    SI_CALLBACK_FACTORY_JOB,
    SI_CALLBACK_FINALIZE_JOB,
    SI_CALLBACK_UPDATE_JOB,
    SI_CALLBACK_CHILD_PROXY_LOST,
    SI_CALLBACK_CHILD_TEARDOWN,
    SI_CALLBACK_CHILD_RESTART,
    SI_CALLBACK_CHILD_PARAMETERS_ACCEPTED, /* Delivery telemetry, not COMM readiness. */
    SI_CALLBACK_CHILD_CHANNEL_LOST,
    SI_CALLBACK_REMOVE_ROW,
    SI_CALLBACK_UPSERT_ROW,
    SI_CALLBACK_COUNT
};
enum { SI_CALLBACK_QUEUE_CAPACITY = 32 };
struct si_callback_source {
    uint64_t launch, revision;
    uint32_t app;
};
/* Values are kept from the removed external-WLAN mode (1) so diagnostic
 * callback_mode= log values stay comparable across builds. */
enum si_callback_owner_mode { SI_CALLBACK_OWNER_NATIVE = 0, SI_CALLBACK_OWNER_SI_CHILD = 2 };
struct si_callback_command {
    uint64_t revision;
    uint64_t launch;
    uint64_t source_revision;
    uint64_t registration;
    uint32_t source_app;
    enum si_callback_kind kind;
    uint32_t first, second;
};
struct si_callback_api {
    /* Invoked on the bound SI thread only, without the private mutex held.
     * Reconstruct references in local storage and invoke the original RX
     * trampoline; never the intercepted entry. */
    void (*stock)(void *context, enum si_callback_kind kind, uint32_t first, uint32_t second);
    int (*wake)(void *context);
    void *context;
};
struct si_callback_gate {
    pthread_t event_thread;
    pthread_mutex_t mutex;
    struct si_callback_api api;
    struct si_callback_command queue[SI_CALLBACK_QUEUE_CAPACITY];
    uint64_t revision;
    uint64_t launch_counter, source_launch, source_revision;
    uintptr_t source;
    uint32_t source_app;
    uint32_t wireless_id;
    unsigned head, count;
    enum si_callback_owner_mode mode;
    void (*owned)(void *context, const struct si_callback_source *identity,
                  enum si_callback_kind kind, uint32_t first, uint32_t second);
    void *owned_context;
    int (*registration_valid)(void *, const struct si_callback_source *, enum si_callback_kind,
                              uint64_t);
    void *registration_context;
    void (*control)(void *, enum si_callback_kind, uint32_t, uint32_t);
    void *control_context;
};
enum si_callback_result {
    SI_CALLBACK_FAILED = 0,
    SI_CALLBACK_EXECUTED = 1,
    SI_CALLBACK_QUEUED = 2,
    SI_CALLBACK_CONSUMED = 3,
    SI_CALLBACK_BUSY = 4 /* Connect admission refused; existing work is intact. */
};
/* SI thread initialization. Caller keeps the object alive until interception
 * cannot call it; no live destruction/uninstallation is supported here. */
/* Optional SI_CHILD cancellation router. Runs on SI, without gate mutex, for
 * MMI/device/factory requests, including before any process source exists.
 * Handler retains values and forwards native work only after child cleanup. */
int si_callback_gate_set_control(struct si_callback_gate *,
                                 void (*)(void *, enum si_callback_kind, uint32_t, uint32_t),
                                 void *);
int si_callback_gate_init(struct si_callback_gate *gate, const struct si_callback_api *api);
/* SI thread. Each change invalidates ordinary queued callbacks; producer-
 * tagged process exits follow their source lifetime instead. wireless_id is the
 * wireless-owned row (UINT32_MAX: none); device-change notifications for that
 * exact ID are consumed. Overflow refuses the change. */
/* SI_CHILD consumes untagged lifecycle inputs; producer-bound timer/proxy/job
 * sources retain a copy of the launch token at registration, not delivery. */
int si_callback_gate_advance_mode(struct si_callback_gate *gate, enum si_callback_owner_mode mode,
                                  uint32_t wireless_id);
int si_callback_gate_submit_owned(struct si_callback_gate *gate,
                                  const struct si_callback_source *captured,
                                  enum si_callback_kind kind, uint32_t first, uint32_t second);
/* Registration identity supplements launch identity. Validator runs on SI at
 * drain, outside the queue lock; cancel/rearm invalidates already queued events. */
int si_callback_gate_submit_registered(struct si_callback_gate *gate,
                                       const struct si_callback_source *captured,
                                       enum si_callback_kind kind, uint32_t first, uint32_t second,
                                       uint64_t registration);
int si_callback_gate_set_registration_validator(struct si_callback_gate *gate,
                                                int (*validate)(void *,
                                                                const struct si_callback_source *,
                                                                enum si_callback_kind, uint64_t),
                                                void *context);
int si_callback_gate_set_owned(struct si_callback_gate *gate,
                               void (*owned)(void *, const struct si_callback_source *,
                                             enum si_callback_kind, uint32_t, uint32_t),
                               void *context);
int si_callback_gate_matches_source(struct si_callback_gate *gate,
                                    const struct si_callback_source *identity);
/* SI-only private queue/source retirement proof, additional to native AO and
 * timer/job barrier. Check before restoring native context/releasing mode. */
int si_callback_gate_child_drained(struct si_callback_gate *gate);
/* Called from a verified ABI wrapper after scalar validation/copy. A foreign
 * thread only queues or consumes; failure MUST NOT fall back to stock. Full
 * queue or failed wake is a runtime failure, never permission for mutation.
 * Failed wake retains the command for the next SI drain/wake attempt. */
int si_callback_gate_submit(struct si_callback_gate *gate, enum si_callback_kind kind,
                            uint32_t first, uint32_t second);
/* MMI captures revision with its value snapshot. Reject a handover between
 * capture and submission. */
int si_callback_gate_submit_captured(struct si_callback_gate *gate, enum si_callback_kind kind,
                                     uint32_t first, uint32_t second, uint64_t revision);
/* SI-only drain. A stale command is discarded, including a callback captured
 * before a native handover or SI child mode change and delivered after it. */
int si_callback_gate_drain(struct si_callback_gate *gate);
/* Native callback constructor on SI, before ProcessTNG::init/start. No native
 * pointer is borrowed by queued commands. A live source must retire first;
 * the monotonically increasing launch identity never reuses a pointer as ID. */
int si_callback_gate_bind_source(struct si_callback_gate *gate, uintptr_t source, uint32_t app);
/* Destructor gateway, before native memory release. Safe on foreign threads.
 * Invalidates captured commands as well as later calls from this source. */
void si_callback_gate_retire_source(struct si_callback_gate *gate, uintptr_t source);
/* Producer gateway, not the app-ID-only controller front door. Always queues,
 * even on SI, so a synchronous exit cannot free a still-starting child. */
int si_callback_gate_capture_source(struct si_callback_gate *gate, uintptr_t source,
                                    struct si_callback_source *captured);
int si_callback_gate_submit_source(struct si_callback_gate *gate,
                                   const struct si_callback_source *captured);
#endif
