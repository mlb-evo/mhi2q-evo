#ifndef TEST_ASOUNDLIB_H
#define TEST_ASOUNDLIB_H
/* Behavioral mock only. Target ABI is checked separately against the SDK. */
#include <sys/types.h>
typedef struct snd_pcm snd_pcm_t;
typedef struct {
    int interleave, format, rate, voices;
} snd_pcm_format_t;
typedef struct {
    int channel, mode, start_mode, stop_mode;
    unsigned why_failed;
    snd_pcm_format_t format;
    union {
        struct {
            int frag_size, frags_min, frags_max;
        } block;
    } buf;
} snd_pcm_channel_params_t;
typedef struct {
    int channel, mode;
    snd_pcm_format_t format;
    union {
        struct {
            int frag_size, frags, frags_min, frags_max;
        } block;
    } buf;
} snd_pcm_channel_setup_t;
typedef struct {
    int channel;
    unsigned flags, formats, rates;
    int min_rate, max_rate, min_voices, max_voices, max_buffer_size;
    int min_fragment_size, max_fragment_size, fragment_align, fifo_size, transfer_block_size;
} snd_pcm_channel_info_t;
typedef struct {
    int channel, mode, status, count, free;
    unsigned scount;
} snd_pcm_channel_status_t;
#define SND_PCM_PARAMS_BAD_MODE 1
#define SND_PCM_PARAMS_BAD_START 2
#define SND_PCM_PARAMS_BAD_STOP 3
#define SND_PCM_PARAMS_BAD_FORMAT 4
#define SND_PCM_PARAMS_BAD_RATE 5
#define SND_PCM_PARAMS_BAD_VOICES 6
#define SND_PCM_STATUS_NOTREADY 0
#define SND_PCM_STATUS_PREPARED 2
#define SND_PCM_STATUS_RUNNING 3
#define SND_PCM_STATUS_UNDERRUN 4
#define SND_PCM_STATUS_OVERRUN 5
#define PLUGIN_DISABLE_BUFFER_PARTIAL_BLOCKS (1u << 0)
#define PLUGIN_DISABLE_MMAP (1u << 1)
#define SND_PCM_CHANNEL_CAPTURE 1
#define SND_PCM_OPEN_CAPTURE 2
#define SND_PCM_CHANNEL_PLAYBACK 0
#define SND_PCM_OPEN_PLAYBACK 1
#define SND_PCM_OPEN_NONBLOCK 4096
#define SND_PCM_SFMT_S16_LE 4
#define SND_PCM_SFMT_S16_BE 5
#define SND_PCM_MODE_BLOCK 1
#define SND_PCM_START_DATA 1
#define SND_PCM_START_FULL 2
#define SND_PCM_STOP_STOP 1
int snd_pcm_open_name(snd_pcm_t **, char *, int);
int snd_pcm_file_descriptor(snd_pcm_t *, int);
int snd_pcm_close(snd_pcm_t *);
int snd_pcm_nonblock_mode(snd_pcm_t *, int);
unsigned int snd_pcm_plugin_set_disable(snd_pcm_t *, unsigned);
int snd_pcm_plugin_info(snd_pcm_t *, snd_pcm_channel_info_t *);
int snd_pcm_plugin_read(snd_pcm_t *, void *, int);
int snd_pcm_plugin_params(snd_pcm_t *, snd_pcm_channel_params_t *);
int snd_pcm_plugin_setup(snd_pcm_t *, snd_pcm_channel_setup_t *);
int snd_pcm_plugin_prepare(snd_pcm_t *, int);
int snd_pcm_plugin_flush(snd_pcm_t *, int);
int snd_pcm_plugin_playback_drain(snd_pcm_t *);
ssize_t snd_pcm_plugin_write(snd_pcm_t *, const void *, size_t);
#endif
