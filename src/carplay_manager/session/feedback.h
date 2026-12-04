#ifndef CARPLAY_SESSION_FEEDBACK_H
#define CARPLAY_SESSION_FEEDBACK_H
#include "../profile/audio_feedback.h"
#include "audio.h"
#include "../../common/airplay/stream.h"
typedef int (*cp_feedback_entry_fn)(void *, unsigned, struct carplay_audio_feedback *);
/* The callback owns eligibility and identity/timeline policy; serialization and
 * enumeration happen once. count is published even if encoding fails, retaining
 * the caller's empty versus invalid-body response policy. */
/* One eligibility rule for both transports (user-approved alignment to WLAN,
 * 2026-11-08): only output lanes that have started and report no stream error
 * are listed; input (duplex) lanes are excluded. */
static inline int cp_feedback_eligible(int input, int started, unsigned error) {
    return !input && started && !error;
}
/* The /feedback entry of one audio lane, both transports; the buffered media
 * stream is never anchored. */
static inline int cp_audio_feedback_entry(const struct cp_audio_lane *l,
                                          struct carplay_audio_feedback *entry) {
    const struct wai_statistics *stats = &l->state.stats;
    if (!cp_feedback_eligible(l->input, l->state.active && l->state.started, stats->error)) {
        return 0;
    }
    *entry =
        (struct carplay_audio_feedback){(unsigned)l->type,
                                        stats->sample_rate,
                                        l->type != RX_STREAM_MAIN_HIGH_AUDIO && stats->anchored,
                                        l->id,
                                        stats->play_at,
                                        stats->origin,
                                        l->connection_id_present};
    return 1;
}
int cp_feedback_build(struct bp_writer *, const struct airplay_clock *, uint64_t ns, unsigned lanes,
                      cp_feedback_entry_fn, void *, unsigned *count);
#endif
