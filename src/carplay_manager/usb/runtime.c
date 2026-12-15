#define _POSIX_C_SOURCE 200809L
#include "runtime.h"
#include "iap2_application.h"
#include "../carplay_manager.h"
#include "airplay/server.h"
#include "../dsicarplay/dsicarplay_provider.h"
#include "../dsicarplay/dsicarplay_port.h"
#include "../native_session.h"
#include "../vehicle_provider.h"
#include "../cluster/carplay_cluster.h"
#include "../../common/async_log.h"
#include "../profile/info.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>

/* Local startup budget for the vehicle identity prelude. */
enum { CM_WIRED_VEHICLE_IDENTITY_WAIT_MS = 3000 };
#define CM_WIRED_SAP_HELPER "/mnt/app/root/hooks/carplay_manager"
struct cm_usb_runtime {
    struct cm_manager *manager;
    struct dsicarplay_provider *provider;
    /* Shared native session: DSI port (open while ready and current), HMI
     * platform, audio focus and the start lifecycle. */
    struct cm_native_session native;
    struct usb_airplay_server server;
    struct cm_usb_iap2_application app;
    unsigned epoch;
    uint64_t interface_deadline, interface_retry;
};
static unsigned playback(void *context, uint64_t key, uint64_t stream,
                         const struct cp_playback_command *command, uint64_t now) {
    return carplay_cluster_playback(((struct cm_usb_runtime *)context)->app.cluster, key, stream,
                                    command, now);
}
static unsigned playback_poll(void *context, uint64_t key, uint64_t now) {
    return carplay_cluster_playback_poll(((struct cm_usb_runtime *)context)->app.cluster, key, now);
}
static size_t playback_reply(void *context, uint64_t key, const unsigned char **body,
                             uint64_t *stream) {
    return carplay_cluster_playback_reply(((struct cm_usb_runtime *)context)->app.cluster, key,
                                          body, stream);
}
static size_t playback_event(void *context, const unsigned char **body, uint64_t *stream) {
    return carplay_cluster_playback_event(((struct cm_usb_runtime *)context)->app.cluster, body,
                                          stream);
}
static int playback_allowed(void *context) {
    struct cm_usb_runtime *r = context;
    struct cm_vehicle_measurements state = {0};
    int valid = dsicarplay_vehicle_snapshot(r->provider, &state, NULL);
    carplay_cluster_playback_park(r->app.cluster, valid && state.park_valid && state.parked);
    return carplay_cluster_playback_allowed(r->app.cluster);
}
static void playback_close(void *context, uint64_t stream) {
    carplay_cluster_playback_close(((struct cm_usb_runtime *)context)->app.cluster, stream);
}
static int vehicle_identity(void *context, unsigned epoch, unsigned *engine) {
    struct cm_usb_runtime *r = context;
    uint64_t start = airplay_clock_now_ms();
    for (;;) {
        struct cm_vehicle_identity identity = {0};
        pthread_mutex_lock(&r->manager->mutex);
        int current = r->manager->epoch == epoch && !r->manager->stop && !r->manager->cancel;
        pthread_mutex_unlock(&r->manager->mutex);
        if (!current) {
            return 0;
        }
        if (dsicarplay_vehicle_snapshot(r->provider, NULL, &identity) && identity.engine_valid) {
            *engine = identity.engine;
            return 1;
        }
        uint64_t now = airplay_clock_now_ms();
        if (!start || now < start || now - start >= CM_WIRED_VEHICLE_IDENTITY_WAIT_MS) {
            cp_log_puts(
                "wired_iap_vehicle stage=identity status=omitted reason=engine_unavailable");
            return 0;
        }
        struct timespec pause = {0, CM_POLL_MS * 1000000L};
        nanosleep(&pause, NULL);
    }
}
static int alive(void *context) {
    struct cm_usb_runtime *r = context;
    struct cm_manager *m = r->manager;
    pthread_mutex_lock(&m->mutex);
    int valid = r->epoch && m->epoch == r->epoch && !m->cancel && !m->stop;
    pthread_mutex_unlock(&m->mutex);
    return valid;
}
/* The native port stays open while the session is ready and current. */
static int port_open(void *context) {
    struct cm_usb_runtime *r = context;
    return r->native.ready && alive(r);
}
/* New native requests also wait for the iAP2 application. */
static int admit(void *context) {
    struct cm_usb_runtime *r = context;
    return alive(r) && !cm_usb_iap2_application_busy(&r->app, airplay_clock_now_ms());
}
static int configuration_valid(void *context, const struct dm_configuration *config,
                               uint64_t generation) {
    (void)context;
    (void)generation;
    return carplay_info_configuration_valid(config);
}
static int bluetooth_handoff(void *context, const char *address) {
    struct cm_usb_runtime *r = context;
    return r->native.ready && alive(r) &&
           cm_native_bluetooth_request(r->manager, r->epoch, address);
}
static void withdraw(void *context) {
    struct cm_usb_runtime *r = context;
    carplay_cluster_playback_close(r->app.cluster, 0);
    cm_native_bluetooth_release(r->manager, r->epoch);
    pthread_mutex_lock(&r->manager->mutex);
    r->manager->wired_record_ready = 0;
    pthread_mutex_unlock(&r->manager->mutex);
    cm_native_session_publish(&r->native, 0);
}
static void stop(void *context) {
    struct cm_usb_runtime *r = context;
    if (!r->epoch) {
        return;
    }
    withdraw(r);
    cm_usb_iap2_application_stop(&r->app);
    usb_airplay_server_stop(&r->server, airplay_clock_now_ms());
    while (!usb_airplay_server_reap(&r->server, airplay_clock_now_ms())) {
        struct pollfd empty = {-1, 0, 0};
        poll(&empty, 0, CM_POLL_MS);
    }
    cm_native_session_end(&r->native);
    r->epoch = 0;
    cp_log_puts("carplay_manager=wired_network_closed");
}
static int authenticated(void *context, unsigned epoch) {
    struct cm_usb_runtime *r = context;
    if (!epoch || r->epoch) {
        return 0;
    }
    r->epoch = epoch;
    usb_airplay_server_init(&r->server);
    cm_native_session_init(&r->native, r->provider, port_open, admit, r);
    r->server.session.platform =
        (struct usb_airplay_platform){.hmi = r->native.hmi,
                                      .alive = alive,
                                      .withdraw = withdraw,
                                      .context = r,
                                      .bluetooth_handoff = bluetooth_handoff,
                                      .playback = playback,
                                      .playback_poll = playback_poll,
                                      .playback_reply = playback_reply,
                                      .playback_event = playback_event,
                                      .playback_allowed = playback_allowed,
                                      .playback_close = playback_close};
    r->server.session.audio.focus = r->native.focus;
    cm_native_session_begin(&r->native, epoch);
    uint64_t now = airplay_clock_now_ms();
    if (!now) {
        stop(r);
        return 0;
    }
    if (!cm_usb_iap2_application_start(&r->app, r->manager->child_status_fd, r->provider, now)) {
        stop(r);
        return 0;
    }
    r->interface_deadline = now + WIRED_INTERFACE_TIMEOUT_MS;
    r->interface_retry = now;
    cp_log_printf("carplay_manager=wired_network_authenticated epoch=%u\n", epoch);
    return 1;
}
static int tick(void *context, unsigned epoch) {
    struct cm_usb_runtime *r = context;
    uint64_t now = airplay_clock_now_ms();
    if (!r->epoch || epoch != r->epoch || !now || !alive(r) || dsicarplay_failed(r->provider)) {
        return 0;
    }
    cm_native_bluetooth_poll(r->manager);
    if (!cm_usb_iap2_application_tick(&r->app, now)) {
        return CM_NETWORK_FAILED;
    }
    if (!r->server.active && now >= r->interface_retry) {
        if (now >= r->interface_deadline) {
            cp_log_puts("carplay_manager=wired_interface_timeout");
            return 0;
        }
        if (!usb_airplay_server_open_carplay0(&r->server, epoch, CM_WIRED_SAP_HELPER)) {
            int error = errno;
            if (error != ENODEV && error != ENXIO && error != EADDRNOTAVAIL && error != ENOENT) {
                cp_log_printf("carplay_manager=wired_start_failed errno=%d\n", error);
                return 0;
            }
            r->interface_retry = now + WIRED_INTERFACE_RETRY_MS;
        }
    }
    enum wd_error error;
    struct dm_configuration config;
    uint64_t generation;
    switch (cm_native_session_tick(&r->native, now, configuration_valid, r, &config, &generation,
                                   &error)) {
    case CM_NATIVE_FAILED:
        return CM_NETWORK_FAILED;
    case CM_NATIVE_CONFIGURED:
        r->server.configuration = config;
        r->server.configuration_generation = generation;
        break;
    case CM_NATIVE_UPDATED:
        /* Later generations reach /info until the phone has seen the profile. */
        if (!usb_airplay_server_configure(&r->server, &config, generation, now)) {
            return CM_NETWORK_FAILED;
        }
        break;
    default:
        break;
    }
    if (r->native.configured && r->server.active &&
        !usb_airplay_server_tick(&r->server, epoch, 1, now)) {
        return CM_NETWORK_FAILED;
    }
    if (r->server.ended) {
        return CM_NETWORK_ENDED;
    }
    cm_native_session_publish(&r->native,
                              r->native.configured &&
                                  usb_airplay_session_ready(&r->server.session, &r->server.control,
                                                            r->server.event_connection));
    if (r->native.ready && !r->native.started &&
        usb_airplay_session_started(&r->server.session, &r->server.control,
                                    r->server.event_connection)) {
        pthread_mutex_lock(&r->manager->mutex);
        r->manager->wired_record_ready = 1;
        pthread_mutex_unlock(&r->manager->mutex);
        cm_native_state(r->manager, epoch, CM_STARTED);
        cm_native_session_started(&r->native);
        cp_log_puts("carplay_manager=wired_record_started hmi=ready event=connected");
    }
    return CM_NETWORK_RUNNING;
}
struct cm_usb_runtime *cm_usb_runtime_create(struct cm_manager *m, struct dsicarplay_provider *p) {
    if (!m || !p || m->usb_network.context) {
        return NULL;
    }
    struct cm_usb_runtime *r = calloc(1, sizeof(*r));
    if (!r) {
        return NULL;
    }
    r->manager = m;
    r->provider = p;
    usb_airplay_server_init(&r->server);
    m->usb_network.authenticated = authenticated;
    m->usb_network.vehicle_identity = vehicle_identity;
    m->usb_network.tick = tick;
    m->usb_network.stop = stop;
    m->usb_network.context = r;
    return r;
}
void cm_usb_runtime_close(struct cm_usb_runtime **slot) {
    if (!slot || !*slot) {
        return;
    }
    struct cm_usb_runtime *r = *slot;
    stop(r);
    r->manager->usb_network.authenticated = NULL;
    r->manager->usb_network.vehicle_identity = NULL;
    r->manager->usb_network.tick = NULL;
    r->manager->usb_network.stop = NULL;
    r->manager->usb_network.context = NULL;
    free(r);
    *slot = NULL;
}
