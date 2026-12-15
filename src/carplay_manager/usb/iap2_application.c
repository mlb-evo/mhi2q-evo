#include "iap2_application.h"
#include "../iap2/iap2_application_router.h"
#include "../iap2/iap2_subscriptions.h"
#include "../coverart/carplay_coverart.h"
#include "../cluster/carplay_cluster.h"
#include "../../common/iap2/route_guidance.h"
#include "../dsicarplay/dsicarplay_provider.h"
#include "../../common/async_log.h"
#include "../../common/iap2/iap2_carplay_control.h"
#include "../../common/iap2/iap2_application_profile.h"
#include "../airplay/clock.h"
#include "../session/lifetime.h"
#include <poll.h>
#include <string.h>
enum {
    WIRED_IAP2_ACK_TIMEOUT_MS = 10000,
    WIRED_IAP2_REJECTION_LOG_LIMIT = 8,
    WIRED_IAP2_DRAIN_POLL_MS = 10
};
static void activity_log(const struct cm_usb_iap2_application *a, const char *stage) {
    int saved = errno;
    cp_log_printf(
        "wired_iap2_activity stage=%s epoch=%llu deadline_ms=%llu ipc_received=%llu "
        "last_ipc_ms=%llu np_received=%llu last_np_ms=%llu np_rejected=%llu np_applied=%llu "
        "np_dsi_accepted=%llu np_dsi_failed=%llu now_ms=%llu tick_max_ms=%llu connected=%u "
        "subscribed=%u subscriptions_total=%u pending_token=%u pending_kind=%u dispatched=%u "
        "revisions=%llu,%llu,%llu\n",
        stage, (unsigned long long)a->epoch, (unsigned long long)a->deadline,
        (unsigned long long)a->ipc_received, (unsigned long long)a->last_ipc_ms,
        (unsigned long long)a->np_received, (unsigned long long)a->last_np_ms,
        (unsigned long long)a->np_rejected, (unsigned long long)a->np_applied,
        (unsigned long long)a->np_dsi_accepted, (unsigned long long)a->np_dsi_failed,
        (unsigned long long)a->diagnostic_now, (unsigned long long)a->diagnostic_tick_max_ms,
        a->connected, a->scheduler.subscriptions, IAP2_CARPLAY_SUBSCRIPTION_COUNT, a->pending_token,
        a->scheduler.pending, a->dispatched,
        (unsigned long long)a->app.now_playing.revisions[IAP2_NP_TRACK],
        (unsigned long long)a->app.now_playing.revisions[IAP2_NP_PLAYBACK],
        (unsigned long long)a->app.now_playing.revisions[IAP2_NP_POSITION]);
    errno = saved;
}
static int queue(struct cm_usb_iap2_application *a, unsigned session, const unsigned char *p,
                 unsigned n, uint64_t now) {
    if (a->pending_token || a->next_token == UINT32_MAX) {
        return -1;
    }
    unsigned token = a->next_token + 1u;
    int rc = cua_send(a->fd, session == IAP2_LINK_CONTROL_SESSION ? CUA_CONTROL : CUA_FILE, token,
                      session, p, n);
    if (rc >= 0) {
        a->outgoing.op = session == IAP2_LINK_CONTROL_SESSION ? CUA_CONTROL : CUA_FILE;
        a->outgoing.token = token;
        a->outgoing.session = session;
        a->outgoing.size = n;
        memcpy(a->outgoing.payload, p, n);
        a->dispatched = rc == 1;
        a->next_token = a->pending_token = token;
        a->deadline = now + WIRED_IAP2_ACK_TIMEOUT_MS;
        if (a->scheduler.pending == IAP2_SCHEDULE_SUBSCRIBE) {
            cp_log_printf(
                "wired_iap2_tx now_ms=%llu token=%u kind=%u session=%u id=0x%04x bytes=%u "
                "dispatched=%u\n",
                (unsigned long long)now, token, a->scheduler.pending, session,
                session == IAP2_LINK_CONTROL_SESSION && n >= IAP2_CONTROL_CSM_HEADER_BYTES
                    ? iap2_core_read_u16(p + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET)
                    : 0,
                n, a->dispatched);
        }
    }
    return rc < 0 ? -1 : 1;
}
int cm_usb_iap2_application_start(struct cm_usb_iap2_application *a, int fd,
                                  struct dsicarplay_provider *provider, uint64_t now) {
    memset(a, 0, sizeof(*a));
    a->fd = fd;
    a->provider = provider;
    if (fd < 0 || !provider || !cua_configure(fd)) {
        return 0;
    }
    a->epoch = dsicarplay_phone_begin(provider);
    if (!a->epoch) {
        return 0;
    }
    dsicarplay_vehicle_warning_lease(provider, a->epoch, 0, now);
    a->artwork = carplay_coverart_start(provider);
    if (!a->artwork) {
        cm_usb_iap2_application_stop(a);
        return 0;
    }
    carplay_coverart_begin(a->artwork, a->epoch);
    a->cluster = carplay_cluster_start();
    if (!a->cluster) {
        cm_usb_iap2_application_stop(a);
        return 0;
    }
    carplay_cluster_begin(a->cluster);
    a->deadline = now + WIRED_IAP2_ACK_TIMEOUT_MS;
    static const unsigned stubs[] = {IAP2_MSG_POWER_SOURCE_UPDATE,
                                     IAP2_MSG_START_MEDIA_LIBRARY_INFORMATION,
                                     IAP2_MSG_STOP_MEDIA_LIBRARY_INFORMATION,
                                     IAP2_MSG_START_MEDIA_LIBRARY_UPDATES,
                                     IAP2_MSG_STOP_MEDIA_LIBRARY_UPDATES,
                                     IAP2_MSG_EA_SESSION_STATUS};
    for (unsigned i = 0; i < sizeof(stubs) / sizeof(stubs[0]); ++i) {
        cp_log_printf("wired_iap2=tx_stub id=0x%04x action=not_sent\n", stubs[i]);
    }
    cp_log_printf("wired_iap2=start epoch=%llu\n", (unsigned long long)a->epoch);
    return 1;
}
void cm_usb_iap2_application_stop(struct cm_usb_iap2_application *a) {
    if (!a->epoch) {
        return;
    }
    activity_log(a, "stop");
    dsicarplay_vehicle_warning_lease(a->provider, a->epoch, 0, a->diagnostic_now);
    cm_vehicle_session_reset(&a->vehicle);
    cp_log_printf("wired_iap2=stop epoch=%llu pending=%u\n", (unsigned long long)a->epoch,
                  a->pending_token);
    /* A disconnect may make Stop impossible; revoke the publication epoch first. */
    dsicarplay_phone_end(a->provider);
    iap2_scheduler_finish(&a->scheduler);
    uint64_t drain_deadline = airplay_clock_now_ms() + CP_SESSION_TEARDOWN_DRAIN_MS;
    while (a->connected && !a->scheduler.stop_done) {
        uint64_t now = airplay_clock_now_ms();
        if (!now || now >= drain_deadline || !cm_usb_iap2_application_tick(a, now)) {
            break;
        }
        if (!a->scheduler.stop_done) {
            struct pollfd wait = {a->fd, POLLIN, 0};
            if (a->pending_token && !a->dispatched) {
                wait.events |= POLLOUT;
            }
            if (poll(&wait, 1, WIRED_IAP2_DRAIN_POLL_MS) < 0 && errno != EINTR) {
                break;
            }
        }
    }
    cp_log_printf("wired_iap2=drained stops_complete=%u subscriptions=%u\n", a->scheduler.stop_done,
                  a->scheduler.subscriptions);
    carplay_coverart_reset(a->artwork);
    carplay_coverart_stop(a->artwork);
    carplay_cluster_reset(a->cluster, "disconnect");
    carplay_cluster_stop(a->cluster);
    memset(a, 0, sizeof(*a));
    a->fd = -1;
}
static int publish_now_playing(void *context, const struct iap2_now_playing_state *state) {
    struct cm_usb_iap2_application *a = context;
    return dsicarplay_now_playing_update(a->provider, a->epoch, state);
}
static int publish_phone(void *context, const struct iap2_phone_state *state,
                         enum iap2_phone_family family) {
    struct cm_usb_iap2_application *a = context;
    carplay_cluster_update_phone(a->cluster, state);
    return dsicarplay_phone_update(a->provider, a->epoch, state, family);
}
static void publish_route_guidance(void *context, unsigned id, const unsigned char *message,
                                   size_t size) {
    struct cm_usb_iap2_application *a = context;
    carplay_cluster_receive_route(a->cluster, id, message, size, a->diagnostic_now);
}
static void publish_phone_lists(void *context, const unsigned char *p, size_t n) {
    struct cm_usb_iap2_application *a = context;
    carplay_cluster_receive_lists(a->cluster, p, n);
}

static int receive(struct cm_usb_iap2_application *a, const struct cua_message *m) {
    if (m->op == CUA_READY) {
        if (!a->hello || a->connected || m->token || m->size != sizeof(struct cua_capabilities) ||
            m->session >= IAP2_LINK_SESSION_COUNT || m->session == IAP2_LINK_CONTROL_SESSION) {
            return 0;
        }
        cp_log_printf("wired_iap2=ready file_session=%u\n", m->session);
        a->connected = 1;
        a->file_session = m->session;
        struct cua_capabilities capabilities;
        memcpy(&capabilities, m->payload, sizeof(capabilities));
        if ((capabilities.status_fields & ~IAP2_VEHICLE_ALL) ||
            (capabilities.location_fields & ~IAP2_LOCATION_ALL)) {
            return 0;
        }
        cm_vehicle_session_begin(&a->vehicle, a->epoch, capabilities.status_fields,
                                 capabilities.location_fields, a->diagnostic_now);
        return 1;
    }
    if (!a->connected) {
        return 0;
    }
    if (m->op == CUA_SENT) {
        if (m->size || m->session || !a->pending_token || !a->dispatched ||
            m->token != a->pending_token) {
            return 0;
        }
        iap2_scheduler_complete(&a->scheduler);
        a->pending_token = 0;
        return 1;
    }
    if (a->scheduler.finishing) {
        return m->token == 0;
    }
    if (m->token) {
        return 0;
    }
    if (m->op == CUA_FILE) {
        if (!a->file_session || m->session != a->file_session) {
            return 0;
        }
        carplay_coverart_data(a->artwork, m->session, m->payload, m->size);
        return 1;
    }
    if (m->op != CUA_CONTROL || m->session != IAP2_LINK_CONTROL_SESSION ||
        m->size < IAP2_CONTROL_CSM_HEADER_BYTES ||
        memcmp(m->payload, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES) ||
        iap2_core_read_u16(m->payload + IAP2_CONTROL_CSM_LENGTH_OFFSET) != m->size) {
        return 0;
    }
    unsigned id = iap2_core_read_u16(m->payload + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
    int vehicle =
        cm_vehicle_session_receive(&a->vehicle, id, m->payload + IAP2_CONTROL_CSM_HEADER_BYTES,
                                   m->size - IAP2_CONTROL_CSM_HEADER_BYTES);
    if (vehicle) {
        /* A rejected request has already revoked that subscription. Preserve
         * the connection and never retain a broader old request. */
        unsigned queued_id =
            a->outgoing.size >= IAP2_CONTROL_CSM_HEADER_BYTES
                ? iap2_core_read_u16(a->outgoing.payload + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET)
                : 0;
        if (iap2_app_vehicle_reply_superseded(id, queued_id) &&
            a->scheduler.pending == IAP2_SCHEDULE_VEHICLE && !a->dispatched) {
            iap2_scheduler_cancel_vehicle(&a->scheduler);
            a->pending_token = 0;
            memset(&a->outgoing, 0, sizeof(a->outgoing));
        }
        return 1;
    }
    /* The worker forwards control messages only after Identify/MFi success. */
    const struct iap2_app_sinks sinks = {a, publish_now_playing, publish_phone,
                                         publish_route_guidance, publish_phone_lists};
    if (id == IAP2_MSG_NOW_PLAYING_UPDATE) {
        ++a->np_received;
        a->last_np_ms = a->diagnostic_now;
    }
    struct iap2_app_result routed = iap2_app_route(&a->app, &sinks, 1, m->payload, m->size);
    switch (routed.kind) {
    case IAP2_APP_NOW_PLAYING:
        if (routed.status == IAP2_APP_REJECTED) {
            ++a->np_rejected;
            if (a->np_rejected <= WIRED_IAP2_REJECTION_LOG_LIMIT) {
                cp_log_printf("wired_iap2=now_playing_rejected now_ms=%llu bytes=%u count=%llu\n",
                              (unsigned long long)a->diagnostic_now, m->size,
                              (unsigned long long)a->np_rejected);
            }
            return 1;
        }
        ++a->np_applied;
        if (routed.status == IAP2_APP_APPLIED) {
            ++a->np_dsi_accepted;
            return 1;
        }
        ++a->np_dsi_failed;
        activity_log(a, "dsi_rejected");
        return 0;
    case IAP2_APP_PHONE:
        if (routed.status == IAP2_APP_REJECTED) {
            if (++a->rejected <= WIRED_IAP2_REJECTION_LOG_LIMIT) {
                cp_log_printf("wired_iap2=phone_rejected id=0x%04x\n", id);
            }
            return 1;
        }
        return routed.status == IAP2_APP_APPLIED;
    case IAP2_APP_PHONE_LISTS:
    case IAP2_APP_ROUTE_GUIDANCE:
        return 1;
    case IAP2_APP_STUB:
        /* Explicit receive-only placeholders. No fake location, library contents,
         * EA status or application-success reply is generated. The link ACK only
         * confirms transport delivery, not implementation of these operations. */
        if (routed.first) {
            cp_log_printf("wired_iap2=stub id=0x%04x bytes=%u action=ignored\n", id,
                          m->size - IAP2_CONTROL_CSM_HEADER_BYTES);
        }
        return 1;
    case IAP2_APP_UNHANDLED:
        break;
    }
    if (++a->rejected <= WIRED_IAP2_REJECTION_LOG_LIMIT) {
        cp_log_printf("wired_iap2=unsupported id=0x%04x action=ignored\n", id);
    }
    return 1;
}
int cm_usb_iap2_application_busy(const struct cm_usb_iap2_application *a, uint64_t now) {
    (void)now;
    return a->pending_token != 0;
}
static int vehicle_tick(struct cm_usb_iap2_application *a, uint64_t now,
                        struct iap2_schedule_message *output) {
    if (!a->connected || a->scheduler.finishing) {
        return 1;
    }
    struct cm_vehicle_measurements measurements = {0};
    (void)dsicarplay_vehicle_snapshot(a->provider, &measurements, NULL);
    int rc = output ? cm_vehicle_session_tick(&a->vehicle, a->epoch, &measurements, now,
                                              iap2_schedule_copy, output)
                    : cm_vehicle_session_observe(&a->vehicle, a->epoch, &measurements, now);
    dsicarplay_vehicle_warning_lease(a->provider, a->epoch, a->vehicle.status_requested, now);
    return rc >= 0;
}
static int schedule_artwork(void *context, struct iap2_schedule_message *m) {
    struct cm_usb_iap2_application *a = context;
    if (!a->file_session || !carplay_coverart_reply(a->artwork, &m->session, m->data)) {
        return 0;
    }
    if (m->session != a->file_session) {
        return -1;
    }
    m->size = IAP2_FILE_HEADER_BYTES;
    return 1;
}
static int schedule_phone(void *context, struct iap2_schedule_message *m) {
    struct cm_usb_iap2_application *a = context;
    m->size = carplay_cluster_phone_command(a->cluster, a->diagnostic_now, 1, m->data, m->capacity);
    return m->size != 0;
}
static int schedule_vehicle(void *context, struct iap2_schedule_message *m) {
    struct cm_usb_iap2_application *a = context;
    if (!vehicle_tick(a, a->diagnostic_now, m)) {
        return -1;
    }
    return m->size != 0;
}
int cm_usb_iap2_application_tick(struct cm_usb_iap2_application *a, uint64_t now) {
    if (!a->epoch) {
        return 0;
    }
    if (a->diagnostic_now && now >= a->diagnostic_now &&
        now - a->diagnostic_now > a->diagnostic_tick_max_ms) {
        a->diagnostic_tick_max_ms = now - a->diagnostic_now;
    }
    a->diagnostic_now = now;
    struct cm_vehicle_measurements navigation_measurements = {0};
    (void)dsicarplay_vehicle_snapshot(a->provider, &navigation_measurements, NULL);
    carplay_cluster_playback_park(a->cluster, navigation_measurements.park_valid &&
                                                  navigation_measurements.parked);
    if (!a->scheduler.finishing) {
        carplay_cluster_tick(a->cluster, now, &navigation_measurements.fix);
    }
    if (now >= a->diagnostic_report_at) {
        activity_log(a, "periodic");
        a->diagnostic_report_at = now + CUA_DIAGNOSTIC_INTERVAL_MS;
    }
    if (!a->hello) {
        int rc = cua_send(a->fd, CUA_HELLO, 0, 0, NULL, 0);
        if (rc < 0) {
            return 0;
        }
        a->hello = rc == 1;
    }
    for (unsigned i = 0; i < CUA_SLOTS; ++i) {
        struct cua_message m;
        int rc = cua_receive(a->fd, &m);
        if (!rc) {
            break;
        }
        if (rc < 0) {
            cp_log_printf("wired_iap2_activity stage=ipc_receive_failed now_ms=%llu errno=%d\n",
                          (unsigned long long)now, errno);
            activity_log(a, "ipc_failure");
            return 0;
        }
        ++a->ipc_received;
        a->last_ipc_ms = now;
        if (!receive(a, &m)) {
            cp_log_printf("wired_iap2_activity stage=message_failed now_ms=%llu op=%u session=%u "
                          "token=%u bytes=%u\n",
                          (unsigned long long)now, m.op, m.session, m.token, m.size);
            activity_log(a, "message_failure");
            return 0;
        }
    }
    if ((!a->connected || a->pending_token) && now >= a->deadline) {
        activity_log(a, "deadline");
        return 0;
    }
    if (a->pending_token && !a->dispatched) {
        int rc = cua_send(a->fd, a->outgoing.op, a->outgoing.token, a->outgoing.session,
                          a->outgoing.payload, a->outgoing.size);
        if (rc < 0) {
            return 0;
        }
        a->dispatched = rc == 1;
    }
    if (!a->connected || a->pending_token) {
        if (!a->connected) {
            (void)carplay_cluster_phone_command(a->cluster, now, 0, NULL, 0);
        }
        return vehicle_tick(a, now, NULL);
    }
    unsigned char bytes[IAP2_CORE_CSM];
    struct iap2_schedule_message message = {bytes, sizeof(bytes), 0, 0};
    const struct iap2_schedule_sources sources = {a, schedule_artwork, NULL, schedule_phone,
                                                  schedule_vehicle};
    int rc = iap2_scheduler_next(&a->scheduler, &sources, &message);
    if (rc < 0) {
        return 0;
    }
    if (!rc) {
        return vehicle_tick(a, now, NULL);
    }
    return queue(a, message.session, message.data, (unsigned)message.size, now) >= 0 &&
           vehicle_tick(a, now, NULL);
}
