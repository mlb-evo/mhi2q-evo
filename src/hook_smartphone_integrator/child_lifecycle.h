#ifndef SI_CHILD_LIFECYCLE_H
#define SI_CHILD_LIFECYCLE_H
#include "callback_gate.h"

/* Private policy values, not smartphone-app wire states or native FSM values. */
enum si_child_transport { SI_CHILD_USB, SI_CHILD_WLAN };
enum si_child_phase {
    SI_CHILD_IDLE,
    SI_CHILD_PREPARING,
    SI_CHILD_STARTING,
    SI_CHILD_INITIALIZING,
    SI_CHILD_INITIALIZED,
    SI_CHILD_RUNNING,
    SI_CHILD_STOPPING,
    SI_CHILD_CLEANUP
};
enum si_child_event {
    SI_CHILD_PROXY_READY,
    SI_CHILD_SETUP_COMPLETE,
    SI_CHILD_MEDIA_STARTED,
    SI_CHILD_FAILURE,
    SI_CHILD_PROCESS_EXIT
};
struct si_child_selection {
    enum si_child_transport transport;
    uint32_t device;
    uint64_t epoch, generation;
};
struct si_child_api {
    /* Read-only: real keyed app-info, idle native owner, all process refs and
     * pending dump empty, transport descriptor supported by the target child.
     * WLAN must not use today's USB-only manager setup or fake USB parameters. */
    int (*admit)(void *context, const struct si_child_selection *selection);
    /* Native-owned transport/init-info preparation. A failure may need cleanup;
     * never memset native C++ strings or synthesize PREPARED for WLAN. */
    int (*prepare)(void *context, const struct si_child_selection *selection);
    /* Common launch wrapper, returning the token actually bound by native
     * callback construction. No independent spawn/PID ownership in this core. */
    int (*launch)(void *context, struct si_callback_source *identity);
    /* Common init/setup after proxy registration. Bind service/proxy/job
     * producers to this immutable token before issuing asynchronous work. */
    int (*init_setup)(void *context, const struct si_callback_source *identity);
    int (*stop)(void *context);
    /* Original process-dead cleanup, invoked once after launch validation. */
    void (*process_dead)(void *context);
    int (*quiescent)(void *context);
    /* True only after retiring callback/timer/job producers and a verified
     * SI queue barrier. Empty process fields alone do not prove a safe restart. */
    int (*barrier)(void *context);
    /* False retains SI_CHILD ownership; never release over a foreign context. */
    int (*restore)(void *context);
    /* Backend validates the pinned native payload/phase and routes tagged
     * events through si_child_notify. Never recover the token at delivery. */
    void (*owned)(void *context, const struct si_callback_source *identity,
                  enum si_callback_kind kind, uint32_t first, uint32_t second);
    void *context;
};
struct si_child_lifecycle {
    pthread_t event_thread;
    struct si_callback_gate *gate;
    struct si_child_api api;
    struct si_child_selection selection;
    struct si_callback_source identity;
    uint64_t last_launch;
    uint32_t saved_scope;
    enum si_child_phase phase;
    unsigned transition, stop_sent, prepared;
};
enum si_child_result { SI_CHILD_FAILED, SI_CHILD_APPLIED, SI_CHILD_IGNORED };
int si_child_init(struct si_child_lifecycle *child, struct si_callback_gate *gate,
                  const struct si_child_api *api);
/* Reserve guard while the original registration retires asynchronously. No
 * native prepare/launch occurs at reservation; stop/poll aborts safely.
 * The SI actor keeps this reservation until restoration finishes. */
int si_child_reserve(struct si_child_lifecycle *, const struct si_child_selection *);
/* Adopt a genuinely SI-prepared USB context before returning to the native
 * launch caller. No process starts here. Idempotent within one reservation;
 * launch_reserved then uses the retained context without a second admission. */
int si_child_prepare_reserved(struct si_child_lifecycle *);
int si_child_launch_reserved(struct si_child_lifecycle *);
int si_child_start(struct si_child_lifecycle *child, const struct si_child_selection *selection);
int si_child_notify(struct si_child_lifecycle *child, const struct si_callback_source *identity,
                    enum si_child_event event);
int si_child_stop(struct si_child_lifecycle *child);
int si_child_poll_cleanup(struct si_child_lifecycle *child);
#endif
