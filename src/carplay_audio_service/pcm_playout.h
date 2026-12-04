#ifndef CARPLAY_PCM_PLAYOUT_H
#define CARPLAY_PCM_PLAYOUT_H
#include "pcm_output.h"
#include "../common/wireless_audio/audio_ipc.h"
struct pcm_slot {
    struct wac_packet packet;
    unsigned char bytes[WAC_PCM_MAX_BYTES];
};
/* Shared decoded-PCM queue for wired LPCM and wireless AAC/Opus output. */
struct pcm_playout {
    struct pcm_slot slots[WAI_PCM_SLOTS];
    struct pcm_output output;
    unsigned head, count, started, anchored, rate, recovering;
    uint32_t origin, expected;
    uint64_t first, now, play_at, progress, last_bytes, samples, gap_samples;
    uint64_t recovery_started_ms, recovery_duration_ms;
    int error;
};
int pcm_playout_enqueue(void *, const unsigned char *, size_t, const struct wac_packet *);
int pcm_playout_tick(struct pcm_playout *, uint64_t now, uint64_t generation);
/* Discard queued PCM and the prepared driver backlog; timeline restarts. */
int pcm_playout_reset(struct pcm_playout *);
/* Discard queued PCM only, for output that has not been prepared yet. */
void pcm_playout_discard(struct pcm_playout *);
#endif
