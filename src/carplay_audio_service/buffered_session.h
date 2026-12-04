#ifndef CARPLAY_BUFFERED_SESSION_H
#define CARPLAY_BUFFERED_SESSION_H
#include "aac_decoder.h"
#include "pcm_output.h"
#include "../common/wireless_audio/audio_ipc.h"
struct bap_cookie_slot {
    uint64_t id;
    unsigned used, bytes;
    unsigned char data[BAP_COOKIE_BYTES];
};
struct buffered_session {
    int listener, fd, error;
    struct cp_ip_address peer;
    unsigned packet_format;
    unsigned running, anchored, cookie_ready, expected_valid, output_started;
    unsigned head, used, pending_bytes, pending_samples, pending_record_bytes;
    unsigned discard_bytes, segment_count, segment_index;
    struct {
        unsigned start, count;
    } segment[BAP_FLUSH_SLOTS + 1u];
    uint64_t progress_ms, last_driver_bytes;
    int64_t anchor_sample, expected_sample, pending_sample, first_sample;
    uint64_t anchor_ms, authenticated, auth_failures, decoded_samples, delivered;
    uint64_t request_id;
    /* Diagnostics only: TCP arrival, the last authenticated record and a head
     * record waiting for its due time. */
    uint64_t received_bytes, last_receive_ms, head_due_ms;
    int64_t last_sample, head_sample;
    uint32_t last_sequence;
    unsigned head_waiting, failure_logs;
    /* The sender closed its TCP connection; no further connection is accepted. */
    unsigned peer_closed;
    /* RTP lanes: the last record's sequence number, extended past 24 bits. */
    int64_t sequence;
    unsigned sequence_valid;
    unsigned flush_count;
    struct bap_command flush[BAP_FLUSH_SLOTS];
    struct bap_cookie_slot cookies[BAP_COOKIE_SLOTS];
    unsigned char key[WAI_KEY_BYTES];
    unsigned char *ring;
    unsigned char record[BAP_RECORD_BYTES], plain[BAP_RECORD_BYTES];
    unsigned char pcm[WAC_PCM_MAX_BYTES];
    struct aac_decoder decoder;
    struct pcm_output output;
};
/* All calls owned by the audio-service loop. No runtime-config switches. */
int buffered_session_open(struct buffered_session *, const struct wai_buffered_configuration *);
int buffered_session_start(struct buffered_session *);
int buffered_session_command(struct buffered_session *, const struct bap_command *);
int buffered_session_tick(struct buffered_session *, uint64_t now);
void buffered_session_close(struct buffered_session *);
#endif
