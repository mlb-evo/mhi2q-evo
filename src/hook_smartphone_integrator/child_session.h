#ifndef SI_CHILD_SESSION_H
#define SI_CHILD_SESSION_H
#include "child_registration.h"
#include "child_transport.h"
#include "p5092_child.h"

enum si_child_session_phase {
    SI_CHILD_SESSION_IDLE,
    SI_CHILD_SESSION_ORIGINAL_RETIRING,
    SI_CHILD_SESSION_LAUNCHING,
    SI_CHILD_SESSION_ACTIVE,
    SI_CHILD_SESSION_CLEANUP,
    SI_CHILD_SESSION_FAULT
};
/* Trusted native adapter, not an IPC admission switch. All pointed-to factory,
 * registry and controller storage has process lifetime. Original registration
 * is recreated with the actual typed native API in its retained outer slot.
 * The actor never synthesizes a native reference or clears a foreign slot. */
struct si_child_session_api {
    int (*admit)(void *, const struct si_child_selection *);
    int (*cancel_producers)(void *, const struct si_callback_source *);
    int (*producers_drained)(void *);
    void *context;
    const void *factory, *original_listener, *original_reply;
    uint32_t *original_slot, *borrowed_slot;
    struct si_child_registration_api registration;
    struct si_original_registration_api copy;
};
struct si_child_session {
    pthread_t owner;
    struct si_child_lifecycle *child;
    struct si_callback_gate *gate;
    struct si_native_scheduler *scheduler;
    struct si_child_channel *transport;
    struct si_child_session_api api;
    struct si_child_registration original, current;
    uint64_t counter, finalization_fence;
    enum si_child_session_phase phase;
    unsigned original_restored, has_bootstrap;
    struct cp_session_bootstrap bootstrap;
};
/* SI-only. Caller passes contract to native backend bind, then installs channel
 * using si_p5092_child_set_channel before enabling runtime selection. */
int si_child_session_init(struct si_child_session *, struct si_child_lifecycle *,
                          struct si_callback_gate *, struct si_native_scheduler *,
                          struct si_child_channel *, const struct si_child_session_api *);
struct si_p5092_child_contract si_child_session_contract(struct si_child_session *);
struct si_p5092_child_channel si_child_session_channel(struct si_child_session *);
/* USB adopts the actual SI PREPARED context before asynchronous original
 * retirement, so the native caller may record STARTING while no PID exists.
 * WLAN preparation remains after original closure. */
int si_child_session_start(struct si_child_session *, const struct si_child_selection *);
/* WLAN-only owned snapshot. Caller must admit a current accepted BT source
 * whose epoch/generation match selection, and stop the actor on source loss. */
int si_child_session_start_bootstrap(struct si_child_session *, const struct si_child_selection *,
                                     const struct cp_session_bootstrap *);
int si_child_session_stop(struct si_child_session *);
/* Called by SI wake/drain, never from worker/native callback threads. */
int si_child_session_poll(struct si_child_session *);
/* Runtime validator routes TIMER separately; this handles private reply and
 * channel events. The actor's storage remains alive through native closure. */
int si_child_session_validate(void *, const struct si_callback_source *, enum si_callback_kind,
                              uint64_t registration);
#endif
