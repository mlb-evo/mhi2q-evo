#ifndef SI_P5092_OWNER_H
#define SI_P5092_OWNER_H
#include "native_owner.h"
#include "p5092_records.h"
struct si_p5092_owner_api {
    struct si_record_api records;
    void (*set_state)(void *controller, unsigned state);
    void (*publish)(void *publisher, uint32_t id, unsigned app, unsigned report, unsigned teardown,
                    unsigned valid);
};
struct si_p5092_owner_context {
    void *controller;
    struct si_p5092_owner_api api;
};
/* Before any interception. Gates complete functions and relevant vtables.
 * If setState is intercepted later, substitute its original RX trampoline in
 * this private prepared API. Output unchanged on failure. */
int si_p5092_owner_prepare(struct si_p5092_owner_api *prepared);
/* SI-thread read-only preflight; no FSM construction, publication or USB work. */
int si_p5092_owner_ready(const struct si_p5092_owner_context *context);
/* On SI event thread after controller construction: verify the singleton and
 * its publisher, then bind the controller and prepared API into the context
 * used by the SI_CHILD backend. Context must outlive every queued operation. */
int si_p5092_owner_context_bind(struct si_p5092_owner_context *context,
                                const struct si_p5092_owner_api *prepared);
#endif
