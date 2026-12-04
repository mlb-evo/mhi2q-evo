#define _QNX_SOURCE 1
#include "pcm_output.h"
#include "../common/async_log.h"
#include "../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
/* Optional SDK diagnostics: absence in the installed libasound must not prevent
 * loading the helper or change playback policy. No new library dependency. */
#ifdef __APPLE__
#define PCM_OUTPUT_OPTIONAL_API __attribute__((weak_import))
#else
#define PCM_OUTPUT_OPTIONAL_API __attribute__((weak))
#endif
extern int snd_pcm_plugin_info(snd_pcm_t *, snd_pcm_channel_info_t *) PCM_OUTPUT_OPTIONAL_API;
extern int snd_pcm_plugin_status(snd_pcm_t *, snd_pcm_channel_status_t *) PCM_OUTPUT_OPTIONAL_API;
/* Rebuffer must discard queued playback immediately. snd_pcm_plugin_flush()
 * plays the queue out and blocked the service loop for 232 ms on P5092, while
 * new UDP audio kept accumulating behind the reset. The QNX 6.5 SDK exports
 * snd_pcm_plugin_playback_drain(); flush remains only if a firmware libasound
 * lacks it, so the helper still loads. */
extern int snd_pcm_plugin_playback_drain(snd_pcm_t *) PCM_OUTPUT_OPTIONAL_API;
static void pcm_status(struct pcm_output *s, const char *path, const char *stage) {
    snd_pcm_channel_status_t status;
    int rc, saved = errno;
    if (snd_pcm_plugin_status) {
        memset(&status, 0, sizeof(status));
        status.channel = SND_PCM_CHANNEL_PLAYBACK;
        rc = snd_pcm_plugin_status(s->pcm, &status);
        cp_log_printf("audio_pcm_status route=%s stage=%s result=%d\n", path, stage, rc);
        if (rc >= 0) {
            cp_log_printf("audio_pcm_status route=%s mode=%d state=%d queued_bytes=%d "
                          "free_bytes=%d processed_bytes=%u\n",
                          path, status.mode, status.status, status.count, status.free,
                          (unsigned)status.scount);
        }
    } else {
        cp_log_printf("audio_pcm_status route=%s stage=%s api=unavailable\n", path, stage);
    }
    errno = saved;
}
void pcm_output_snapshot(struct pcm_output *s, const char *stage) {
    int saved = errno;
    if (!s || !s->pcm) {
        return;
    }
    cp_log_printf("audio_pcm_write route=%s stage=%s prepared=%u calls=%llu "
                  "driver_bytes=%llu eagain=%llu eintr=%llu zero=%llu partial=%llu "
                  "last_request_bytes=%lu last_result=%ld call_errno=%d "
                  "pending_bytes=%lu offset_bytes=%lu\n",
                  s->route_path, stage, s->prepared, (unsigned long long)s->write_calls,
                  (unsigned long long)s->driver_bytes, (unsigned long long)s->write_eagain,
                  (unsigned long long)s->write_eintr, (unsigned long long)s->write_zero,
                  (unsigned long long)s->write_partial, (unsigned long)s->last_write_request,
                  (long)s->last_write_result, s->last_write_errno,
                  (unsigned long)(s->pending - s->offset), (unsigned long)s->offset);
    /* Playback snapshots use retained counters only. Driver status is an IPC
     * query and has no nonblocking guarantee on the audio service thread. */
    errno = saved;
}
static int pcm_diagnostics(struct pcm_output *s, const char *path, const char *stage,
                           snd_pcm_channel_info_t *capabilities) {
    snd_pcm_channel_info_t info;
    int rc, info_result = -ENOSYS, saved = errno;
    if (snd_pcm_plugin_info) {
        memset(&info, 0, sizeof(info));
        info.channel = SND_PCM_CHANNEL_PLAYBACK;
        rc = snd_pcm_plugin_info(s->pcm, &info);
        info_result = rc;
        if (rc >= 0 && capabilities) {
            *capabilities = info;
        }
        cp_log_printf("audio_pcm_caps route=%s stage=%s result=%d\n", path, stage, rc);
        if (rc >= 0) {
            cp_log_printf("audio_pcm_caps route=%s flags=0x%x formats=0x%x rates=0x%x "
                          "rate_min=%d rate_max=%d voices_min=%d voices_max=%d "
                          "buffer_max=%d fragment_min=%d fragment_max=%d fragment_align=%d "
                          "fifo=%d transfer_block=%d\n",
                          path, (unsigned)info.flags, (unsigned)info.formats, (unsigned)info.rates,
                          info.min_rate, info.max_rate, info.min_voices, info.max_voices,
                          info.max_buffer_size, info.min_fragment_size, info.max_fragment_size,
                          info.fragment_align, info.fifo_size, info.transfer_block_size);
        }
    } else {
        cp_log_printf("audio_pcm_caps route=%s stage=%s api=unavailable\n", path, stage);
    }
    pcm_status(s, path, stage);
    errno = saved;
    return info_result;
}
static uint64_t fragment_alignment(unsigned frame_bytes, unsigned driver_align) {
    unsigned a = frame_bytes, b = driver_align ? driver_align : 1u;
    while (b) {
        unsigned remainder = a % b;
        a = b;
        b = remainder;
    }
    return (uint64_t)frame_bytes * (driver_align ? driver_align : 1u) / a;
}
static const char *params_failure_name(unsigned reason) {
    switch (reason) {
    case SND_PCM_PARAMS_BAD_MODE:
        return "mode";
    case SND_PCM_PARAMS_BAD_START:
        return "start";
    case SND_PCM_PARAMS_BAD_STOP:
        return "stop";
    case SND_PCM_PARAMS_BAD_FORMAT:
        return "format";
    case SND_PCM_PARAMS_BAD_RATE:
        return "rate";
    case SND_PCM_PARAMS_BAD_VOICES:
        return "voices";
    default:
        return "unspecified_or_unknown";
    }
}
void pcm_output_close(struct pcm_output *s) {
    int rc;
    if (!s) {
        return;
    }
    if (s->pcm) {
        if (s->prepared) {
            rc = snd_pcm_plugin_flush(s->pcm, SND_PCM_CHANNEL_PLAYBACK);
            if (rc < 0) {
                s->cleanup_error = rc;
            }
        }
        rc = snd_pcm_close(s->pcm);
        if (rc < 0 && !s->cleanup_error) {
            s->cleanup_error = rc;
        }
    }
    s->pcm = NULL;
    s->prepared = 0;
    s->pending = s->offset = 0;
    crypto_wipe(s->bytes, sizeof(s->bytes));
}
static int failed(struct pcm_output *s, const char *op, int error) {
    s->operation = op;
    s->error = error;
    cp_log_printf("audio_pcm_failed route=%s operation=%s error=%d\n",
                  s->route_path ? s->route_path : "unselected", op, error);
    pcm_output_snapshot(s, "failure");
    if (s->pcm) {
        pcm_status(s, s->route_path, "failure");
    }
    pcm_output_close(s);
    return 0;
}
int pcm_output_open(struct pcm_output *s, enum pcm_output_route route, uint64_t format,
                    int big_endian) {
    struct wac_format pcm;
    if (!s) {
        return 0;
    }
    memset(s, 0, sizeof(*s));
    if (!wac_format(format, &pcm)) {
        return failed(s, "arguments", EINVAL);
    }
    return pcm_output_open_pcm(s, route, &pcm, big_endian);
}
int pcm_output_reset(void *context) {
    struct pcm_output *s = context;
    int rc;
    if (!s || !s->pcm || !s->prepared) {
        return 0;
    }
    struct timespec reset_start, reset_end;
    int timed = clock_gettime(CLOCK_MONOTONIC, &reset_start) == 0;
    pcm_output_snapshot(s, "before_rebuffer");
    rc = snd_pcm_plugin_playback_drain ? snd_pcm_plugin_playback_drain(s->pcm)
                                       : snd_pcm_plugin_flush(s->pcm, SND_PCM_CHANNEL_PLAYBACK);
    if (rc < 0) {
        return failed(s, "rebuffer_discard", rc);
    }
    s->prepared = 0;
    s->pending = s->offset = 0;
    crypto_wipe(s->bytes, sizeof(s->bytes));
    rc = snd_pcm_plugin_prepare(s->pcm, SND_PCM_CHANNEL_PLAYBACK);
    if (rc < 0) {
        return failed(s, "rebuffer_prepare", rc);
    }
    s->prepared = 1;
    s->underrun_streak = 0;
    s->recovery_bytes = s->driver_bytes;
    s->operation = "ready";
    pcm_output_snapshot(s, "after_rebuffer");
    if (timed && clock_gettime(CLOCK_MONOTONIC, &reset_end) == 0) {
        int64_t ns = (int64_t)(reset_end.tv_sec - reset_start.tv_sec) * INT64_C(1000000000) +
                     reset_end.tv_nsec - reset_start.tv_nsec;
        cp_log_printf("audio_pcm_reset duration_ms=%llu discard=%s\n",
                      (unsigned long long)(ns > 0 ? ns / 1000000u : 0),
                      snd_pcm_plugin_playback_drain ? "drain" : "flush");
    }
    return 1;
}
int pcm_output_open_pcm(struct pcm_output *s, enum pcm_output_route route,
                        const struct wac_format *pcm, int big_endian) {
    static const char *paths[] = {"mpl5_dio_ent", "tel2_dio_phone", "ann4_dio_voice",
                                  "ann3_dio_ann"};
    struct wac_format f;
    snd_pcm_channel_params_t params;
    snd_pcm_channel_setup_t setup;
    snd_pcm_channel_info_t capabilities;
    uint64_t alignment, minimum, maximum, selected, limit, buffer_limit, buffer_bytes;
    int rc, fd, flags, fragment, encoding, caps_result, fragments_max = PCM_OUTPUT_FRAGMENTS_MAX;
    if (!s) {
        return 0;
    }
    memset(s, 0, sizeof(*s));
    if ((unsigned)route >= PCM_OUTPUT_ROUTE_COUNT || (big_endian != 0 && big_endian != 1) || !pcm ||
        pcm->bits != WAC_PCM_BITS ||
        !((pcm->rate == WAC_MEDIA_RATE && pcm->channels == WAC_MEDIA_CHANNELS) ||
          (pcm->rate == WAC_VOICE_RATE && pcm->channels == WAC_VOICE_CHANNELS))) {
        return failed(s, "arguments", EINVAL);
    }
    f = *pcm;
    s->route_path = paths[route];
    s->frame_bytes = WAC_PCM_SAMPLE_BYTES * f.channels;
    fragment = (int)(f.rate * PCM_OUTPUT_FRAGMENT_MS / PCM_OUTPUT_MS_PER_SECOND * s->frame_bytes);
    encoding = big_endian ? SND_PCM_SFMT_S16_BE : SND_PCM_SFMT_S16_LE;
    rc = snd_pcm_open_name(&s->pcm, (char *)paths[route],
                           SND_PCM_OPEN_PLAYBACK | SND_PCM_OPEN_NONBLOCK);
    if (rc < 0) {
        return failed(s, "open_name", rc);
    }
    fd = snd_pcm_file_descriptor(s->pcm, SND_PCM_CHANNEL_PLAYBACK);
    if (fd < 0) {
        return failed(s, "file_descriptor", fd);
    }
    flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
        return failed(s, "cloexec", errno);
    }
    rc = snd_pcm_nonblock_mode(s->pcm, 1);
    if (rc < 0) {
        return failed(s, "nonblock", rc);
    }
    /* Saved P5092 CQNXSoundIF disables mmap before plugin_params. Keep
     * partial-block buffering enabled for decoder units smaller than fragments. */
    errno = 0;
    {
        unsigned int return_mask = snd_pcm_plugin_set_disable(s->pcm, PLUGIN_DISABLE_MMAP);
        int call_errno = errno;
        cp_log_printf("audio_pcm_plugins route=%s disable_mask=0x%x mmap=disabled "
                      "partial_blocks=enabled return_mask=0x%x call_errno=%d\n",
                      paths[route], (unsigned)PLUGIN_DISABLE_MMAP, return_mask, call_errno);
    }
    memset(&capabilities, 0, sizeof(capabilities));
    caps_result = pcm_diagnostics(s, paths[route], "before_params", &capabilities);
    limit =
        (uint64_t)f.rate * PCM_OUTPUT_FRAGMENT_LIMIT_MS / PCM_OUTPUT_MS_PER_SECOND * s->frame_bytes;
    minimum = s->frame_bytes;
    maximum = limit;
    alignment = s->frame_bytes;
    if (caps_result >= 0) {
        if (capabilities.min_fragment_size <= 0 ||
            capabilities.max_fragment_size < capabilities.min_fragment_size ||
            capabilities.fragment_align < 0 || capabilities.max_buffer_size < 0) {
            return failed(s, "capabilities_fragment", EINVAL);
        }
        minimum = (unsigned)capabilities.min_fragment_size;
        if ((uint64_t)capabilities.max_fragment_size < maximum) {
            maximum = (unsigned)capabilities.max_fragment_size;
        }
        alignment = fragment_alignment(s->frame_bytes, (unsigned)capabilities.fragment_align);
    }
    selected = (unsigned)fragment;
    if (selected < minimum) {
        selected = minimum;
    }
    if (selected > maximum) {
        selected = maximum;
    }
    selected = (selected + alignment - 1u) / alignment * alignment;
    if (selected > maximum) {
        selected = maximum / alignment * alignment;
    }
    if (selected < minimum || selected > maximum) {
        return failed(s, "capabilities_fragment", EINVAL);
    }
    fragment = (int)selected;
    if (caps_result >= 0 && capabilities.max_buffer_size) {
        unsigned capacity = (unsigned)capabilities.max_buffer_size / (unsigned)fragment;
        if (!capacity) {
            return failed(s, "capabilities_buffer", EINVAL);
        }
        if (capacity < (unsigned)fragments_max) {
            fragments_max = (int)capacity;
        }
    }
    cp_log_printf("audio_pcm_fragment route=%s source=%s selected_bytes=%d "
                  "alignment_bytes=%llu policy_limit_bytes=%llu fragments_max=%d\n",
                  paths[route], caps_result >= 0 ? "capabilities" : "fallback_policy", fragment,
                  (unsigned long long)alignment, (unsigned long long)limit, fragments_max);
    memset(&params, 0, sizeof(params));
    params.channel = SND_PCM_CHANNEL_PLAYBACK;
    params.mode = SND_PCM_MODE_BLOCK;
    /* Phone fragments observed on P5092 are 16 ms, shorter than a 20-ms Opus
     * unit. Starting on the first fragment underruns before the next unit.
     * FULL also keeps reprepare stopped until the negotiated buffer refills. */
    params.start_mode = route == PCM_OUTPUT_MEDIA || route == PCM_OUTPUT_PHONE ? SND_PCM_START_FULL
                                                                               : SND_PCM_START_DATA;
    params.stop_mode = SND_PCM_STOP_STOP;
    params.format.interleave = 1;
    params.format.format = encoding;
    params.format.rate = f.rate;
    params.format.voices = f.channels;
    params.buf.block.frag_size = fragment;
    params.buf.block.frags_min = 1;
    params.buf.block.frags_max = fragments_max;
    cp_log_printf("audio_pcm_request route=%s channel=%d mode=%d start=%d stop=%d "
                  "interleave=%d encoding=%d endian=%s rate=%d voices=%d "
                  "fragment_bytes=%d fragments_min=%d fragments_max=%d mixer_subchannel=empty\n",
                  paths[route], params.channel, params.mode, params.start_mode, params.stop_mode,
                  params.format.interleave, encoding, big_endian ? "BE" : "LE", params.format.rate,
                  params.format.voices, params.buf.block.frag_size, params.buf.block.frags_min,
                  params.buf.block.frags_max);
    errno = 0;
    rc = snd_pcm_plugin_params(s->pcm, &params);
    if (rc < 0) {
        int call_errno = errno;
        cp_log_printf("audio_pcm_params_failed route=%s result=%d call_errno=%d "
                      "why_failed=%u why=%s\n",
                      paths[route], rc, call_errno, (unsigned)params.why_failed,
                      params_failure_name(params.why_failed));
        pcm_diagnostics(s, paths[route], "params_failed", NULL);
        errno = call_errno;
        return failed(s, "params", rc);
    }
    memset(&setup, 0, sizeof(setup));
    setup.channel = SND_PCM_CHANNEL_PLAYBACK;
    rc = snd_pcm_plugin_setup(s->pcm, &setup);
    if (rc < 0) {
        return failed(s, "setup", rc);
    }
    cp_log_printf("audio_pcm_negotiated route=%s mode=%d interleave=%d encoding=%d rate=%d "
                  "voices=%d fragment_bytes=%d fragments=%d wakeup_min=%d wakeup_max=%d\n",
                  paths[route], setup.mode, setup.format.interleave, setup.format.format,
                  setup.format.rate, setup.format.voices, setup.buf.block.frag_size,
                  setup.buf.block.frags, setup.buf.block.frags_min, setup.buf.block.frags_max);
    if (setup.mode != SND_PCM_MODE_BLOCK || !setup.format.interleave ||
        setup.format.format != encoding || setup.format.rate != (int)f.rate ||
        setup.format.voices != (int)f.channels || setup.buf.block.frag_size <= 0 ||
        (uint64_t)setup.buf.block.frag_size > limit ||
        (uint64_t)setup.buf.block.frag_size % alignment || setup.buf.block.frags < 1 ||
        setup.channel != SND_PCM_CHANNEL_PLAYBACK) {
        return failed(s, "negotiated_format", EINVAL);
    }
    /* Request capabilities describe requested geometry, not a lower bound on
     * the plugin-aware setup. Validate actual total capacity independently. */
    buffer_bytes = (uint64_t)(unsigned)setup.buf.block.frag_size * (unsigned)setup.buf.block.frags;
    buffer_limit =
        (uint64_t)f.rate * PCM_OUTPUT_BUFFER_LIMIT_MS / PCM_OUTPUT_MS_PER_SECOND * s->frame_bytes;
    if (caps_result >= 0 && capabilities.max_buffer_size > 0 &&
        (uint64_t)capabilities.max_buffer_size < buffer_limit) {
        buffer_limit = (unsigned)capabilities.max_buffer_size;
    }
    cp_log_printf("audio_pcm_buffer route=%s actual_bytes=%llu limit_bytes=%llu "
                  "capacity_ms=%llu policy_limit_ms=%u accepted=%d\n",
                  paths[route], (unsigned long long)buffer_bytes, (unsigned long long)buffer_limit,
                  (unsigned long long)(buffer_bytes * PCM_OUTPUT_MS_PER_SECOND /
                                       ((uint64_t)f.rate * s->frame_bytes)),
                  PCM_OUTPUT_BUFFER_LIMIT_MS, buffer_bytes <= buffer_limit);
    if (buffer_bytes > buffer_limit) {
        return failed(s, "negotiated_buffer", EINVAL);
    }
    s->fragment_bytes = (unsigned)setup.buf.block.frag_size;
    s->buffer_bytes = (unsigned)buffer_bytes;
    s->buffer_ms =
        (unsigned)(buffer_bytes * PCM_OUTPUT_MS_PER_SECOND / ((uint64_t)f.rate * s->frame_bytes));
    rc = snd_pcm_plugin_prepare(s->pcm, SND_PCM_CHANNEL_PLAYBACK);
    if (rc < 0) {
        return failed(s, "prepare", rc);
    }
    s->prepared = 1;
    s->operation = "ready";
    pcm_output_snapshot(s, "after_prepare");
    return 1;
}
static int playback_status(const struct pcm_output *s, snd_pcm_channel_status_t *status) {
    memset(status, 0, sizeof(*status));
    status->channel = SND_PCM_CHANNEL_PLAYBACK;
    return snd_pcm_plugin_status(s->pcm, status);
}
int pcm_output_underrun(const struct pcm_output *s) {
    snd_pcm_channel_status_t status;
    int saved = errno;
    int underrun = s->prepared && snd_pcm_plugin_status && playback_status(s, &status) >= 0 &&
                   status.status == SND_PCM_STATUS_UNDERRUN;
    errno = saved;
    return underrun;
}
/* Only confirmed underrun is recoverable. Never replay an accepted prefix:
 * plugin/driver buffers may lose their accepted tail during reprepare. */
static int recover_underrun(struct pcm_output *s) {
    snd_pcm_channel_status_t status;
    int rc, saved = errno;
    if (!snd_pcm_plugin_status) {
        return failed(s, "underrun_status_unavailable", EIO);
    }
    rc = playback_status(s, &status);
    cp_log_printf("audio_pcm_recovery route=%s stage=check result=%d state=%d "
                  "recoveries=%u pending_bytes=%lu offset_bytes=%lu\n",
                  s->route_path, rc, rc >= 0 ? status.status : -1, s->underrun_recoveries,
                  (unsigned long)(s->pending - s->offset), (unsigned long)s->offset);
    if (rc < 0) {
        return failed(s, "underrun_status", rc);
    }
    if (status.status != SND_PCM_STATUS_UNDERRUN) {
        return failed(s, "write_not_underrun", EIO);
    }
    if (s->underrun_streak >= PCM_OUTPUT_UNDERRUN_RECOVERIES_MAX) {
        return failed(s, "underrun_limit", EIO);
    }
    rc = snd_pcm_plugin_prepare(s->pcm, SND_PCM_CHANNEL_PLAYBACK);
    cp_log_printf("audio_pcm_recovery route=%s stage=prepare result=%d attempt=%u\n", s->route_path,
                  rc, s->underrun_recoveries + 1u);
    if (rc < 0) {
        return failed(s, "underrun_prepare", rc);
    }
    ++s->underrun_recoveries;
    ++s->underrun_streak;
    s->recovery_bytes = 0;
    pcm_output_snapshot(s, "after_reprepare");
    errno = saved;
    return 1;
}
int pcm_output_sink(void *context, const unsigned char *bytes, size_t n,
                    const struct wac_packet *packet) {
    struct pcm_output *s = context;
    ssize_t written;
    int saved;
    if (!s || !s->pcm || !s->prepared) {
        return -1;
    }
    if (!bytes || !packet || !n || n > sizeof(s->bytes) || n % s->frame_bytes) {
        failed(s, "packet", EINVAL);
        return -1;
    }
    if (!s->pending) {
        memcpy(s->bytes, bytes, n);
        s->pending = n;
        s->offset = 0;
        s->nonce = packet->nonce;
    } else if (n != s->pending || packet->nonce != s->nonce || memcmp(bytes, s->bytes, n)) {
        failed(s, "pending_packet_changed", EINVAL);
        return -1;
    }
    errno = 0;
    written = snd_pcm_plugin_write(s->pcm, s->bytes + s->offset, s->pending - s->offset);
    saved = errno;
    ++s->write_calls;
    s->last_write_request = s->pending - s->offset;
    s->last_write_result = written;
    s->last_write_errno = saved;
    if (written < 0) {
        if (written == -EAGAIN || (written == -1 && (saved == EAGAIN || saved == EWOULDBLOCK))) {
            ++s->write_eagain;
            if (!s->first_block_reported) {
                s->first_block_reported = 1;
                pcm_output_snapshot(s, "first_backpressure");
            }
            return 0;
        }
        if (written == -1 && saved == EINTR) {
            ++s->write_eintr;
            return 0;
        }
        pcm_output_snapshot(s, "write_failed");
        if (written == -EIO || (written == -1 && saved == EIO)) {
            return recover_underrun(s) ? 0 : -1;
        }
        failed(s, "write", written == -1 ? saved : (int)written);
        return -1;
    }
    if ((size_t)written > s->pending - s->offset || (size_t)written % s->frame_bytes) {
        pcm_output_snapshot(s, "write_length_failed");
        failed(s, "write_length", EINVAL);
        return -1;
    }
    if (!written) {
        ++s->write_zero;
        if (!s->first_block_reported) {
            s->first_block_reported = 1;
            pcm_output_snapshot(s, "first_backpressure");
        }
        if (saved == EIO) {
            return recover_underrun(s) ? 0 : -1;
        }
        return 0;
    }
    if ((size_t)written < s->last_write_request) {
        ++s->write_partial;
    }
    s->driver_bytes += (uint64_t)written;
    if (s->underrun_streak) {
        s->recovery_bytes += (uint64_t)written;
        /* Successful refill of a negotiated buffer ends this recovery episode.
         * Keep lifetime telemetry, but do not exhaust it on unrelated gaps. */
        if (s->buffer_bytes && s->recovery_bytes >= s->buffer_bytes) {
            cp_log_printf("audio_pcm_recovery route=%s stage=refilled bytes=%llu recoveries=%u\n",
                          s->route_path, (unsigned long long)s->recovery_bytes,
                          s->underrun_recoveries);
            s->underrun_streak = 0;
            s->recovery_bytes = 0;
        }
    }
    s->offset += (size_t)written;
    if (!s->first_write_reported) {
        s->first_write_reported = 1;
        pcm_output_snapshot(s, "first_write");
    }
    if (s->offset < s->pending) {
        return 0;
    }
    crypto_wipe(s->bytes, s->pending);
    s->pending = s->offset = 0;
    return 1;
}
