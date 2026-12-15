#ifndef CARPLAY_SESSION_STREAMS_H
#define CARPLAY_SESSION_STREAMS_H
#include "../airplay/plist.h"
#include "../airplay/setup.h"
#include <stdint.h>
struct cp_stream_selector {
    uint64_t type, id;
    unsigned id_present, id_valid, id_object;
    /* streamID: selects one Playback V2 control session of type 130. */
    uint64_t stream_id;
    unsigned stream_id_present, stream_id_valid;
    unsigned role_present;
    enum ap_setup_role role;
    int lane;
};
/* Selective TEARDOWN, shared by both transports: validate the entire batch
 * before closing. Select by type and optional ID/audioType; type alone requires
 * an unambiguous instance. lane returns -1 for unsupported type (461), -2 for
 * ambiguity (400). Supplied IDs must match a known identity (400). Deduplicate
 * resolved instances, not numeric types; already-closed instances are harmless.
 * lane -3 is a streamID that does not match the selector's type or session (400). */
struct cp_teardown_lanes {
    int (*lane)(void *, const struct cp_stream_selector *);
    uint64_t (*identity)(void *, int lane, uint64_t type, unsigned *known);
    unsigned (*close)(void *, int lane, uint64_t type);
};
unsigned cp_stream_teardown(const struct bp_view *, unsigned array, struct cp_stream_selector *,
                            unsigned capacity, const struct cp_teardown_lanes *, void *owner);
/* "teardown scope=streams reason=<reason> result=rejected status=<status>" */
void cp_teardown_rejected_log(unsigned status, const char *reason);
struct setup_stream {
    uint64_t type, id, format;
    /* Type130 key epoch remains independent of optional connection identity. */
    uint64_t seed;
    unsigned connection_id_present, data_port, control_port;
    unsigned audio_buffer_bytes;
    unsigned audio_lane_present, audio_lane;
};
enum cp_setup_flow { CP_SETUP_READY, CP_SETUP_WAIT, CP_SETUP_ERROR };
struct cp_setup_result {
    enum cp_setup_flow flow;
    unsigned status;
};
/* A deferred reply waits until every accepted audio stream has started; any
 * failure fails the whole reply and rolls back all accepted streams
 * (cp_session_stream_setup_complete). */
enum cp_setup_readiness { CP_SETUP_PREPARED, CP_SETUP_PENDING, CP_SETUP_FAILED };
int cp_setup_reply_root(struct bp_writer *, const unsigned *items, unsigned count);
/* Optional SETUP reply stream fields; type and dataPort are always written.
 * Each transport keeps a fixed per-type field set (stock wired PCM echoes no
 * connection ID). Keys follow this order: controlPort, streamID,
 * streamConnectionID. */
enum {
    CP_SETUP_REPLY_CONTROL_PORT = 1u,
    CP_SETUP_REPLY_STREAM_ID = 2u,
    /* streamConnectionID always, or only when the request supplied one. */
    CP_SETUP_REPLY_CONNECTION_ID = 4u,
    CP_SETUP_REPLY_CONNECTION_ID_PRESENT = 8u,
    CP_SETUP_REPLY_BUFFERED = 16u
};
/* stream_id is written with CP_SETUP_REPLY_STREAM_ID. Returns the object or -1. */
int cp_setup_reply_item(struct bp_writer *, const struct setup_stream *, unsigned fields,
                        uint64_t stream_id);
/* A control-only stream (Playback V2): {type, streamID}, no dataPort. */
int cp_setup_reply_control_item(struct bp_writer *, uint64_t type, uint64_t stream_id);

/* Local bounds, not protocol limits: the largest accepted batch of any
 * transport and the largest encoded reply. */
enum { CP_SETUP_PENDING_STREAMS = 8 };
#define CP_SETUP_REPLY_BYTES BP_MAX_BYTES
/* The accepted batch of one SETUP, shared by USB and WLAN: entry types and
 * identities in reply order, and the reply serialized at acceptance. */
struct cp_setup_pending {
    unsigned active, count;
    unsigned audio_lanes[CP_SETUP_PENDING_STREAMS];
    uint64_t generations[CP_SETUP_PENDING_STREAMS];
    uint64_t types[CP_SETUP_PENDING_STREAMS], ids[CP_SETUP_PENDING_STREAMS];
    /* Playback V2 streamID, settings streamID 2, or 0 for other transport streams. */
    uint64_t control_ids[CP_SETUP_PENDING_STREAMS];
    size_t reply_size;
    unsigned char reply[CP_SETUP_REPLY_BYTES];
};
void cp_setup_pending_clear(struct cp_setup_pending *);

/* Identities exposed within one key epoch are never reused, including after
 * failed allocation (crypto nonce ownership). Local capacity, not a protocol
 * limit. */
enum { CP_STREAM_EPOCH_IDS = 32 };
struct cp_stream_ids {
    unsigned count;
    uint64_t id[CP_STREAM_EPOCH_IDS];
};
int cp_stream_ids_used(const struct cp_stream_ids *, uint64_t);
/* 0 when the table is full; the caller checks reuse first. */
int cp_stream_ids_reserve(struct cp_stream_ids *, uint64_t);
void cp_stream_ids_clear(struct cp_stream_ids *);

/* Playback V2 control sessions: session-owned, stream 130 without a data
 * socket, owned by a session-issued StreamID. Optional clientUUID hints
 * retain duplicate detection when supplied. Local capacity and issue bound, not
 * protocol limits. */
enum { CP_PLAYBACK_STREAMS = 4, CP_PLAYBACK_ISSUE_LIMIT = 64 };
/* First streamID issued: a local namespace kept above the iAP2 tunnel's
 * RX_DATA_STREAM_ID and settings streamID 2 (as in DiPlay). IDs are never reused
 * within a session, so a stale ID is distinguishable from a foreign one. */
#define CP_PLAYBACK_FIRST_STREAM_ID 3u
struct cp_playback_stream {
    unsigned active;
    uint64_t stream_id;
    /* Optional NUL-terminated clientUUID; empty when omitted. */
    char instance[RX_UUID_TEXT_BYTES + 1];
};
struct cp_playback {
    /* videoPlayback echoed in the session SETUP enabledFeatures. */
    unsigned negotiated;
    /* Latest permission and value actually written to this event connection. */
    unsigned allowed, permission_sent, permission_value, permission_queued;
    unsigned issued;
    struct cp_playback_stream stream[CP_PLAYBACK_STREAMS];
};
void cp_playback_reset(struct cp_playback *);
/* Opens a control session for a Playback V2 descriptor: 200 with *stream_id,
 * 400 for an invalid descriptor, 455 for an active clientUUID, 461 for a
 * dedicated socket request, 503 when the table or the issue bound is exhausted. */
unsigned cp_playback_open(struct cp_playback *, const struct ap_setup_descriptor *,
                          uint64_t *stream_id);
/* The slot of an active streamID; -1 issued and closed; -2 never issued. */
int cp_playback_find(const struct cp_playback *, uint64_t stream_id);
/* 1 when it was active. */
unsigned cp_playback_close(struct cp_playback *, uint64_t stream_id);
#endif
