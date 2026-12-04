#ifndef SI_P5092_CHILD_H
#define SI_P5092_CHILD_H
#include "child_lifecycle.h"
#include "p5092_owner.h"
#include "p5092_support.h"
#include "../common/carplay_session_descriptor.h"
enum {
    SI_CHILD_NATIVE_CALLBACK_OFFSET = sizeof(uint64_t),
    SI_CHILD_NATIVE_PROCESS_OFFSET = SI_CHILD_NATIVE_CALLBACK_OFFSET + sizeof(uint32_t),
    SI_CHILD_NATIVE_PROCESS_BYTES = SI_CHILD_NATIVE_PROCESS_OFFSET + sizeof(uint32_t)
};

struct si_p5092_child_native {
    int (*launch)(void *running);
    void (*stop)(void *info);
    void (*free_process)(void *proxy, uint32_t app);
    unsigned (*service)(unsigned app);
    void (*select)(void *service, unsigned app);
    void (*build_info)(void *proxy, uint32_t device, void *info);
    void (*init)(void *service, const void *info);
    void (*setup)(void *service);
    void (*watchdog)(void *service, int16_t cookie);
    void (*timer_arm)(void *timer, uint32_t app, uint32_t type);
    void (*timer_cancel)(void *timer, uint32_t app);
    void (*usb_finalize)(void *handler, unsigned first, unsigned second);
};
/* These proofs belong to the runtime adapter/transport implementation, never
 * to IPC or a configuration switch. No production installer currently grants
 * them: timer/proxy/job producer binding and manager WLAN descriptor are pending. */
struct si_p5092_child_contract {
    /* Includes coding/FEC/saved intent, actual child transport support and
     * pinned producer registration/cancellation/barrier implementation. */
    int (*ready)(void *context, const struct si_child_selection *selection);
    int (*register_service)(void *context, const struct si_callback_source *identity);
    int (*teardown)(void *context, const struct si_callback_source *identity);
    int (*drained)(void *context, const struct si_callback_source *identity);
    int (*finalization_drained)(void *context, const struct si_callback_source *identity);
    void *context;
};
/* Installed on SI before any launch. Publish may open the private registration
 * before sending the descriptor; retirement/drain close all channel producers. */
struct si_p5092_child_channel {
    int (*publish)(void *, const struct si_callback_source *, const struct cp_session_descriptor *);
    int (*retire)(void *, const struct si_callback_source *);
    int (*drained)(void *);
    void *context;
};
struct si_p5092_child {
    pthread_t event_thread;
    struct si_child_lifecycle *child;
    struct si_callback_gate *gate;
    struct si_p5092_owner_context *owner;
    struct si_p5092_support support;
    struct si_p5092_child_native native;
    struct si_p5092_child_contract contract;
    struct si_p5092_child_channel channel;
    struct si_child_selection selection;
    void *info, *running;
    struct si_callback_source identity;
    unsigned char process[SI_CHILD_NATIVE_PROCESS_BYTES];
    uint32_t saved_state, saved_app, saved_core, saved_device, saved_usb, service_proxy;
    /* SI-thread state. Cookie values are never reused within a launch. */
    uint32_t watchdog_cookie;
    unsigned watchdog_pending, watchdog_healthy;
    unsigned saved_teardown, saved_started, selected, initialized, failed;
    /* SI thread only, scoped to forwarding the real native PREPARED event.
     * The stock handler launches while its stored core state is PREPARING. */
    unsigned usb_prepared_delivery;
    unsigned usb_finalize_phase;
};
/* Before intercept installation: complete native-body/vtable fingerprints.
 * The caller separately prepares owner/support and keeps loaded libraries. */
int si_p5092_child_prepare(struct si_p5092_child_native *native);
/* SI-only, after object construction, with prepared native functions and real
 * runtime/transport contracts. No child launch or native mutation during bind. */
int si_p5092_child_bind(struct si_p5092_child *backend, struct si_child_lifecycle *child,
                        struct si_callback_gate *gate, struct si_p5092_owner_context *owner,
                        const struct si_p5092_support *support,
                        const struct si_p5092_child_native *native,
                        const struct si_p5092_child_contract *contract);
/* SI-only, after actual launch fields are retained. Produces explicit transport
 * from admitted selection and physical connector/USB slot from native context.
 * No synthetic PID, connector->transport inference or borrowed C++ payload. */
int si_p5092_child_set_channel(struct si_p5092_child *, const struct si_p5092_child_channel *);
int si_p5092_child_descriptor(struct si_p5092_child *, struct cp_session_descriptor *);
#endif
