#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../src/common/async_log.h"
#include "../src/carplay_audio_service/pcm_output.h"
struct snd_pcm {
    int fd;
    unsigned disabled;
    int state;
} device;
static snd_pcm_channel_params_t requested;
static unsigned drained, closed, flushed, changed, blocked, broken, bytes_written;
static int drain_error, open_error, params_error, flush_error, prepare_error, status_error,
    underrun;
static unsigned prepares;
static unsigned diagnostics_calls, plugin_return_mask;
static int caps_enabled, setup_fragment, setup_fragments = 4;
static snd_pcm_channel_info_t caps;
int snd_pcm_open_name(snd_pcm_t **out, char *name, int mode) {
    assert(!strcmp(name, "mpl5_dio_ent"));
    assert(mode == (SND_PCM_OPEN_PLAYBACK | SND_PCM_OPEN_NONBLOCK));
    if (open_error) {
        return -EIO;
    }
    device.fd = open("/dev/null", O_WRONLY);
    device.disabled = 0;
    device.state = SND_PCM_STATUS_NOTREADY;
    assert(device.fd >= 0);
    *out = &device;
    return 0;
}
int snd_pcm_file_descriptor(snd_pcm_t *p, int channel) {
    assert(!channel);
    return p->fd;
}
int snd_pcm_close(snd_pcm_t *p) {
    closed++;
    close(p->fd);
    return 0;
}
int snd_pcm_nonblock_mode(snd_pcm_t *p, int mode) {
    (void)p;
    assert(mode == 1);
    return 0;
}
int snd_pcm_plugin_params(snd_pcm_t *p, snd_pcm_channel_params_t *params) {
    assert(p->disabled == 2);
    requested = *params;
    assert(!params->why_failed);
    if (params_error) {
        params->why_failed = SND_PCM_PARAMS_BAD_RATE;
        errno = EACCES;
        return -ENOENT;
    }
    return 0;
}
unsigned int snd_pcm_plugin_set_disable(snd_pcm_t *p, unsigned mask) {
    assert(mask == 2 && !(mask & PLUGIN_DISABLE_BUFFER_PARTIAL_BLOCKS));
    p->disabled = mask;
    return plugin_return_mask;
}
int snd_pcm_plugin_info(snd_pcm_t *p, snd_pcm_channel_info_t *info) {
    (void)p;
    assert(info->channel == SND_PCM_CHANNEL_PLAYBACK && !info->flags);
    ++diagnostics_calls;
    errno = EIO; /* Diagnostics must not overwrite the original call error. */
    if (caps_enabled) {
        *info = caps;
        return 0;
    }
    return -EIO;
}
int snd_pcm_plugin_status(snd_pcm_t *p, snd_pcm_channel_status_t *status) {
    (void)p;
    assert(status->channel == SND_PCM_CHANNEL_PLAYBACK && !status->count);
    ++diagnostics_calls;
    errno = EIO; /* Snapshot must preserve the write errno independently. */
    status->status = p->state;
    return status_error ? -EIO : 0;
}
int snd_pcm_plugin_setup(snd_pcm_t *p, snd_pcm_channel_setup_t *setup) {
    (void)p;
    setup->mode = requested.mode;
    setup->format = requested.format;
    if (changed) {
        setup->format.rate = 44100;
    }
    setup->buf.block.frag_size = requested.buf.block.frag_size;
    if (setup_fragment) {
        setup->buf.block.frag_size = setup_fragment;
    }
    setup->buf.block.frags = setup_fragments;
    return 0;
}
int snd_pcm_plugin_prepare(snd_pcm_t *p, int channel) {
    assert(!channel);
    ++prepares;
    if (prepare_error) {
        return -EIO;
    }
    p->state = SND_PCM_STATUS_PREPARED;
    return 0;
}
int snd_pcm_plugin_playback_drain(snd_pcm_t *p) {
    (void)p;
    drained++;
    return drain_error ? -EIO : 0;
}
int snd_pcm_plugin_flush(snd_pcm_t *p, int channel) {
    (void)p;
    assert(!channel);
    flushed++;
    return flush_error ? -EIO : 0;
}
ssize_t snd_pcm_plugin_write(snd_pcm_t *p, const void *bytes, size_t n) {
    const unsigned char *data = bytes;
    if (underrun) {
        p->state = SND_PCM_STATUS_UNDERRUN;
        errno = EIO;
        return underrun == 2 ? -EIO : 0;
    }
    if (blocked == 2) {
        return 0;
    }
    if (blocked == 3) {
        return -EAGAIN;
    }
    if (blocked == 4) {
        errno = EINTR;
        return -1;
    }
    if (blocked) {
        errno = EAGAIN;
        return -1;
    }
    if (broken) {
        return broken == 2 ? -EIO : -EPIPE;
    }
    assert(n >= 4 && data[0] == (unsigned char)bytes_written);
    bytes_written += 4;
    return 4;
}
int main(void) {
    FILE *log = tmpfile();
    char logged[65536];
    size_t logged_n;
    assert(log && !cp_log_start(fileno(log), "QNX_TEST"));
    struct pcm_output out;
    struct wac_packet packet;
    unsigned char pcm[16];
    unsigned i;
    memset(&packet, 0, sizeof(packet));
    packet.nonce = 9;
    for (i = 0; i < 16; i++) {
        pcm[i] = (unsigned char)i;
    }
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, -1) && closed == 0);
    open_error = 1;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0) && closed == 0);
    open_error = 0;
    params_error = 1;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0) && closed == 1);
    assert(out.error == -ENOENT && !strcmp(out.operation, "params") && diagnostics_calls == 5);
    params_error = 0;
    changed = 1;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0) &&
           !strcmp(out.operation, "negotiated_format") && closed == 2);
    changed = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 1));
    assert(requested.format.format == SND_PCM_SFMT_S16_BE && requested.buf.block.frag_size == 1920);
    unsigned playback_diagnostics = diagnostics_calls;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == 0 && bytes_written == 4);
    blocked = 1;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == 0 && bytes_written == 4);
    assert(out.write_eagain == 1 && out.last_write_errno == EAGAIN && errno == EAGAIN);
    {
        unsigned before = diagnostics_calls;
        for (i = 0; i < 10; ++i) {
            assert(!pcm_output_sink(&out, pcm, 16, &packet));
        }
        assert(diagnostics_calls == before); /* No status/log on every retry. */
    }
    blocked = 2;
    assert(!pcm_output_sink(&out, pcm, 16, &packet) && out.write_zero == 1);
    blocked = 3;
    assert(!pcm_output_sink(&out, pcm, 16, &packet) && out.write_eagain == 12);
    blocked = 4;
    assert(!pcm_output_sink(&out, pcm, 16, &packet) && out.write_eintr == 1);
    errno = ERANGE;
    pcm_output_snapshot(&out, "driver_stall");
    assert(errno == ERANGE && out.pending == 16 && out.offset == 4 && out.driver_bytes == 4);
    pcm_output_snapshot(&out, "periodic");
    assert(diagnostics_calls == playback_diagnostics); /* No driver queries during playback. */
    blocked = 0;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == 0);
    assert(pcm_output_sink(&out, pcm, 16, &packet) == 0);
    assert(pcm_output_sink(&out, pcm, 16, &packet) == 1 && bytes_written == 16 && !out.pending &&
           !out.bytes[1]);
    flush_error = 1;
    pcm_output_close(&out);
    assert(closed == 3 && flushed == 1 && out.cleanup_error == -EIO);
    flush_error = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    broken = 1;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == -1 && out.error == -EPIPE && !out.pcm);
    broken = 0;
    bytes_written = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(!pcm_output_sink(&out, pcm, 16, &packet));
    packet.nonce++;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == -1 &&
           !strcmp(out.operation, "pending_packet_changed"));
    cp_log_puts(
        "QNX audio adapter mock: format negotiation, partial writes, EAGAIN, driver faults and "
        "cleanup PASS");
    cp_log_stop();
    rewind(log);
    logged_n = fread(logged, 1, sizeof(logged) - 1, log);
    logged[logged_n] = 0;
    assert(strstr(logged, "audio_pcm_failed route=mpl5_dio_ent operation=params error="));
    assert(strstr(logged, "result=-2 call_errno=13 why_failed=5 why=rate"));
    assert(strstr(logged, "audio_pcm_request route=mpl5_dio_ent"));
    assert(strstr(logged, "fragment_bytes=1920 fragments_min=1 fragments_max=4"));
    assert(strstr(logged, "stage=params_failed result=-5"));
    assert(strstr(logged, "audio_pcm_negotiated route=mpl5_dio_ent"));
    assert(!strstr(logged, "rate_min="));
    assert(strstr(logged, "stage=after_prepare prepared=1 calls=0"));
    assert(strstr(logged, "stage=first_write prepared=1 calls=1 driver_bytes=4"));
    assert(strstr(logged, "stage=first_backpressure prepared=1 calls=2"));
    assert(strstr(logged, "stage=driver_stall prepared=1 calls=15"));
    assert(strstr(logged, "eagain=12 eintr=1 zero=1 partial=1"));
    assert(strstr(logged, "pending_bytes=12 offset_bytes=4"));
    assert(strstr(logged, "stage=write_failed"));
    assert(strstr(logged, "disable_mask=0x2 mmap=disabled partial_blocks=enabled return_mask=0x0"));
    fclose(log);
    log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "CAPS_TEST"));
    /* Reprepare retains the unaccepted suffix, never repeats accepted bytes. */
    bytes_written = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(requested.start_mode == 2); /* literal pinned stock media mode */
    assert(!pcm_output_sink(&out, pcm, 16, &packet) && out.offset == 4);
    underrun = 1;
    unsigned before_prepare = prepares;
    assert(!pcm_output_sink(&out, pcm, 16, &packet));
    assert(prepares == before_prepare + 1 && out.underrun_recoveries == 1);
    assert(out.driver_bytes == 4 && out.offset == 4 && out.pending == 16);
    underrun = 0;
    while (!pcm_output_sink(&out, pcm, 16, &packet)) {
    }
    assert(bytes_written == 16 && out.driver_bytes == 16);
    pcm_output_close(&out);
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    underrun = 2; /* negative EIO also requires confirmed state */
    for (unsigned attempt = 0; attempt < PCM_OUTPUT_UNDERRUN_RECOVERIES_MAX; ++attempt) {
        assert(!pcm_output_sink(&out, pcm, 16, &packet));
    }
    assert(pcm_output_sink(&out, pcm, 16, &packet) == -1 && !out.pcm);
    assert(!strcmp(out.operation, "underrun_limit"));
    /* Separate recovered gaps must not consume a lifetime failure budget. */
    underrun = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    for (unsigned episode = 0; episode < PCM_OUTPUT_UNDERRUN_RECOVERIES_MAX + 2; ++episode) {
        underrun = 1;
        unsigned char refill[16];
        for (unsigned j = 0; j < sizeof(refill); ++j) {
            refill[j] = (unsigned char)(bytes_written + j);
        }
        packet.nonce++;
        assert(!pcm_output_sink(&out, refill, sizeof(refill), &packet));
        assert(out.underrun_streak == 1 && out.underrun_recoveries == episode + 1);
        underrun = 0;
        uint64_t start = out.driver_bytes;
        while (out.driver_bytes - start < out.buffer_bytes) {
            while (!pcm_output_sink(&out, refill, sizeof(refill), &packet)) {
            }
            packet.nonce++;
            for (unsigned j = 0; j < sizeof(refill); ++j) {
                refill[j] = (unsigned char)(bytes_written + j);
            }
        }
        assert(!out.underrun_streak && !out.recovery_bytes);
    }
    pcm_output_close(&out);
    underrun = 2;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    prepare_error = 1;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == -1 && !out.pcm);
    assert(!strcmp(out.operation, "underrun_prepare"));
    prepare_error = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    status_error = 1;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == -1 && !out.pcm);
    assert(!strcmp(out.operation, "underrun_status"));
    status_error = 0;
    underrun = 0;
    /* Zero/EIO without UNDERRUN must fail rather than reset an arbitrary state. */
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    broken = 2;
    assert(pcm_output_sink(&out, pcm, 16, &packet) == -1 && !out.pcm);
    assert(!strcmp(out.operation, "write_not_underrun"));
    broken = 0;
    /* SDK generations document old/new masks. Neither is an error code. */
    plugin_return_mask = 2;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    pcm_output_close(&out);
    cp_log_stop();
    rewind(log);
    logged_n = fread(logged, 1, sizeof(logged) - 1, log);
    logged[logged_n] = 0;
    assert(strstr(logged, "audio_pcm_failed route=mpl5_dio_ent operation=underrun_limit error="));
    assert(strstr(logged, "stage=prepare result=0 attempt=1"));
    assert(strstr(logged, "pending_bytes=12 offset_bytes=4"));
    fclose(log);
    log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "CAPS_TEST"));
    caps_enabled = 1;
    caps.min_fragment_size = caps.max_fragment_size = 6144;
    caps.fragment_align = 1;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(requested.buf.block.frag_size == 6144 && out.fragment_bytes == 6144);
    pcm_output_close(&out);
    caps.min_fragment_size = 6145;
    caps.max_fragment_size = 7000;
    caps.fragment_align = 16;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(requested.buf.block.frag_size == 6160);
    pcm_output_close(&out);
    caps.min_fragment_size = 1;
    caps.max_fragment_size = 1900;
    caps.fragment_align = 16;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(requested.buf.block.frag_size == 1888);
    pcm_output_close(&out);
    caps.min_fragment_size = caps.max_fragment_size = 6144;
    caps.fragment_align = 1;
    caps.max_buffer_size = 2 * 6144;
    setup_fragments = 2;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(requested.buf.block.frags_max == 2 && out.fragment_bytes == 6144);
    pcm_output_close(&out);
    setup_fragments = 4;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000,
                            0)); /* mock setup incorrectly grants four */
    assert(requested.buf.block.frags_max == 2 && !strcmp(out.operation, "negotiated_buffer"));
    caps.max_buffer_size = 6143;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(!strcmp(out.operation, "capabilities_buffer"));
    caps.max_buffer_size = 0;
    /* Drain the preceding capability cases before asserting these diagnostics.
     * A bounded logger may drop this test's burst regardless of PCM correctness. */
    cp_log_stop();
    assert(!cp_log_start(fileno(log), "CAPS_TEST"));
    /* Literal observed HU setup: request6144/max4, return3072/10. */
    setup_fragment = 3072;
    setup_fragments = 10;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(requested.buf.block.frag_size == 6144 && requested.buf.block.frags_max == 4);
    assert(out.prepared && out.fragment_bytes == 3072);
    pcm_output_close(&out);
    setup_fragments = 13; /* 208ms exceeds the separate 200ms capacity bound. */
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(!out.pcm && !strcmp(out.operation, "negotiated_buffer"));
    setup_fragment = 19200;
    setup_fragments = 2; /* exact 200ms limit */
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    pcm_output_close(&out);
    setup_fragments = 3;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    setup_fragment = 19204; /* individual fragment still bounded to100ms */
    setup_fragments = 1;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(!strcmp(out.operation, "negotiated_format"));
    setup_fragment = 3073; /* not PCM-frame aligned */
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    setup_fragment = -1;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    setup_fragment = 3072;
    setup_fragments = 0;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    setup_fragments = -1;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    setup_fragments = INT_MAX; /* product must not wrap */
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(!strcmp(out.operation, "negotiated_buffer"));
    caps.fragment_align = 16;
    setup_fragment = 3076; /* frame aligned, driver alignment violated */
    setup_fragments = 10;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    caps.fragment_align = 1;
    setup_fragments = 4;
    setup_fragment = 0;
    caps.min_fragment_size = 1024;
    caps.max_fragment_size = 8192;
    setup_fragment = 4096;
    assert(
        pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0)); /* bounded actual setup may differ */
    assert(requested.buf.block.frag_size == 1920 && out.fragment_bytes == 4096);
    pcm_output_close(&out);
    setup_fragment = 0;
    caps.min_fragment_size = caps.max_fragment_size = 6145;
    assert(
        !pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0)); /* no frame-aligned fragment exists */
    caps.min_fragment_size = caps.max_fragment_size = 19204;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0)); /* over 100ms policy bound */
    caps.min_fragment_size = 0;
    assert(!pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    caps.min_fragment_size = caps.max_fragment_size = 6144;
    setup_fragment = 3072;
    setup_fragments = 10;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    out.pending = 8;
    out.offset = 4;
    out.bytes[0] = 42;
    out.driver_bytes = 1234;
    unsigned old_flushes = flushed, old_drains = drained, old_prepares = prepares;
    assert(pcm_output_reset(&out));
    /* Rebuffer discards the driver queue; a blocking flush would play it out. */
    assert(drained == old_drains + 1 && flushed == old_flushes && prepares == old_prepares + 1);
    assert(!out.pending && !out.offset && !out.bytes[0] && out.prepared);
    assert(out.driver_bytes == 1234);
    drain_error = 1;
    assert(!pcm_output_reset(&out) && !out.pcm);
    assert(!strcmp(out.operation, "rebuffer_discard"));
    drain_error = 0;
    assert(pcm_output_open(&out, PCM_OUTPUT_MEDIA, 0x8000, 0));
    prepare_error = 1;
    assert(!pcm_output_reset(&out) && !out.pcm);
    assert(!strcmp(out.operation, "rebuffer_prepare"));
    prepare_error = 0;
    cp_log_stop();
    rewind(log);
    logged_n = fread(logged, 1, sizeof(logged) - 1, log);
    logged[logged_n] = 0;
    assert(strstr(
        logged,
        "actual_bytes=30720 limit_bytes=38400 capacity_ms=160 policy_limit_ms=200 accepted=1"));
    assert(strstr(
        logged,
        "actual_bytes=39936 limit_bytes=38400 capacity_ms=208 policy_limit_ms=200 accepted=0"));
    fclose(log);
    return 0;
}
