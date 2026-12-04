#include "aac_decoder.h"
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../../third_party/fdk-aac/libAACdec/include/aacdecoder_lib.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "../../third_party/monocypher/monocypher.h"
#include <string.h>
enum { AAC_DECODER_CONCEAL_MUTE = 0, AAC_DECODER_LIMITER_DISABLED = 0 };
/* ISO AAC-LC, samplingFrequencyIndex=3 (48000), channelConfiguration=2,
 * frameLengthFlag=0 (1024), dependsOnCoreCoder=0, extensionFlag=0. */
static const unsigned char aac_decoder_asc[] = {WAC_AAC_ASC_PREFIX, WAC_AAC_ASC_SUFFIX};
int aac_decoder_open(struct aac_decoder *d) {
    UCHAR *config = (UCHAR *)aac_decoder_asc;
    UINT size = sizeof(aac_decoder_asc);
    if (!d) {
        return 0;
    }
    d->concealed_units = 0;
    d->last_conceal_error = 0;
    d->clear_history = 0;
    d->handle = aacDecoder_Open(TT_MP4_RAW, 1);
    if (!d->handle) {
        return 0;
    }
    /* Muting concealment preserves the decoder history without interpolation
     * lookahead. Missing frames use AACDEC_CONCEAL; received decode errors
     * continue only when FDK reports valid PCM. Keep limiter delay disabled. */
    if (aacDecoder_SetParam(d->handle, AAC_CONCEAL_METHOD, AAC_DECODER_CONCEAL_MUTE) !=
            AAC_DEC_OK ||
        aacDecoder_SetParam(d->handle, AAC_PCM_LIMITER_ENABLE, AAC_DECODER_LIMITER_DISABLED) !=
            AAC_DEC_OK ||
        aacDecoder_ConfigRaw(d->handle, &config, &size) != AAC_DEC_OK) {
        aac_decoder_close(d);
        return 0;
    }
    return 1;
}
void aac_decoder_close(struct aac_decoder *d) {
    if (d && d->handle) {
        aacDecoder_Close(d->handle);
        d->handle = NULL;
    }
}
static unsigned decode_frame(struct aac_decoder *d, unsigned flags,
                             unsigned char pcm[WAC_PCM_MAX_BYTES]) {
    INT_PCM samples[WAC_AAC_FRAME_SAMPLES * WAC_MEDIA_CHANNELS];
    CStreamInfo *info;
    AAC_DECODER_ERROR result;
    unsigned i;
    if (!d || !d->handle || !pcm) {
        return 0;
    }
    memset(pcm, 0, WAC_PCM_MAX_BYTES);
    result =
        aacDecoder_DecodeFrame(d->handle, samples, sizeof(samples) / sizeof(samples[0]), flags);
    if (!IS_OUTPUT_VALID(result)) {
        crypto_wipe(samples, sizeof(samples));
        return 0;
    }
    info = aacDecoder_GetStreamInfo(d->handle);
    if (!info || info->aot != AOT_AAC_LC || info->sampleRate != WAC_MEDIA_RATE ||
        info->numChannels != WAC_MEDIA_CHANNELS || info->frameSize != WAC_AAC_FRAME_SAMPLES) {
        crypto_wipe(samples, sizeof(samples));
        return 0;
    }
    if (!(flags & AACDEC_CONCEAL) && result != AAC_DEC_OK) {
        ++d->concealed_units;
        d->last_conceal_error = (unsigned)result;
    }
    for (i = 0; i < (unsigned)info->frameSize * WAC_MEDIA_CHANNELS; ++i) {
        uint16_t value = (uint16_t)samples[i];
        pcm[i * WAC_PCM_SAMPLE_BYTES] = (unsigned char)value;
        pcm[i * WAC_PCM_SAMPLE_BYTES + 1] = (unsigned char)(value >> 8);
    }
    crypto_wipe(samples, sizeof(samples));
    return (unsigned)info->frameSize;
}
unsigned aac_decoder_decode(struct aac_decoder *d, const unsigned char *unit, size_t bytes,
                            unsigned char pcm[WAC_PCM_MAX_BYTES]) {
    UCHAR *input = (UCHAR *)unit;
    UINT size = (UINT)bytes, valid = size;
    if (!d || !d->handle || !unit || !pcm || !bytes || bytes > WAC_AAC_MAX_UNIT_BYTES) {
        return 0;
    }
    memset(pcm, 0, WAC_PCM_MAX_BYTES);
    unsigned decoded;
    if (aacDecoder_Fill(d->handle, &input, &size, &valid) != AAC_DEC_OK || valid) {
        return 0;
    }
    decoded = decode_frame(d, d->clear_history ? AACDEC_CLRHIST : 0, pcm);
    if (decoded) {
        d->clear_history = 0;
    }
    return decoded;
}
unsigned aac_decoder_conceal(struct aac_decoder *d, unsigned char pcm[WAC_PCM_MAX_BYTES]) {
    return decode_frame(d, AACDEC_CONCEAL, pcm);
}
void aac_decoder_reset(struct aac_decoder *d) {
    if (d) {
        d->clear_history = 1;
    }
}
