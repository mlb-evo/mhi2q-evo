#ifndef CARPLAY_AUDIO_PCM_OUTPUT_H
#define CARPLAY_AUDIO_PCM_OUTPUT_H
#include "../common/wireless_audio/wireless_audio_codec.h"
#include <sys/asoundlib.h>
enum pcm_output_route {
    PCM_OUTPUT_MEDIA,
    PCM_OUTPUT_PHONE,
    PCM_OUTPUT_VOICE,
    PCM_OUTPUT_ANNOUNCEMENT,
    PCM_OUTPUT_ROUTE_COUNT
};
#define PCM_OUTPUT_FRAGMENT_MS 10u
#define PCM_OUTPUT_FRAGMENT_LIMIT_MS 100u
#define PCM_OUTPUT_MS_PER_SECOND 1000u
#define PCM_OUTPUT_FRAGMENTS_MAX 4u
/* Actual setup may differ from requested geometry. Bound its total capacity. */
#define PCM_OUTPUT_BUFFER_LIMIT_MS 200u
/* Fail repeated reprepare without a complete negotiated-buffer refill. */
#define PCM_OUTPUT_UNDERRUN_RECOVERIES_MAX 3u
struct pcm_output {
    snd_pcm_t *pcm;
    const char *route_path;
    const char *operation;
    int error, cleanup_error;
    unsigned frame_bytes, prepared, fragment_bytes, buffer_ms, underrun_recoveries;
    unsigned underrun_streak, buffer_bytes;
    uint64_t recovery_bytes;
    size_t pending, offset;
    uint64_t nonce, driver_bytes;
    uint64_t write_calls, write_eagain, write_eintr, write_zero, write_partial;
    size_t last_write_request;
    ssize_t last_write_result;
    int last_write_errno;
    unsigned first_write_reported, first_block_reported;
    unsigned char bytes[WAC_PCM_MAX_BYTES];
};
/* Run only in a supervised helper after SI audio-resource ownership has been
 * obtained. No focus acquisition, mixer gain, routing changes or mic capture.
 * Endianness must be explicitly established from phone/stock PCM evidence.
 * The supervised project audio service uses this adapter for AAC-decoded media. */
int pcm_output_open_pcm(struct pcm_output *, enum pcm_output_route, const struct wac_format *,
                        int big_endian);
/* Compatibility wrapper for existing LPCM adapter callers/tests. */
int pcm_output_open(struct pcm_output *, enum pcm_output_route, uint64_t format, int big_endian);
/* was_sink implementation: retains its own copy across partial writes/EAGAIN.
 * The queue must retry this same packet until completion or close the output. */
int pcm_output_sink(void *, const unsigned char *, size_t, const struct wac_packet *);
/* Bounded lifecycle/terminal snapshot; helper only, before close. Preserves errno. */
void pcm_output_snapshot(struct pcm_output *, const char *stage);
/* Probe playback only when considering recovery from an empty queue. */
int pcm_output_underrun(const struct pcm_output *);
/* Flush queued driver audio and revoke the retained partial packet, then
 * prepare the same route. Lifetime driver_bytes remains cumulative. */
int pcm_output_reset(void *);
void pcm_output_close(struct pcm_output *);
#endif
