#ifndef CARPLAY_AUDIO_FEEDBACK_H
#define CARPLAY_AUDIO_FEEDBACK_H
#include "../airplay/plist.h"
#include "../airplay/clock.h"
/* Pinned xcertplay AirPlaySession / CarPlayMediaEngine feedback contract. */
#define WFB_PATH "/feedback"
#define WFB_STREAMS "streams"
#define WFB_TYPE "type"
#define WFB_SAMPLE_RATE "sampleRate"
#define WFB_CONNECTION_ID "streamConnectionID"
#define WFB_TIMESTAMP "timestamp"
#define WFB_RAW_NS "timestampRawNs"
#define WFB_SAMPLE_TIME "sampleTime"
/* Software receive/playout timeline, not a measured DAC presentation clock. */
struct carplay_audio_feedback {
    unsigned type, sample_rate, anchored;
    uint64_t id, play_at;
    uint32_t origin;
    unsigned connection_id_present;
};
static inline int carplay_audio_feedback_entry(struct bp_writer *w,
                                               const struct carplay_audio_feedback *s,
                                               const struct airplay_clock *clock, uint64_t ns) {
    unsigned keys[6], values[6], fields = 2;
    keys[0] = (unsigned)bp_text(w, WFB_TYPE);
    values[0] = (unsigned)bp_int(w, s->type);
    keys[1] = (unsigned)bp_text(w, WFB_SAMPLE_RATE);
    values[1] = (unsigned)bp_int(w, s->sample_rate);
    if (s->anchored && ns && clock && clock->initialized) {
        uint64_t ms = ns / AP_TIME_NS_PER_MS;
        uint64_t elapsed = ms > s->play_at ? ms - s->play_at : 0;
        uint32_t sample = s->origin + (uint32_t)(elapsed * s->sample_rate / AP_TIME_MS_PER_SECOND);
        if (s->connection_id_present) {
            keys[fields] = (unsigned)bp_text(w, WFB_CONNECTION_ID);
            values[fields++] = (unsigned)bp_int(w, s->id);
        }
        keys[fields] = (unsigned)bp_text(w, WFB_TIMESTAMP);
        values[fields++] = (unsigned)bp_int(w, airplay_clock_ntp(clock, ns));
        keys[fields] = (unsigned)bp_text(w, WFB_RAW_NS);
        values[fields++] = (unsigned)bp_int(w, ns);
        keys[fields] = (unsigned)bp_text(w, WFB_SAMPLE_TIME);
        values[fields++] = (unsigned)bp_int(w, sample);
    }
    return bp_object(w, keys, values, fields);
}
#endif
