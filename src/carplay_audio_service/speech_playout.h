#ifndef CARPLAY_SPEECH_PLAYOUT_H
#define CARPLAY_SPEECH_PLAYOUT_H
#include "pcm_playout.h"
#include <opus.h>
/* Internal recovery policy, not negotiated protocol values. */
#define SPEECH_PLC_MAX_MS 100u
#define SPEECH_PLC_UNIT_MS 20u
struct speech_state {
    OpusDecoder *decoder;
    struct pcm_playout playout;
    unsigned clock_rate, anchored;
    uint32_t expected;
    uint64_t samples, concealed_samples, discontinuities;
};
unsigned speech_packet_samples(void *, const unsigned char *, size_t);
int speech_sink(void *, const unsigned char *, size_t, const struct wac_packet *);
int speech_reset(void *);
#endif
