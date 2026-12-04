#include "speech_playout.h"
#include "audio_session.h"
#include "../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <string.h>
unsigned speech_packet_samples(void *context, const unsigned char *unit, size_t size) {
    struct speech_state *s = context;
    int samples = opus_packet_get_nb_samples(unit, (opus_int32)size, (opus_int32)s->clock_rate);
    return samples > 0 ? (unsigned)samples : 0;
}
int speech_reset(void *context) {
    struct speech_state *s = context;
    if (!pcm_playout_reset(&s->playout) ||
        opus_decoder_ctl(s->decoder, OPUS_RESET_STATE) != OPUS_OK) {
        s->playout.error = EIO;
        return 0;
    }
    s->anchored = 0;
    s->expected = 0;
    ++s->discontinuities;
    return 1;
}
/* The PCM queue owns decoded units. Backpressure never re-decodes a packet;
 * pcm_output alone owns partial writes and retries only the unaccepted suffix.
 * PCM timestamps use a local sample counter, independent of RTP clock/wrap. */
static int decode(struct speech_state *s, const unsigned char *unit, size_t size,
                  const struct wac_packet *packet, unsigned frame_samples) {
    struct pcm_playout *m = &s->playout;
    struct pcm_slot *slot = &m->slots[(m->head + m->count) % WAI_PCM_SLOTS];
    opus_int16 pcm[WAC_PCM_MAX_BYTES / WAC_PCM_SAMPLE_BYTES];
    int n = opus_decode(s->decoder, unit, (opus_int32)size, pcm, (int)frame_samples, 0);
    if (n <= 0) {
        crypto_wipe(pcm, sizeof(pcm));
        m->error = EILSEQ;
        return -1;
    }
    slot->packet = *packet;
    slot->packet.timestamp = (uint32_t)(s->samples + s->concealed_samples);
    slot->packet.samples = (unsigned)n;
    slot->packet.bytes = (unsigned)n * WAC_PCM_SAMPLE_BYTES;
    for (int i = 0; i < n; ++i) {
        slot->bytes[i * WAC_PCM_SAMPLE_BYTES] = (unsigned char)pcm[i];
        slot->bytes[i * WAC_PCM_SAMPLE_BYTES + 1u] = (unsigned char)((uint16_t)pcm[i] >> 8);
    }
    crypto_wipe(pcm, sizeof(pcm));
    if (!m->count && !m->started) {
        m->first = m->now;
    }
    ++m->count;
    if (unit) {
        s->samples += (unsigned)n;
    } else {
        s->concealed_samples += (unsigned)n;
    }
    return n;
}
int speech_sink(void *context, const unsigned char *unit, size_t size,
                const struct wac_packet *packet) {
    struct speech_state *s = context;
    struct pcm_playout *m = &s->playout;
    int64_t gap = s->anchored ? wai_difference(packet->timestamp, s->expected) : 0;
    if (gap < 0 || !s->clock_rate || !size) {
        m->error = EPROTO;
        return -1;
    }
    if ((uint64_t)gap * WAS_MS_PER_SECOND > (uint64_t)s->clock_rate * SPEECH_PLC_MAX_MS ||
        ((uint64_t)gap * WAC_VOICE_RATE) % s->clock_rate) {
        if (!speech_reset(s)) {
            return -1;
        }
        gap = 0;
    }
    while (gap && m->count < WAI_PCM_SLOTS) {
        unsigned samples = (unsigned)((uint64_t)gap * WAC_VOICE_RATE / s->clock_rate);
        unsigned limit = WAC_VOICE_RATE * SPEECH_PLC_UNIT_MS / WAS_MS_PER_SECOND;
        if (samples > limit) {
            samples = limit;
        }
        int n = decode(s, NULL, 0, packet, samples);
        if (n < 0) {
            return -1;
        }
        unsigned ticks = (unsigned)n * s->clock_rate / WAC_VOICE_RATE;
        s->expected += ticks;
        gap -= ticks;
    }
    if (m->count == WAI_PCM_SLOTS) {
        return 0;
    }
    if (decode(s, unit, size, packet, WAC_PCM_MAX_BYTES / WAC_PCM_SAMPLE_BYTES) < 0) {
        return -1;
    }
    s->expected = packet->timestamp + packet->samples;
    s->anchored = 1;
    return 1;
}
