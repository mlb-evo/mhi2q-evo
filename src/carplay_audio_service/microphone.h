#ifndef CARPLAY_MICROPHONE_H
#define CARPLAY_MICROPHONE_H
#include "../common/wireless_audio/microphone_protocol.h"
#include "../common/wireless_audio/audio_ipc.h"
#include <sys/asoundlib.h>
#include <opus.h>
#include <netinet/in.h>
/* Fixed recovery policy for the sole supported capture implementation. */
#define MICROPHONE_RECOVERIES_MAX 3u
struct microphone {
    snd_pcm_t *pcm;
    OpusEncoder *encoder;
    struct wam_packetizer packetizer;
    int fd, error;
    struct sockaddr_storage peer;
    socklen_t peer_bytes;
    unsigned filled, active, plain_pcm, rate, frame_bytes, recovering, recovery_streak;
    unsigned char frame[WAM_FRAME_BYTES];
    uint64_t progress, next_packet, samples, packets, bytes, drops;
    uint64_t recoveries, skipped_frames, discarded_partial_bytes, recovery_deadline;
    uint64_t read_max_ms, reset_max_ms, last_status_ms, last_report_ms;
    unsigned status_sampled;
    int status_result, capture_state, capture_count, capture_free;
};
/* UDP socket/encoder are prepared before the HMI grant; capture opens only at START. */
int microphone_open(struct microphone *, const struct wai_configuration *);
int microphone_open_pcm(struct microphone *, const struct wai_pcm_configuration *, int data_fd);
int microphone_start(struct microphone *, uint64_t);
int microphone_tick(struct microphone *, uint64_t);
void microphone_close(struct microphone *);
void microphone_pause(struct microphone *);
void microphone_snapshot(const struct microphone *, uint64_t now, const char *stage);
#endif
