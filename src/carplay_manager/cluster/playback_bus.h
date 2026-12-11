#ifndef CARPLAY_PLAYBACK_BUS_H
#define CARPLAY_PLAYBACK_BUS_H
#include "cluster_bus.h"
#include "../session/command.h"
#include "../../common/carplay_playback_protocol.h"
struct playback_bus {
    struct cluster_bus *bus;
    uint64_t scope, serial, pending, key, stream, deadline, heartbeat;
    uint64_t pending_stream;
    unsigned operation;
    unsigned connection, ready, allowed, opening, status, done, failed;
};
void playback_bus_init(struct playback_bus *, struct cluster_bus *);
void playback_bus_reset(struct playback_bus *);
void playback_bus_tick(struct playback_bus *, uint64_t now);
void playback_bus_park(struct playback_bus *, int allowed);
unsigned playback_bus_poll(struct playback_bus *, uint64_t key, uint64_t now);
unsigned playback_bus_command(struct playback_bus *, uint64_t key, uint64_t stream,
                              const struct cp_playback_command *, uint64_t now);
#endif
