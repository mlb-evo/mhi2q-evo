#ifndef WIRELESS_AUDIO_CODEC_H
#define WIRELESS_AUDIO_CODEC_H
#include <stddef.h>
#include <stdint.h>
#include "../airplay/stream.h"
#define WAC_FORMAT_PCM_S16_8000_MONO 0x4u
#define WAC_FORMAT_PCM_S16_8000_STEREO 0x8u
#define WAC_FORMAT_PCM_S16_16000_MONO 0x10u
#define WAC_FORMAT_PCM_S16_16000_STEREO 0x20u
#define WAC_FORMAT_PCM_S16_24000_MONO 0x40u
#define WAC_FORMAT_PCM_S16_24000_STEREO 0x80u
#define WAC_FORMAT_PCM_S16_32000_MONO 0x100u
#define WAC_FORMAT_PCM_S16_32000_STEREO 0x200u
#define WAC_FORMAT_PCM_S16_48000_MONO 0x4000u
#define WAC_FORMAT_PCM_S16_48000_STEREO 0x8000u
#define WAC_FORMAT_OPUS_24000_MONO UINT64_C(0x20000000)
#define WAC_FORMAT_OPUS_48000_MONO UINT64_C(0x40000000)
#define WAC_OPUS_RATE_16000 16000u
#define WAC_OPUS_RATE_24000 24000u
#define WAC_OPUS_MAX_UNIT_BYTES 1275u
/* xcertplay 17c9243 AudioStreamCodec.opusCaptureRate maps this bit to 16 kHz.
 * This reference capture rate is not evidence of its RTP clock on the HU.
 * Opus16 uses the nominal 16-kHz clock pending phone/HU validation. */
#define WAC_FORMAT_OPUS_16000_MONO UINT64_C(0x10000000)
/* Advertisement-only groups copied from xcertplay 8885cba AirPlayInfoPlist,
 * wirelessAudio=true, entertainmentRate=48000. Microphone declarations
 * follow DiPlay 292b2dd with microphone=true and microphoneOpus=true.
 * These masks do not extend wac_format() or claim decoder support. Individual
 * PCM rate/channel bits match AudioStream.kt PCM_FORMAT at the same reference
 * commit; naming a bit does not add it to wac_format(). */
#define WAC_FORMAT_REFERENCE_PCM_MONO_VOICE_MASK                                                   \
    (WAC_FORMAT_PCM_S16_8000_MONO | WAC_FORMAT_PCM_S16_16000_MONO |                                \
     WAC_FORMAT_PCM_S16_24000_MONO | WAC_FORMAT_PCM_S16_32000_MONO)
#define WAC_FORMAT_REFERENCE_PCM_VOICE_MASK                                                        \
    (WAC_FORMAT_PCM_S16_8000_MONO | WAC_FORMAT_PCM_S16_8000_STEREO |                               \
     WAC_FORMAT_PCM_S16_16000_MONO | WAC_FORMAT_PCM_S16_16000_STEREO |                             \
     WAC_FORMAT_PCM_S16_24000_MONO | WAC_FORMAT_PCM_S16_24000_STEREO |                             \
     WAC_FORMAT_PCM_S16_32000_MONO | WAC_FORMAT_PCM_S16_32000_STEREO)
#define WAC_FORMAT_REFERENCE_PCM_48000_MASK                                                        \
    (WAC_FORMAT_PCM_S16_48000_MONO | WAC_FORMAT_PCM_S16_48000_STEREO)
#define WAC_FORMAT_REFERENCE_PCM_48000_MONO_MASK WAC_FORMAT_PCM_S16_48000_MONO
#define WAC_FORMAT_REFERENCE_OPUS_MASK                                                             \
    (WAC_FORMAT_OPUS_16000_MONO | WAC_FORMAT_OPUS_24000_MONO | WAC_FORMAT_OPUS_48000_MONO)
#define WAC_FORMAT_REFERENCE_AAC_LC_48000 0x800000u
#define WAC_FIELD_AUDIO_LATENCY_MS "audioLatencyMs"
#define WAC_FIELD_AUDIO_TYPE "audioType"
#define WAC_FIELD_AUDIO_FORMAT "audioFormat"
#define WAC_FIELD_CONTROL_PORT AP_STREAM_FIELD_CONTROL_PORT
#define WAC_AUDIO_ROLE_COMPATIBILITY "compatibility"
#define WAC_AUDIO_ROLE_DEFAULT "default"
#define WAC_AUDIO_ROLE_ALERT "alert"
#define WAC_AUDIO_ROLE_MEDIA "media"
#define WAC_AUDIO_ROLE_TELEPHONY "telephony"
#define WAC_AUDIO_ROLE_SPEECH_RECOGNITION "speechRecognition"
/* Accepted legacy SETUP role; not advertised as a separate /info role. */
#define WAC_AUDIO_ROLE_SPEECH "speech"
#define WAC_MAX_DATAGRAM 4096u
#define WAC_AAC_MAX_UNIT_BYTES 2048u
#define WAC_AAC_UNITS_PER_PACKET 1u
#define WAC_AAC_FRAME_SAMPLES 1024u
#define WAC_AAC_ASC_BYTES 2u
#define WAC_AAC_ASC_PREFIX 0x11u
#define WAC_AAC_ASC_SUFFIX 0x90u
#define WAC_PCM_MAX_BYTES (WAC_AAC_FRAME_SAMPLES * 2u * 2u)
#define WAC_VOICE_RATE 16000u
#define WAC_VOICE_CHANNELS 1u
#define WAC_MEDIA_RATE 48000u
#define WAC_MEDIA_CHANNELS 2u
#define WAC_PCM_BITS 16u
#define WAC_PCM_SAMPLE_BYTES 2u
#define WAC_RTP_HEADER_BYTES 12u
#define WAC_RTP_TIMESTAMP_OFFSET 4u
#define WAC_RTP_SSRC_OFFSET 8u
#define WAC_RTP_SEQUENCE_OFFSET 2u
#define WAC_RTP_SEQUENCE_MASK 0xffffu
#define WAC_RTP_SEQUENCE_HALF 0x8000u
#define WAC_RTP_SEQUENCE_MODULUS (WAC_RTP_SEQUENCE_MASK + 1u)
#define WAC_RTP_PAYLOAD_OFFSET 1u
#define WAC_RTP_AAD_OFFSET 4u
#define WAC_RTP_AAD_BYTES 8u
#define WAC_WIRE_NONCE_BYTES 8u
#define WAC_NONCE_PREFIX_BYTES 4u
#define WAC_RTP_FIXED_HEADER 0x80u
#define WAC_RTP_PAYLOAD_MASK 0x7fu
#define WAC_TIMESTAMP_HALF 0x80000000u
#define WAC_TIMESTAMP_MODULUS 0x100000000LL
#define WAC_REPLAY_WINDOW_BITS 64u
enum wac_encoding { WAC_LPCM, WAC_AAC_LC, WAC_OPUS };
/* Wire description is separate from decoded signed, interleaved S16LE PCM. */
struct wac_wire_format {
    enum wac_encoding encoding;
    unsigned rate, channels;
};
int wac_wire_format(uint64_t, struct wac_wire_format *);
/* LPCM descriptor only. AAC wire description uses wac_wire_format; decoded PCM is separate. */
struct wac_format {
    unsigned rate, channels, bits;
};
enum wac_result {
    WAC_OK = 1,
    WAC_ARGUMENT = -1,
    WAC_PACKET = -2,
    WAC_AUTH = -3,
    WAC_REPLAY = -4,
    WAC_SOURCE = -5,
    WAC_ALIGNMENT = -6
};
struct wac_stream {
    unsigned char key[32];
    struct wac_format format;
    struct wac_wire_format wire_format;
    uint64_t highest, seen;
    uint32_t ssrc;
    unsigned active, started;
};
struct wac_packet {
    uint64_t nonce;
    uint32_t timestamp, ssrc;
    /* RTP sequence/payload-type are outside the reference AEAD AAD. Do not
     * use them as authenticated identity, replay protection or codec selection. */
    unsigned sequence, payload_type;
    size_t bytes, samples;
};
int wac_format(uint64_t bits, struct wac_format *);
/* Stock wired PCM: fixed RTP header followed by network BE16 samples. Pure
 * parsing/byte conversion; no cipher, replay state, sockets or peer authority.
 * Negotiated format selects geometry; RTP payload type is metadata only.
 * Separate nonoverlapping buffers; result is zero on failure. nonce stays zero
 * until the session assigns an extended sequence identity for pending writes. */
enum wac_result wac_pcm_open(uint64_t format, const unsigned char *, size_t, unsigned char *,
                             size_t, struct wac_packet *);
int wac_init(struct wac_stream *, const unsigned char shared[32], uint64_t id, uint64_t format);
/* Initialize from a stream-derived key, never a pairing shared secret. */
int wac_init_key(struct wac_stream *, const unsigned char key[32], uint64_t format);
void wac_clear(struct wac_stream *);
/* One UDP datagram. Separate nonoverlapping input/output. Output metadata is
 * zero on failure. Dropped packets never change the replay window or source.
 * Session owner must prevent reuse of connection ID across media/iAP epochs. */
enum wac_result wac_open(struct wac_stream *, const unsigned char *, size_t, unsigned char *,
                         size_t, struct wac_packet *);
#endif
