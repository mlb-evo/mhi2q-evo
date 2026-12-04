#ifndef WLAN_PLATFORM_FIXTURE_H
#define WLAN_PLATFORM_FIXTURE_H
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
/* Each synthetic receiver owns its adapter separately from transport state. */
static inline struct dsicarplay_provider *receiver_fixture_dsi(const struct receiver *r) {
    return r->provider;
}
static inline void receiver_fixture_platform_set(struct receiver *r,
                                                 struct dsicarplay_provider *d) {
    r->provider = d;
    if (!d) {
        return;
    }
    cm_native_session_init(&r->native, d, NULL, NULL, r);
    r->focus = r->native.focus;
}
/* Managed host for synthetic receivers: the receiver only runs under one. */
static int receiver_fixture_stopping(void *context) {
    (void)context;
    return 0;
}
static int receiver_fixture_event(void *context, enum wlan_receiver_event event) {
    (void)context;
    (void)event;
    return 1;
}
static inline void receiver_fixture_host(struct receiver *r, uint64_t generation) {
    static struct wlan_receiver_session session;
    static struct wlan_receiver_host host;
    session = (struct wlan_receiver_session){generation, receiver_fixture_event, NULL, NULL};
    host = (struct wlan_receiver_host){receiver_fixture_stopping, NULL, r->provider, getpid(),
                                       &session};
    r->host = &host;
}
static inline void receiver_fixture_platform_stop(struct receiver *r) {
    dsicarplay_close(receiver_fixture_dsi(r));
    receiver_fixture_platform_set(r, NULL);
}
#endif
