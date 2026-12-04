#ifndef SI_DISPATCH_BOUNDARY_H
#define SI_DISPATCH_BOUNDARY_H
#include <pthread.h>

struct si_dispatch_api {
    int (*stock)(void *creator, const void *shared_event);
    void (*before)(void *context);
    void (*after)(void *context, int stock_result);
};
struct si_dispatch_boundary {
    pthread_t event_thread;
    void *creator, *context;
    struct si_dispatch_api api;
    unsigned depth;
};
/* Bind from the SI initialization event, with the reviewed Creator instance
 * and original full dispatch implementation, not COMM's default dispatcher.
 * Only SI may access/change this object after initialization. */
int si_dispatch_init(struct si_dispatch_boundary *boundary, void *creator,
                     const struct si_dispatch_api *api, void *context);
/* before/after bracket the complete stock main event and internal tail. The
 * original return and SharedPtr lifetime remain stock-owned. Foreign callers
 * receive stock dispatch without accessing wireless/native ownership callbacks.
 * Runtime caller must route the verified Creator vtable slot through this API. */
int si_dispatch_call(struct si_dispatch_boundary *boundary, void *creator,
                     const void *shared_event);
#endif
