/* Host-only clocked PCM model. Never link into an ARM/deploy executable. */
#include "audio_qnx_stubs/sys/asoundlib.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
enum {
#ifdef PCM_MODEL_PHONE
    MODEL_RATE = 16000,
    MODEL_FRAME_BYTES = 2,
    MODEL_FRAGMENT = 512,
    MODEL_REQUEST_FRAGMENT = 512,
    MODEL_CHANNELS = 1,
#else
    MODEL_RATE = 48000,
    MODEL_FRAME_BYTES = 4,
    MODEL_FRAGMENT = 3072,
    MODEL_REQUEST_FRAGMENT = 6144,
    MODEL_CHANNELS = 2,
#endif
    MODEL_FRAGMENTS = 10,
    MODEL_CAPACITY = MODEL_FRAGMENT * MODEL_FRAGMENTS,
    MODEL_CAPTURE_RATE = 48000,
    MODEL_CAPTURE_FRAGMENT = 1920,
    MODEL_CAPTURE_FRAGMENTS = 2,
    MODEL_REPORT_MS = 100
};
#define MODEL_NS_PER_SECOND UINT64_C(1000000000)
struct snd_pcm {
    int fd, state, start_mode, capture;
    uint64_t capture_bytes, accepted_hash;
    unsigned disabled, queued, partial, peak, underruns, recoveries, terminal_underruns;
    uint64_t origin, last, fraction, report, accepted, processed, discarded;
};
#ifdef PCM_MODEL_TEST
static uint64_t test_now = 1;
static uint64_t model_now(void) {
    return test_now;
}
#else
static uint64_t model_now(void) {
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (uint64_t)ts.tv_sec * MODEL_NS_PER_SECOND + (uint64_t)ts.tv_nsec;
}
#endif
static void advance(snd_pcm_t *p) {
    uint64_t now = model_now();
    if (p->state == SND_PCM_STATUS_RUNNING) {
        uint64_t scaled = (now - p->last) * MODEL_RATE + p->fraction;
        uint64_t bytes = scaled / MODEL_NS_PER_SECOND * MODEL_FRAME_BYTES;
        p->fraction = scaled % MODEL_NS_PER_SECOND;
        if (bytes >= p->queued) {
            bytes = p->queued;
            p->state = SND_PCM_STATUS_UNDERRUN;
            ++p->underruns;
        }
        p->queued -= (unsigned)bytes;
        p->processed += bytes;
    }
    p->last = now;
    if (now >= p->report) {
        cp_log_printf(
            "pcm_model tick elapsed_us=%llu state=%d queued=%u partial=%u processed=%llu\n",
            (unsigned long long)((now - p->origin) / 1000u), p->state, p->queued, p->partial,
            (unsigned long long)p->processed);
        p->report = now + MODEL_REPORT_MS * (MODEL_NS_PER_SECOND / 1000u);
    }
}
int snd_pcm_plugin_info(snd_pcm_t *p, snd_pcm_channel_info_t *i) {
    if (p->capture) {
        assert(i->channel == SND_PCM_CHANNEL_CAPTURE);
        i->min_rate = i->max_rate = MODEL_CAPTURE_RATE;
        i->min_voices = i->max_voices = 1;
        i->min_fragment_size = i->max_fragment_size = MODEL_CAPTURE_FRAGMENT;
        i->fragment_align = MODEL_FRAME_BYTES;
        return 0;
    }
    assert(i->channel == SND_PCM_CHANNEL_PLAYBACK);
    i->min_rate = i->max_rate = MODEL_RATE;
    i->min_voices = i->max_voices = MODEL_CHANNELS;
    i->min_fragment_size = i->max_fragment_size = MODEL_REQUEST_FRAGMENT;
    i->fragment_align = MODEL_FRAME_BYTES;
    return 0;
}
int snd_pcm_open_name(snd_pcm_t **out, char *name, int mode) {
    int capture = !strcmp(name, "mic2_dio");
    if (!capture) {
#ifdef PCM_MODEL_PHONE
        assert(!strcmp(name, "tel2_dio_phone"));
#else
        assert(!strcmp(name, "mpl5_dio_ent"));
#endif
    }
    assert(mode ==
           ((capture ? SND_PCM_OPEN_CAPTURE : SND_PCM_OPEN_PLAYBACK) | SND_PCM_OPEN_NONBLOCK));
    *out = calloc(1, sizeof(**out));
    assert(*out);
    (*out)->capture = capture;
    (*out)->fd = open("/dev/null", O_WRONLY);
    assert((*out)->fd >= 0);
    (*out)->origin = (*out)->last = model_now();
    (*out)->start_mode = SND_PCM_START_FULL;
    return 0;
}
int snd_pcm_file_descriptor(snd_pcm_t *p, int channel) {
    assert(channel == (p->capture ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK));
    return p->fd;
}
int snd_pcm_nonblock_mode(snd_pcm_t *p, int mode) {
    (void)p;
    assert(mode == 1);
    return 0;
}
unsigned int snd_pcm_plugin_set_disable(snd_pcm_t *p, unsigned mask) {
    assert(mask == PLUGIN_DISABLE_MMAP);
    p->disabled = mask;
    return mask;
}
int snd_pcm_plugin_params(snd_pcm_t *p, snd_pcm_channel_params_t *params) {
    if (p->capture) {
        assert(params->channel == SND_PCM_CHANNEL_CAPTURE);
        assert(params->format.rate == MODEL_CAPTURE_RATE && params->format.voices == 1);
        assert(params->buf.block.frag_size == MODEL_CAPTURE_FRAGMENT);
        return 0;
    }
    assert(p->disabled == PLUGIN_DISABLE_MMAP);
    assert((params->start_mode == SND_PCM_START_FULL || params->start_mode == SND_PCM_START_DATA) &&
           params->stop_mode == SND_PCM_STOP_STOP);
    p->start_mode = params->start_mode;
    assert(params->format.interleave == 1 && params->format.rate == MODEL_RATE &&
           params->format.voices == MODEL_CHANNELS && params->format.format == SND_PCM_SFMT_S16_LE);
    assert(params->buf.block.frag_size == MODEL_REQUEST_FRAGMENT);
    return 0;
}
int snd_pcm_plugin_setup(snd_pcm_t *p, snd_pcm_channel_setup_t *s) {
    if (p->capture) {
        s->mode = SND_PCM_MODE_BLOCK;
        s->format.interleave = 1;
        s->format.rate = MODEL_CAPTURE_RATE;
        s->format.voices = 1;
        s->format.format = SND_PCM_SFMT_S16_LE;
        s->buf.block.frag_size = MODEL_CAPTURE_FRAGMENT;
        s->buf.block.frags = MODEL_CAPTURE_FRAGMENTS;
        return 0;
    }
    s->mode = SND_PCM_MODE_BLOCK;
    s->format.interleave = 1;
    s->format.rate = MODEL_RATE;
    s->format.voices = MODEL_CHANNELS;
    s->format.format = SND_PCM_SFMT_S16_LE;
    s->buf.block.frag_size = MODEL_FRAGMENT;
    s->buf.block.frags = MODEL_FRAGMENTS;
    return 0;
}
int snd_pcm_plugin_status(snd_pcm_t *p, snd_pcm_channel_status_t *s) {
    if (p->capture) {
        assert(s->channel == SND_PCM_CHANNEL_CAPTURE);
        s->status = SND_PCM_STATUS_RUNNING;
        s->count = (int)((model_now() - p->origin) * MODEL_CAPTURE_RATE / MODEL_NS_PER_SECOND * 2u -
                         p->capture_bytes);
        return 0;
    }
    assert(s->channel == SND_PCM_CHANNEL_PLAYBACK);
    advance(p);
    s->mode = SND_PCM_MODE_BLOCK;
    s->status = p->state;
    s->count = (int)p->queued;
    s->free = MODEL_CAPACITY - (int)p->queued;
    s->scount = (unsigned)p->processed;
    return 0;
}
int snd_pcm_plugin_prepare(snd_pcm_t *p, int channel) {
    if (p->capture) {
        assert(channel == SND_PCM_CHANNEL_CAPTURE);
        p->origin = model_now();
        return 0;
    }
    assert(channel == SND_PCM_CHANNEL_PLAYBACK);
    if (p->state == SND_PCM_STATUS_UNDERRUN) {
        ++p->recoveries;
    }
    p->discarded += p->queued + p->partial;
    p->queued = p->partial = 0;
    p->fraction = 0;
    p->state = SND_PCM_STATUS_PREPARED;
    p->last = model_now();
    return 0;
}
ssize_t snd_pcm_plugin_write(snd_pcm_t *p, const void *bytes, size_t n) {
    size_t used = 0;
    (void)bytes;
    assert(n && n % MODEL_FRAME_BYTES == 0);
    advance(p);
    if (p->state == SND_PCM_STATUS_UNDERRUN) {
        errno = EIO;
        return 0; /* Return convention observed in the saved HU capture. */
    }
    while (used < n || p->partial == MODEL_FRAGMENT) {
        if (p->partial == MODEL_FRAGMENT) {
            if (p->queued > MODEL_CAPACITY - MODEL_FRAGMENT) {
                break;
            }
            p->queued += MODEL_FRAGMENT;
            p->partial = 0;
            if (p->queued > p->peak) {
                p->peak = p->queued;
            }
            if (p->state == SND_PCM_STATUS_PREPARED &&
                (p->start_mode == SND_PCM_START_DATA || p->queued == MODEL_CAPACITY)) {
                p->state = SND_PCM_STATUS_RUNNING;
                p->last = model_now();
                cp_log_printf("pcm_model start queued=%u elapsed_us=%llu\n", p->queued,
                              (unsigned long long)((p->last - p->origin) / 1000u));
            }
        } else {
            size_t take = MODEL_FRAGMENT - p->partial;
            if (take > n - used) {
                take = n - used;
            }
            p->partial += (unsigned)take;
            used += take;
        }
    }
    for (size_t i = 0; i < used; ++i) {
        p->accepted_hash =
            (p->accepted_hash * UINT64_C(16777619)) ^ ((const unsigned char *)bytes)[i];
    }
    p->accepted += used;
    assert(p->queued <= MODEL_CAPACITY && p->partial <= MODEL_FRAGMENT);
    if (used < n) {
        errno = EAGAIN;
    }
    return (ssize_t)used;
}
int snd_pcm_plugin_playback_drain(snd_pcm_t *p) {
    assert(!p->capture);
    return snd_pcm_plugin_flush(p, SND_PCM_CHANNEL_PLAYBACK);
}
int snd_pcm_plugin_flush(snd_pcm_t *p, int channel) {
    if (p->capture) {
        assert(channel == SND_PCM_CHANNEL_CAPTURE);
        return 0;
    }
    assert(channel == SND_PCM_CHANNEL_PLAYBACK);
    unsigned before = p->underruns;
    advance(p);
    p->terminal_underruns += p->underruns - before;
    p->underruns = before;
    p->discarded += p->queued + p->partial;
    p->queued = p->partial = 0;
    p->state = SND_PCM_STATUS_NOTREADY;
    return 0;
}
int snd_pcm_close(snd_pcm_t *p) {
    cp_log_printf("pcm_model summary accepted=%llu processed=%llu discarded=%llu peak=%u "
                  "underruns=%u recoveries=%u terminal_underruns=%u\n",
                  (unsigned long long)p->accepted, (unsigned long long)p->processed,
                  (unsigned long long)p->discarded, p->peak, p->underruns, p->recoveries,
                  p->terminal_underruns);
    assert(p->accepted == p->processed + p->discarded);
    close(p->fd);
    free(p);
    return 0;
}

int snd_pcm_plugin_read(snd_pcm_t *pcm, void *bytes, int size) {
    assert(pcm->capture && size > 0);
    uint64_t available =
        (model_now() - pcm->origin) * MODEL_CAPTURE_RATE / MODEL_NS_PER_SECOND * 2u;
    available -= pcm->capture_bytes;
    if (!available) {
        return -EAGAIN;
    }
    unsigned take = (unsigned)size;
    if (take > available) {
        take = (unsigned)available;
    }
    memset(bytes, 0, take);
    pcm->capture_bytes += take;
    return (int)take;
}
