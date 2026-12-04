#ifndef WIRELESS_AUDIO_SESSION_H
#define WIRELESS_AUDIO_SESSION_H
#include "../common/wireless_audio/wireless_audio_codec.h"
#include "../common/wireless_audio/audio_ipc.h"
#include "../common/net/address.h"
#define WAS_SLOTS WAI_MEDIA_QUEUE_SLOTS
#define WAS_MEDIA_DELAY_MS 100u
#define WAS_DELAY_MS 40u
/* Speech decode lead covers the largest accepted driver buffer. */
#define WAS_SPEECH_LEAD_MS 200u
#define WAS_STALE_MS 100u
#define WAS_EARLY_REORDER_MS 100u
#define WAS_TIMELINE_AHEAD_MS 2000u
#define WAS_MS_PER_SECOND 1000u
/* Leave enough PCM lead for the 200 ms driver buffer, while allowing
 * reordered AAC to arrive before a gap becomes irreversible. */
#define WAS_MEDIA_GAP_LEAD_MS 200u
#define WAS_UDP_RECEIVE_BYTES (WAS_SLOTS * WAC_MAX_DATAGRAM)
#define WAS_RECEIVE_BUDGET WAS_SLOTS
/* Nonblocking sink: 1 consumes whole packet, 0 retries later, -1 fails.
 * No retention of borrowed bytes, no partial consumption. Playback adapters
 * must implement their own partial-write ownership behind this boundary. */
typedef int (*was_sink)(void *, const unsigned char *, size_t, const struct wac_packet *);
enum was_error { WAS_OK, WAS_ARGUMENT, WAS_SOCKET, WAS_CLOCK, WAS_TIMELINE, WAS_SINK, WAS_STALE };
struct was_slot {
    unsigned occupied;
    unsigned char pcm[WAC_MAX_DATAGRAM];
    struct wac_packet packet;
};
/* Metadata frozen before failure cleanup; no PCM, peer identity or key bytes. */
struct was_failure {
    unsigned queued, capacity, sink_slot, rate, anchored, playing;
    unsigned head_present, head_sequence, head_bytes, due_valid;
    uint32_t origin, expected, head_timestamp;
    uint64_t tick_at_ms, tick_gap_ms, due_ms, late_ms;
    int socket_errno;
};
const char *was_error_name(enum was_error);
struct was_session {
    struct wac_stream codec;
    struct was_slot slots[WAS_SLOTS];
    struct cp_ip_address peer;
    /* Plain PCM has sequence-based duplicate suppression, not authentication. */
    uint64_t pcm_highest, pcm_seen, pcm_format;
    uint32_t pcm_ssrc;
    unsigned pcm_source_seen;
    uint64_t received, received_bytes;
    enum wac_result (*open_packet)(struct was_session *, const unsigned char *, size_t,
                                   unsigned char *, size_t, struct wac_packet *);
    int fd;
    unsigned port, anchored, playing, queued, capacity, media_delay_ms;
    /* Slot index + 1 while the sink owns a retry/partial write; zero is idle. */
    unsigned sink_slot;
    uint32_t origin, expected;
    uint64_t now, play_at, accepted, delivered, dropped, auth_failures, replays, gap_samples;
    uint64_t authenticated, authenticated_bytes, queue_drops;
    int cleanup_errno;
    const char *operation;
    int socket_flags, nonblock_result, cloexec_result, receive_buffer_bytes;
    unsigned sequence_seen, sequence_highest;
    uint64_t sequence_skips, sequence_reordered, receive_budget_hits, tick_max_ms;
    enum was_error error;
    struct was_failure failure;
    was_sink sink;
    /* Discard sink-owned partial bytes and queued driver audio before dropping
     * session slots. Returns 1 on success; failure remains terminal. */
    int (*reset_sink)(void *);
    uint64_t due_ms, late_ms, late_max_ms, rebuffers, rebuffer_drops, receive_backpressure;
    uint64_t full_drops, timeline_drops, duplicate_drops;
    /* Set by an LPCM stale rebuffer: discard datagrams already waiting in the
     * socket until it reports empty, so the new anchor is a fresh arrival. */
    unsigned discard_backlog;
    /* Authenticated compressed packet duration in RTP-clock samples. */
    unsigned (*packet_samples)(void *, const unsigned char *, size_t);
    void *context;
};
/* Consumes bound UDP fd on every path. Fresh/closed objects only. This module
 * neither opens a QNX audio device nor promises playback to a phone. */
int was_init(struct was_session *, int fd, struct in_addr peer, const unsigned char shared[32],
             uint64_t id, uint64_t format, was_sink, void *, uint64_t now);
int was_init_key(struct was_session *, int fd, struct in_addr peer, const unsigned char key[32],
                 uint64_t format, was_sink, void *, uint64_t now);
/* Plain wired PCM, bound IPv4 or scoped IPv6 UDP. Same queue/sink/lifetime as
 * wireless; peer address is fixed and port/SSRC pin only on an admitted packet.
 * Socket ownership is consumed on every path, including invalid arguments.
 * Closing/reinitializing revokes all plaintext source/replay/queue state. */
int was_init_pcm(struct was_session *, int fd, const struct cp_ip_address *, uint64_t format,
                 was_sink, void *, uint64_t now);
/* At most WAS_RECEIVE_BUDGET datagrams and 16 sink calls. Caller ticks at <=10 ms intervals.
 * Queue is bounded; no raw audio is logged or written to disk. */
int was_set_media_latency(struct was_session *, unsigned latency_ms);
int was_tick(struct was_session *, uint64_t now);
void was_close(struct was_session *);
#endif
