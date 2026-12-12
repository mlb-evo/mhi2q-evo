#include "carplay_cluster.h"
#include "cluster_bus.h"
#include "playback_bus.h"
#include "../airplay/http.h"
#include "../route_guidance/carplay_rgd.h"
#include "../telephony/carplay_phone.h"
#include <stdlib.h>
struct carplay_cluster {
    struct cluster_bus bus;
    struct carplay_rgd *route;
    struct carplay_phone *phone;
    struct playback_bus playback;
};
static void publish_snapshot(void *context, unsigned type, const char *text, size_t n) {
    struct carplay_cluster *c = context;
    (void)cluster_bus_publish(&c->bus, type, text, n);
}
/* Text RGI and the binary guidance scene are sticky; liveness is a signal. */
static void publish_route(void *context, unsigned type, const void *payload, size_t n) {
    struct carplay_cluster *c = context;
    if (type == CPHB_EVT_GUIDANCE_ALIVE) {
        (void)cluster_bus_signal(&c->bus, type, payload, n);
    } else {
        (void)cluster_bus_publish(&c->bus, type, payload, n);
    }
}
struct carplay_cluster *carplay_cluster_start(void) {
    struct carplay_cluster *c = calloc(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    if (!cluster_bus_init(&c->bus)) {
        free(c);
        return NULL;
    }
    c->route = carplay_rgd_start(publish_route, c);
    playback_bus_init(&c->playback, &c->bus);
    c->phone = carplay_phone_start(publish_snapshot, c);
    if (!c->route || !c->phone) {
        carplay_cluster_stop(c);
        return NULL;
    }
    return c;
}
void carplay_cluster_stop(struct carplay_cluster *c) {
    if (!c) {
        return;
    }
    playback_bus_reset(&c->playback);
    carplay_rgd_stop(c->route);
    carplay_phone_stop(c->phone);
    cluster_bus_close(&c->bus);
    free(c);
}
void carplay_cluster_begin(struct carplay_cluster *c) {
    if (!c) {
        return;
    }
    playback_bus_reset(&c->playback);
    cluster_bus_session_reset(&c->bus);
    carplay_phone_reset(c->phone);
    carplay_rgd_begin(c->route);
}
void carplay_cluster_reset(struct carplay_cluster *c, const char *reason) {
    if (!c) {
        return;
    }
    playback_bus_reset(&c->playback);
    cluster_bus_phone_clear_commands(&c->bus);
    carplay_phone_reset(c->phone);
    carplay_rgd_reset(c->route, reason);
    cluster_bus_flush(&c->bus);
    cluster_bus_session_reset(&c->bus);
}
void carplay_cluster_receive_route(struct carplay_cluster *c, unsigned id, const unsigned char *m,
                                   size_t n, uint64_t now) {
    if (c) {
        carplay_rgd_receive(c->route, id, m, n, now);
    }
}
void carplay_cluster_update_phone(struct carplay_cluster *c, const struct iap2_phone_state *state) {
    if (c) {
        carplay_phone_update(c->phone, state);
    }
}
void carplay_cluster_receive_lists(struct carplay_cluster *c, const unsigned char *p, size_t n) {
    if (c) {
        carplay_phone_receive_lists(c->phone, p, n);
    }
}
size_t carplay_cluster_phone_command(struct carplay_cluster *c, uint64_t now, int admitted,
                                     unsigned char *out, size_t cap) {
    unsigned char command[CPHB_PHONE_COMMAND_BYTES];
    if (!c) {
        return 0;
    }
    if (!admitted) {
        cluster_bus_phone_clear_commands(&c->bus);
        return 0;
    }
    while (cluster_bus_phone_command(&c->bus, now, command)) {
        size_t n = carplay_phone_command(command, sizeof(command), out, cap);
        if (n) {
            return n;
        }
    }
    return 0;
}
void carplay_cluster_tick(struct carplay_cluster *c, uint64_t now, const struct cp_nav_fix *fix) {
    if (!c) {
        return;
    }
    carplay_rgd_tick(c->route, now, fix);
    cluster_bus_tick(&c->bus, now);
    playback_bus_tick(&c->playback, now);
}
int carplay_cluster_playback_allowed(const struct carplay_cluster *c) {
    return c && playback_bus_allowed(&c->playback);
}
void carplay_cluster_playback_park(struct carplay_cluster *c, int allowed) {
    if (c) {
        playback_bus_park(&c->playback, allowed);
    }
}
unsigned carplay_cluster_playback(struct carplay_cluster *c, uint64_t key, uint64_t stream,
                                  const struct cp_playback_command *command, uint64_t now) {
    return c ? playback_bus_command(&c->playback, key, stream, command, now)
             : AP_HTTP_RESPONSE_UNAVAILABLE;
}
unsigned carplay_cluster_playback_poll(struct carplay_cluster *c, uint64_t key, uint64_t now) {
    return c ? playback_bus_poll(&c->playback, key, now) : AP_HTTP_RESPONSE_UNAVAILABLE;
}
size_t carplay_cluster_playback_event(struct carplay_cluster *c, const unsigned char **body,
                                      uint64_t *stream) {
    return c ? playback_bus_take_event(&c->playback, body, stream) : 0;
}
size_t carplay_cluster_playback_reply(struct carplay_cluster *c, uint64_t key,
                                      const unsigned char **body, uint64_t *stream) {
    return c ? playback_bus_take_reply(&c->playback, key, body, stream) : 0;
}
void carplay_cluster_playback_close(struct carplay_cluster *c, uint64_t stream) {
    if (c &&
        (stream == 0 || c->playback.stream == stream ||
         (c->playback.pending && !c->playback.opening && c->playback.pending_stream == stream))) {
        playback_bus_reset(&c->playback);
        cluster_bus_flush(&c->bus);
        cluster_bus_session_reset(&c->bus);
    }
}
