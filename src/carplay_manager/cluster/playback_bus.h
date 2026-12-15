#ifndef CARPLAY_PLAYBACK_BUS_H
#define CARPLAY_PLAYBACK_BUS_H
#include "cluster_bus.h"
#include "../session/command.h"
#include "../../common/carplay_playback_protocol.h"
#include "../airplay/playback_reply.h"
enum { PLAYBACK_EVENT_QUEUE = 4 };
struct playback_bus {
    struct cluster_bus *bus;
    uint64_t scope, serial, pending, key, stream, deadline, heartbeat;
    uint64_t pending_stream, item_serial;
    unsigned events[PLAYBACK_EVENT_QUEUE], event_count, terminal;
    struct iphone_relay *relay;
    uint64_t relay_seek, relay_deadline;
    struct ap_playback_reply seek_response;
    size_t seek_size, info_size;
    unsigned char seek_body[AP_PLAYBACK_REPLY_BYTES], info_body[AP_PLAYBACK_REPLY_BYTES];
    unsigned char event_body[CPP_URL_LIMIT + AP_PLAYBACK_REPLY_BYTES];
    unsigned operation;
    unsigned connection, ready, allowed, opening, status, done, failed;
    struct ap_playback_reply response;
    struct ap_playback_scalar uuid, pending_uuid;
    struct ap_playback_state state;
    unsigned char reply[AP_PLAYBACK_REPLY_BYTES];
    size_t reply_size;
    uint64_t reply_stream;
};
size_t playback_bus_take_event(struct playback_bus *, const unsigned char **, uint64_t *stream);
void playback_bus_init(struct playback_bus *, struct cluster_bus *);
void playback_bus_reset(struct playback_bus *);
void playback_bus_tick(struct playback_bus *, uint64_t now);
int playback_bus_allowed(const struct playback_bus *);
void playback_bus_park(struct playback_bus *, int allowed);
unsigned playback_bus_poll(struct playback_bus *, uint64_t key, uint64_t now);
/* Consumed once after successful poll, before accepting another command.
 * Borrowed output stays valid until the next command/reset. */
size_t playback_bus_take_reply(struct playback_bus *, uint64_t key, const unsigned char **,
                               uint64_t *stream);
unsigned playback_bus_command(struct playback_bus *, uint64_t key, uint64_t stream,
                              const struct cp_playback_command *, uint64_t now);
#endif
