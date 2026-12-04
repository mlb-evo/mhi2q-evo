#ifndef CARPLAY_AUDIO_AAC_DECODER_H
#define CARPLAY_AUDIO_AAC_DECODER_H
#include "../common/wireless_audio/wireless_audio_codec.h"
/* Opaque FDK decoder: no AAC/firmware ABI escapes this module. */
struct aac_decoder {
    void *handle;
    uint64_t concealed_units;
    unsigned last_conceal_error;
    unsigned clear_history;
};
int aac_decoder_open(struct aac_decoder *);
void aac_decoder_close(struct aac_decoder *);
/* One raw AAC-LC access unit. No ADTS on wire or synthesized wrapper.
 * Returns sample frames from valid FDK output, including a substituted frame
 * on recoverable decode errors. concealed_units counts received damaged units;
 * explicit missing-frame concealment is separate. Zero means no usable PCM. */
unsigned aac_decoder_decode(struct aac_decoder *, const unsigned char *, size_t,
                            unsigned char pcm[WAC_PCM_MAX_BYTES]);
/* Advance the same configured decoder through one missing 1024-sample frame.
 * Does not feed bitstream data, close the handle or clear history. */
unsigned aac_decoder_conceal(struct aac_decoder *, unsigned char pcm[WAC_PCM_MAX_BYTES]);
/* Discontinuity: the next decoded unit starts without the previous signal
 * history, so discarded audio is not overlapped into the resumed stream. */
void aac_decoder_reset(struct aac_decoder *);
#endif
