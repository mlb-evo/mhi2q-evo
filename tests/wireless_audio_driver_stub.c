/* Host-only driver simulation; never part of the ARM helper or bundle. */
#include "audio_qnx_stubs/sys/asoundlib.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
struct snd_pcm {
    int fd;
    unsigned disabled;
    int state;
    unsigned calls, injected, announcement, capture, phone;
    snd_pcm_channel_params_t requested;
};
int snd_pcm_plugin_info(snd_pcm_t *pcm, snd_pcm_channel_info_t *info) {
    (void)pcm;
    assert(info->channel == (pcm->capture ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK));
    info->min_rate = info->max_rate = pcm->announcement ? 16000 : 48000;
    info->min_voices = info->max_voices = pcm->announcement ? 1 : 2;
    info->min_fragment_size = info->max_fragment_size = pcm->announcement ? 320 : 6144;
    info->fragment_align = 1;
    return 0;
}
int snd_pcm_plugin_status(snd_pcm_t *pcm, snd_pcm_channel_status_t *status) {
    (void)pcm;
    assert(status->channel == (pcm->capture ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK));
    status->status = pcm->state;
    return 0;
}
int snd_pcm_open_name(snd_pcm_t **out, char *name, int mode) {
    assert(!strcmp(name, "mpl5_dio_ent") || !strcmp(name, "ann3_dio_ann") ||
           !strcmp(name, "ann4_dio_voice") || !strcmp(name, "tel2_dio_phone") ||
           !strcmp(name, "mic2_dio"));
    unsigned capture = !strcmp(name, "mic2_dio");
    assert(mode ==
           ((capture ? SND_PCM_OPEN_CAPTURE : SND_PCM_OPEN_PLAYBACK) | SND_PCM_OPEN_NONBLOCK));
    if (getenv("WAI_TEST_OPEN_FAIL")) {
        return -EIO;
    }
    *out = calloc(1, sizeof(**out));
    assert(*out);
    (*out)->announcement = strcmp(name, "mpl5_dio_ent") != 0;
    (*out)->capture = capture;
    (*out)->phone = !strcmp(name, "tel2_dio_phone");
    (*out)->fd = open("/dev/null", O_WRONLY);
    return (*out)->fd < 0 ? -EIO : 0;
}
int snd_pcm_file_descriptor(snd_pcm_t *pcm, int channel) {
    assert(channel == (pcm->capture ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK));
    return pcm->fd;
}
int snd_pcm_close(snd_pcm_t *pcm) {
    close(pcm->fd);
    free(pcm);
    return 0;
}
int snd_pcm_nonblock_mode(snd_pcm_t *pcm, int n) {
    (void)pcm;
    assert(n == 1);
    return 0;
}
int snd_pcm_plugin_params(snd_pcm_t *pcm, snd_pcm_channel_params_t *params) {
    assert(pcm->disabled == 2); /* literal saved-firmware policy */
    pcm->requested = *params;
    assert(params->format.rate == (pcm->announcement ? 16000 : 48000) &&
           params->format.voices == (pcm->announcement ? 1 : 2) &&
           params->format.format == SND_PCM_SFMT_S16_LE);
    assert(params->buf.block.frag_size == (pcm->announcement ? 320 : 6144));
    if (getenv("WAI_TEST_PARAMS_FAIL")) {
        params->why_failed = 0; /* A resource failure need not identify a format field. */
        errno = 0;
        return -ENOENT;
    }
    return 0;
}
unsigned int snd_pcm_plugin_set_disable(snd_pcm_t *pcm, unsigned mask) {
    assert(mask == 2 && !(mask & PLUGIN_DISABLE_BUFFER_PARTIAL_BLOCKS));
    pcm->disabled = mask;
    return getenv("WAI_TEST_PLUGIN_OLD_MASK") ? 0u : mask;
}
int snd_pcm_plugin_setup(snd_pcm_t *pcm, snd_pcm_channel_setup_t *setup) {
    (void)pcm;
    setup->mode = pcm->requested.mode;
    setup->format = pcm->requested.format;
    /* Literal geometry from the user capture, after successful params. */
    setup->buf.block.frag_size = pcm->announcement ? 320 : 3072;
    setup->buf.block.frags = pcm->announcement ? 4 : 10;
    return 0;
}
int snd_pcm_plugin_prepare(snd_pcm_t *pcm, int channel) {
    assert(channel == (pcm->capture ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK));
    if (getenv("WAI_TEST_REPREPARE_FAIL") && pcm->injected) {
        return -EIO;
    }
    pcm->state = SND_PCM_STATUS_PREPARED;
    return 0;
}
int snd_pcm_plugin_playback_drain(snd_pcm_t *pcm) {
    assert(!pcm->capture);
    return 0;
}
int snd_pcm_plugin_flush(snd_pcm_t *pcm, int channel) {
    (void)pcm;
    assert(channel == (pcm->capture ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK));
    return 0;
}
ssize_t snd_pcm_plugin_write(snd_pcm_t *pcm, const void *bytes, size_t n) {
    (void)bytes;
    assert(pcm->requested.start_mode ==
           (pcm->announcement && !pcm->phone ? SND_PCM_START_DATA : SND_PCM_START_FULL));
    if ((getenv("WAI_TEST_UNDERRUN") && !pcm->injected && pcm->calls >= 1) ||
        getenv("WAI_TEST_UNDERRUN_LOOP") ||
        (getenv("WAI_TEST_REPREPARE_FAIL") && pcm->calls >= 1)) {
        pcm->injected = 1;
        pcm->state = SND_PCM_STATUS_UNDERRUN;
        errno = EIO;
        return 0;
    }
    if (getenv("WAI_TEST_DRIVER_FAIL")) {
        return -EPIPE;
    }
    if (++pcm->calls % 7u == 0 || getenv("WAI_TEST_DRIVER_BLOCK")) {
        return -EAGAIN;
    }
    /* Genuine partial completion of this mocked driver operation. */
    return n > 256 ? 256 : (ssize_t)n;
}

int snd_pcm_plugin_read(snd_pcm_t *pcm, void *bytes, int size) {
    assert(pcm->capture);
    if (++pcm->calls % 5u == 0) {
        return -EAGAIN;
    }
    unsigned n = size > 126 ? 126 : (unsigned)size;
    unsigned char *out = bytes;
    for (unsigned i = 0; i < n; i += 2) {
        out[i] = 0x34;
        out[i + 1] = 0x12;
    }
    return (int)n;
}
