#ifndef MICROPHONE_PROTOCOL_H
#define MICROPHONE_PROTOCOL_H
#include "wireless_audio_codec.h"
#include "../crypto/crypto_primitives.h"
#define WAM_FORMAT_OPUS_16000_MONO WAC_FORMAT_OPUS_16000_MONO
#define WAM_RTP_RATE_16000 WAC_OPUS_RATE_16000
#define WAM_FORMAT_OPUS_48000_MONO WAC_FORMAT_OPUS_48000_MONO
#define WAM_FORMAT_OPUS_24000_MONO WAC_FORMAT_OPUS_24000_MONO
#define WAM_RTP_RATE_24000 WAC_OPUS_RATE_24000
#define WAM_RATE 48000u
#define WAM_CHANNELS 1u
#define WAM_FRAME_MS 20u
#define WAM_MS_PER_SECOND 1000u
#define WAM_FRAME_SAMPLES (WAM_RATE * WAM_FRAME_MS / WAM_MS_PER_SECOND)
#define WAM_FRAME_BYTES (WAM_FRAME_SAMPLES * WAC_PCM_SAMPLE_BYTES)
#define WAM_OPUS_MAX_BYTES WAC_OPUS_MAX_UNIT_BYTES
#define WAM_WIRE_OVERHEAD                                                                          \
    (WAC_RTP_HEADER_BYTES + CRYPTO_CHACHA20POLY1305_TAG_BYTES + WAC_WIRE_NONCE_BYTES)
#define WAM_WIRE_MAX_BYTES (WAM_WIRE_OVERHEAD + WAM_OPUS_MAX_BYTES)
#define WAM_PAYLOAD_TYPE 100u
#define WAM_FIELD_DATA_PORT "dataPort"
#define WAM_FIELD_FORMAT "audioFormat"
#define WAM_BITRATE_BPS 96000u
#define WAM_BITRATE_24000_BPS 64000u
#define WAM_BITRATE_16000_BPS 32000u
#define WAM_COMPLEXITY 5u
#define WAM_READ_ATTEMPTS_PER_TICK 32u
#define WAM_PACKETS_PER_TICK 4u
#define WAM_CAPTURE_STALL_MS 2000u
#define WAM_LATENCY_MAX_MS 500u
#define WAM_CAPTURE_FRAGMENTS 4u
#define WAM_CAPTURE_BUFFER_MAX_MS 200u
struct wam_packetizer {
    unsigned char key[32];
    uint64_t nonce;
    uint32_t timestamp;
    unsigned sequence, active, rtp_samples;
};
/* Capture/encoding stays at 48 kHz. Siri24 clock is observed; Opus16
 * uses its nominal format rate pending phone/HU validation. */
static inline unsigned wam_rtp_rate(uint64_t format) {
    return format == WAM_FORMAT_OPUS_48000_MONO   ? WAM_RATE
           : format == WAM_FORMAT_OPUS_24000_MONO ? WAM_RTP_RATE_24000
           : format == WAM_FORMAT_OPUS_16000_MONO ? WAM_RTP_RATE_16000
                                                  : 0;
}
static inline unsigned wam_bitrate(uint64_t format) {
    return format == WAM_FORMAT_OPUS_48000_MONO   ? WAM_BITRATE_BPS
           : format == WAM_FORMAT_OPUS_24000_MONO ? WAM_BITRATE_24000_BPS
           : format == WAM_FORMAT_OPUS_16000_MONO ? WAM_BITRATE_16000_BPS
                                                  : 0;
}
#define WAM_PCM_RATE WAC_VOICE_RATE
#define WAM_PCM_FRAME_SAMPLES (WAM_PCM_RATE * WAM_FRAME_MS / WAM_MS_PER_SECOND)
#define WAM_PCM_FRAME_BYTES (WAM_PCM_FRAME_SAMPLES * WAC_PCM_SAMPLE_BYTES)
#define WAM_PCM_WIRE_BYTES (WAC_RTP_HEADER_BYTES + WAM_PCM_FRAME_BYTES)
/* Stock WriteAudio puts the stream type in RTP payload type; MAIN=100. */
#define WAM_PCM_PAYLOAD_TYPE 100u
size_t wam_pcm_packet(struct wam_packetizer *, const unsigned char *, size_t, unsigned char *,
                      size_t);
void wam_init(struct wam_packetizer *, const unsigned char key[32], uint64_t format);
void wam_clear(struct wam_packetizer *);
/* No overlapping buffers. Every sealed packet consumes a nonce, even if UDP drops it. */
size_t wam_seal(struct wam_packetizer *, const unsigned char *, size_t, unsigned char *, size_t);
#endif
