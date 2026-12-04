#include "dispatch_boundary.h"
#include <string.h>

int si_dispatch_init(struct si_dispatch_boundary *boundary, void *creator,
                     const struct si_dispatch_api *api, void *context) {
    if (!boundary || !creator || !api || !api->stock || !api->before || !api->after)
        return 0;
    memset(boundary, 0, sizeof(*boundary));
    boundary->event_thread = pthread_self();
    boundary->creator = creator;
    boundary->context = context;
    boundary->api = *api;
    return 1;
}
int si_dispatch_call(struct si_dispatch_boundary *boundary, void *creator,
                     const void *shared_event) {
    int result;
    if (creator != boundary->creator || !pthread_equal(boundary->event_thread, pthread_self()))
        return boundary->api.stock(creator, shared_event);
    /* Nested dispatch stays within the outer ownership transaction. */
    boundary->depth++;
    if (boundary->depth == 1)
        boundary->api.before(boundary->context);
    result = boundary->api.stock(creator, shared_event);
    if (boundary->depth == 1)
        boundary->api.after(boundary->context, result);
    boundary->depth--;
    return result;
}
