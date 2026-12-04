#ifndef CARPLAY_MANAGER_SERVICE_FIXTURE_H
#define CARPLAY_MANAGER_SERVICE_FIXTURE_H
/* Host-only firmware/provider boundary. The real runtime still owns entry,
 * transport dispatch, stop handling and service cleanup ordering. */
#include "../src/carplay_manager/shared_services.h"
#include "../src/carplay_manager/usb/runtime.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
#include "../src/carplay_manager/wlan/receiver.h"
#include <assert.h>

static int fixture_services_start(struct cm_manager *);
static void fixture_services_stop(struct cm_manager *);

int cm_shared_services_start(struct cm_manager *m, int active, struct cm_shared_services **out) {
    assert(active && !*out && !m->native);
    *out = (struct cm_shared_services *)m;
    m->native = m;
    return fixture_services_start(m);
}
int cm_shared_services_stop(struct cm_shared_services **slot) {
    if (*slot) {
        struct cm_manager *m = (struct cm_manager *)*slot;
        assert(m->native == m && !m->owner_alive && !m->owner_context);
        fixture_services_stop(m);
        m->native = NULL;
        *slot = NULL;
    }
    return 1;
}
struct dsicarplay_provider *cm_shared_services_provider(const struct cm_shared_services *services) {
    return (struct dsicarplay_provider *)services;
}
/* These fixtures exercise the USB supervisor with their own network boundary. */
struct cm_usb_runtime *cm_usb_runtime_create(struct cm_manager *m,
                                             struct dsicarplay_provider *provider) {
    assert(m->native == m && provider == (struct dsicarplay_provider *)m);
    return (struct cm_usb_runtime *)m;
}
void cm_usb_runtime_close(struct cm_usb_runtime **slot) {
    if (*slot) {
        struct cm_manager *m = (struct cm_manager *)*slot;
        assert(m->native == m);
        *slot = NULL;
    }
}
int dsicarplay_failed(struct dsicarplay_provider *provider) {
    assert(provider);
    return 0;
}
int wlan_receiver_run(const struct wlan_receiver_config *config,
                      const struct wlan_receiver_host *host) {
    (void)config;
    (void)host;
    assert(!"USB fixture entered WLAN receiver");
    return 1;
}

#endif
