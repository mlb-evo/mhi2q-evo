#ifndef CM_CLUSTER_BUS_H
#define CM_CLUSTER_BUS_H
/*
 * Non-blocking CPHB client for route/phone snapshots and bounded phone commands.
 * Single-threaded; driven from the owning transport loop. The newest snapshot per family
 * is sticky: it is replayed on every (re)connect and on CMD_SYNC_REQ. Each
 * snapshot is complete, so a stalled connection is dropped instead of
 * buffering unbounded history.
 */
#include "../../common/carplay_bus_protocol.h"
#include "../../common/carplay_playback_protocol.h"
#include <stddef.h>
#include <stdint.h>

/* Client policy (not protocol): reconnect pacing and queued-byte bound. */
#define CLUSTER_BUS_SNAPSHOT_COUNT 4u
#define CLUSTER_BUS_RETRY_MS 1000u
#define CLUSTER_BUS_QUEUE_BYTES (256u * 1024u)

struct cluster_bus {
    int fd, connected;
    uint64_t retry_at;
    uint32_t sequence;
    unsigned char *queue;
    size_t queued, sent;
    unsigned char header[CPHB_HEADER_BYTES];
    size_t header_used;
    uint32_t skip;
    unsigned char *sticky[CLUSTER_BUS_SNAPSHOT_COUNT];
    size_t sticky_n[CLUSTER_BUS_SNAPSHOT_COUNT];
    unsigned command_type, command_used;
    unsigned char command[CPP_REPLY_BYTES];
    void *playback_context;
    void (*playback_reply)(void *, const unsigned char *);
    void (*playback_event)(void *, const unsigned char *);
    unsigned char phone_commands[CPHB_PHONE_QUEUE_LIMIT][CPHB_PHONE_COMMAND_BYTES];
    uint64_t phone_command_at[CPHB_PHONE_QUEUE_LIMIT];
    unsigned phone_command_count;
    unsigned connects, drops;
    /* Test seam: defaults to the CPHB localhost port. */
    unsigned port;
};

int cluster_bus_init(struct cluster_bus *);
int cluster_bus_phone_command(struct cluster_bus *, uint64_t now, unsigned char *);
void cluster_bus_session_reset(struct cluster_bus *);
void cluster_bus_phone_clear_commands(struct cluster_bus *);
void cluster_bus_close(struct cluster_bus *);
/* Copies a snapshot payload (text, or binary for the guidance scene);
 * replaces the sticky snapshot and queues it when connected. Returns 0 only
 * when the payload cannot be stored. */
int cluster_bus_publish(struct cluster_bus *, unsigned type, const void *payload, size_t n);
/* Queues a non-sticky binary signal (guidance liveness) when connected. Never
 * replayed: a lost signal is superseded by the next one or by a snapshot. */
int cluster_bus_signal(struct cluster_bus *, unsigned type, const void *payload, size_t n);
/* Connect, read commands and flush queued frames without blocking. */
void cluster_bus_tick(struct cluster_bus *, uint64_t now_ms);
/* Best-effort non-blocking write of whatever is queued (teardown). */
void cluster_bus_flush(struct cluster_bus *);
#endif
