#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "microphone.h"
#include "../common/async_log.h"
#include "../../third_party/monocypher/monocypher.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
/* The capture path still works on firmware without the status API. */
#ifdef __APPLE__
#define MICROPHONE_OPTIONAL_API __attribute__((weak_import))
#else
#define MICROPHONE_OPTIONAL_API __attribute__((weak))
#endif
extern int snd_pcm_plugin_status(snd_pcm_t *, snd_pcm_channel_status_t *) MICROPHONE_OPTIONAL_API;
static uint64_t monotonic_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) < 0) {
        return 0;
    }
    return (uint64_t)t.tv_sec * WAM_MS_PER_SECOND + t.tv_nsec / 1000000u;
}
static uint64_t elapsed_ms(uint64_t started) {
    uint64_t ended = monotonic_ms();
    return started && ended >= started ? ended - started : 0;
}
static void capture_status(struct microphone *m, uint64_t now) {
    snd_pcm_channel_status_t status;
    int saved = errno;
    memset(&status, 0, sizeof(status));
    status.channel = SND_PCM_CHANNEL_CAPTURE;
    m->status_result = snd_pcm_plugin_status ? snd_pcm_plugin_status(m->pcm, &status) : -ENOTSUP;
    m->capture_state = m->status_result < 0 ? -1 : status.status;
    m->capture_count = m->status_result < 0 ? -1 : status.count;
    m->capture_free = m->status_result < 0 ? -1 : status.free;
    m->last_status_ms = now;
    m->status_sampled = 1;
    errno = saved;
}
void microphone_snapshot(const struct microphone *m, uint64_t now, const char *stage) {
    if (!m->pcm) {
        return;
    }
    long long status_age =
        m->status_sampled && now >= m->last_status_ms ? (long long)(now - m->last_status_ms) : -1;
    cp_log_printf(
        "microphone_timing stage=%s now_ms=%llu next_packet_ms=%llu "
        "progress_age_ms=%llu captured_samples=%llu partial_bytes=%u "
        "status_age_ms=%lld status_result=%d state=%d captured_bytes=%d free_bytes=%d "
        "recoveries=%llu skipped_frames=%llu discarded_partial_bytes=%llu "
        "read_max_ms=%llu reset_max_ms=%llu recovering=%u\n",
        stage, (unsigned long long)now, (unsigned long long)m->next_packet,
        (unsigned long long)(now >= m->progress ? now - m->progress : 0),
        (unsigned long long)m->samples, m->filled, status_age, m->status_result, m->capture_state,
        m->capture_count, m->capture_free, (unsigned long long)m->recoveries,
        (unsigned long long)m->skipped_frames, (unsigned long long)m->discarded_partial_bytes,
        (unsigned long long)m->read_max_ms, (unsigned long long)m->reset_max_ms, m->recovering);
}
static int failed(struct microphone *m, const char *operation, int error) {
    m->error = error < 0 ? -error : error;
    /* Logical deadlines have no syscall errno. Read/send errors log their own
     * captured return/errno separately, never the ambient EAGAIN from sockets. */
    cp_log_printf("microphone_failed operation=%s error=%d\n", operation, m->error);
    return 0;
}
/* Advance sampling time for deliberately discarded intervals, not sequence or
 * AEAD nonce. Those identify emitted packets and remain owned by the packetizer.
 * Rounding up drops the contaminated partial capture frame as a whole. */
static void skip_to(struct microphone *m, uint64_t now) {
    uint64_t frames =
        now > m->next_packet ? (now - m->next_packet + WAM_FRAME_MS - 1u) / WAM_FRAME_MS : 0;
    unsigned step = m->plain_pcm ? WAM_PCM_FRAME_SAMPLES : m->packetizer.rtp_samples;
    m->packetizer.timestamp += (uint32_t)(frames * step);
    m->skipped_frames += frames;
    m->next_packet = now;
}
static int recover_capture(struct microphone *m, uint64_t now, const char *reason) {
    uint64_t started = monotonic_ms(), duration;
    int rc, call_errno;
    const char *operation = "capture_flush";
    microphone_snapshot(m, now, reason);
    if (m->recovery_streak >= MICROPHONE_RECOVERIES_MAX) {
        return failed(m, "capture_recovery_limit", EIO);
    }
    errno = 0;
    rc = snd_pcm_plugin_flush(m->pcm, SND_PCM_CHANNEL_CAPTURE);
    call_errno = errno;
    if (rc >= 0) {
        operation = "capture_prepare";
        errno = 0;
        rc = snd_pcm_plugin_prepare(m->pcm, SND_PCM_CHANNEL_CAPTURE);
        call_errno = errno;
    }
    duration = elapsed_ms(started);
    if (duration > m->reset_max_ms) {
        m->reset_max_ms = duration;
    }
    cp_log_printf("microphone_recovery reason=%s result=%d call_errno=%d duration_ms=%llu\n",
                  reason, rc, rc < 0 ? call_errno : 0, (unsigned long long)duration);
    if (rc < 0) {
        return failed(m, operation, rc == -1 ? (call_errno ? call_errno : EIO) : rc);
    }
    if (m->encoder && opus_encoder_ctl(m->encoder, OPUS_RESET_STATE) != OPUS_OK) {
        return failed(m, "encoder_reset", EIO);
    }
    m->discarded_partial_bytes += m->filled;
    m->filled = 0;
    crypto_wipe(m->frame, sizeof(m->frame));
    now += duration;
    skip_to(m, now);
    if (!m->recovering) {
        m->recovery_deadline = now + WAM_CAPTURE_STALL_MS;
    }
    m->recovering = 1;
    ++m->recoveries;
    ++m->recovery_streak;
    /* Preparation may block; resume on the next loop pass with fresh time. */
    return 1;
}
void microphone_pause(struct microphone *m) {
    if (m->pcm) {
        int rc = snd_pcm_plugin_flush(m->pcm, SND_PCM_CHANNEL_CAPTURE);
        if (rc < 0) {
            cp_log_printf("microphone_cleanup operation=flush result=%d errno=%d\n", rc, errno);
        }
        rc = snd_pcm_close(m->pcm);
        if (rc < 0) {
            cp_log_printf("microphone_cleanup operation=close result=%d errno=%d\n", rc, errno);
        }
        m->pcm = NULL;
    }
    m->active = m->filled = m->recovering = m->recovery_streak = 0;
    crypto_wipe(m->frame, sizeof(m->frame));
}
void microphone_close(struct microphone *m) {
    microphone_pause(m);
    if (m->encoder) {
        opus_encoder_destroy(m->encoder);
    }
    if (m->fd >= 0) {
        close(m->fd);
    }
    crypto_wipe(m, sizeof(*m));
    m->fd = -1;
}
int microphone_open(struct microphone *m, const struct wai_configuration *c) {
    struct sockaddr_in address;
    int rc;
    memset(m, 0, sizeof(*m));
    m->fd = -1;
    if (!wam_rtp_rate(c->format) || !c->peer_data_port || c->peer_data_port > UINT16_MAX ||
        c->input != 1 ||
        (c->output_role != WAI_OUTPUT_DISCARD && c->output_role != WAI_OUTPUT_TELEPHONY)) {
        return failed(m, "configuration", EINVAL);
    }
    m->encoder = opus_encoder_create(WAM_RATE, WAM_CHANNELS, OPUS_APPLICATION_VOIP, &rc);
    if (!m->encoder) {
        return failed(m, "encoder_create", EIO);
    }
    if (opus_encoder_ctl(m->encoder, OPUS_SET_BITRATE(wam_bitrate(c->format))) != OPUS_OK ||
        opus_encoder_ctl(m->encoder, OPUS_SET_COMPLEXITY(WAM_COMPLEXITY)) != OPUS_OK ||
        opus_encoder_ctl(m->encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE)) != OPUS_OK) {
        return failed(m, "encoder_configure", EIO);
    }
    if (c->format == WAM_FORMAT_OPUS_16000_MONO &&
        opus_encoder_ctl(m->encoder, OPUS_SET_MAX_BANDWIDTH(OPUS_BANDWIDTH_WIDEBAND)) != OPUS_OK) {
        return failed(m, "encoder_bandwidth", EIO);
    }
    m->fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (m->fd < 0 || fcntl(m->fd, F_SETFL, O_NONBLOCK) < 0 ||
        fcntl(m->fd, F_SETFD, FD_CLOEXEC) < 0) {
        return failed(m, "socket", errno);
    }
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = c->bind_address;
    address.sin_port = htons((uint16_t)c->data_port);
    if (bind(m->fd, (struct sockaddr *)&address, sizeof(address))) {
        return failed(m, "bind", errno);
    }
    address.sin_addr.s_addr = c->peer_address;
    address.sin_port = htons((uint16_t)c->peer_data_port);
    memcpy(&m->peer, &address, sizeof(address));
    m->peer_bytes = sizeof(address);
    m->rate = WAM_RATE;
    m->frame_bytes = WAM_FRAME_BYTES;
    wam_init(&m->packetizer, c->key, c->format);
    return 1;
}
int microphone_open_pcm(struct microphone *m, const struct wai_pcm_configuration *c, int fd) {
    struct cp_ip_address peer;
    memset(m, 0, sizeof(*m));
    m->fd = -1;
    if (!c->peer_data_port ||
        !wai_pcm_geometry_valid(RX_STREAM_MAIN_AUDIO, c->format, c->role, c->peer_data_port) ||
        !cp_ip_decode(&peer, c->peer) || !cp_ip_valid(&peer, 0) ||
        !(m->peer_bytes = cp_ip_sockaddr(&peer, c->peer_data_port, &m->peer))) {
        return failed(m, "pcm_configuration", EINVAL);
    }
    m->fd = dup(fd);
    if (m->fd < 0 || fcntl(m->fd, F_SETFD, FD_CLOEXEC) < 0) {
        return failed(m, "pcm_socket", errno ? errno : EIO);
    }
    m->plain_pcm = 1;
    m->rate = WAM_PCM_RATE;
    m->frame_bytes = WAM_PCM_FRAME_BYTES;
    return 1;
}
int microphone_start(struct microphone *m, uint64_t now) {
    snd_pcm_channel_params_t params;
    snd_pcm_channel_setup_t setup;
    snd_pcm_channel_info_t info;
    unsigned fragment = m->frame_bytes;
    int rc, fd;
    rc = snd_pcm_open_name(&m->pcm, "mic2_dio", SND_PCM_OPEN_CAPTURE | SND_PCM_OPEN_NONBLOCK);
    if (rc < 0) {
        return failed(m, "open_mic2_dio", rc);
    }
    fd = snd_pcm_file_descriptor(m->pcm, SND_PCM_CHANNEL_CAPTURE);
    if (fd < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        return failed(m, "capture_descriptor", errno ? errno : EIO);
    }
    rc = snd_pcm_nonblock_mode(m->pcm, 1);
    if (rc < 0) {
        return failed(m, "nonblock", rc);
    }
    snd_pcm_plugin_set_disable(m->pcm, PLUGIN_DISABLE_MMAP);
    memset(&info, 0, sizeof(info));
    info.channel = SND_PCM_CHANNEL_CAPTURE;
    rc = snd_pcm_plugin_info(m->pcm, &info);
    cp_log_printf("microphone_capabilities result=%d fragment_min=%d fragment_max=%d "
                  "fragment_align=%d buffer_max=%d\n",
                  rc, info.min_fragment_size, info.max_fragment_size, info.fragment_align,
                  info.max_buffer_size);
    if (rc < 0 || info.min_fragment_size <= 0 || info.max_fragment_size < info.min_fragment_size ||
        info.fragment_align < 0 || info.max_buffer_size < 0) {
        return failed(m, "capture_capabilities", rc < 0 ? rc : EINVAL);
    }
    if (fragment < (unsigned)info.min_fragment_size) {
        fragment = (unsigned)info.min_fragment_size;
    }
    /* Compute an LCM with sample alignment, including odd driver alignments. */
    unsigned alignment = info.fragment_align ? (unsigned)info.fragment_align : WAC_PCM_SAMPLE_BYTES;
    if (alignment >
        m->rate * WAC_PCM_SAMPLE_BYTES * WAM_CAPTURE_BUFFER_MAX_MS / WAM_MS_PER_SECOND) {
        return failed(m, "capture_alignment", EINVAL);
    }
    if (alignment % WAC_PCM_SAMPLE_BYTES) {
        alignment *= WAC_PCM_SAMPLE_BYTES;
    }
    unsigned capacity =
        m->rate * WAC_PCM_SAMPLE_BYTES * WAM_CAPTURE_BUFFER_MAX_MS / WAM_MS_PER_SECOND;
    if (info.max_buffer_size && (unsigned)info.max_buffer_size < capacity) {
        capacity = (unsigned)info.max_buffer_size;
    }
    unsigned maximum = (unsigned)info.max_fragment_size;
    if (maximum > capacity) {
        maximum = capacity;
    }
    if (fragment > maximum) {
        fragment = maximum;
    }
    fragment = (fragment + alignment - 1u) / alignment * alignment;
    if (fragment > maximum) {
        fragment = maximum / alignment * alignment;
    }
    if (fragment < (unsigned)info.min_fragment_size || !fragment) {
        return failed(m, "capture_fragment", EINVAL);
    }
    memset(&params, 0, sizeof(params));
    params.channel = SND_PCM_CHANNEL_CAPTURE;
    params.mode = SND_PCM_MODE_BLOCK;
    params.start_mode = SND_PCM_START_DATA;
    params.stop_mode = SND_PCM_STOP_STOP;
    params.format.interleave = 1;
    params.format.format = SND_PCM_SFMT_S16_LE;
    params.format.rate = m->rate;
    params.format.voices = WAM_CHANNELS;
    params.buf.block.frag_size = (int)fragment;
    params.buf.block.frags_min = 1;
    unsigned policy_fragments = capacity / fragment;
    params.buf.block.frags_max = policy_fragments < WAM_CAPTURE_FRAGMENTS
                                     ? (int)policy_fragments
                                     : (int)WAM_CAPTURE_FRAGMENTS;
    if (!params.buf.block.frags_max) {
        return failed(m, "capture_buffer", EINVAL);
    }
    cp_log_printf("microphone_fragment selected_bytes=%u alignment_bytes=%u fragments_max=%d\n",
                  fragment, alignment, params.buf.block.frags_max);
    rc = snd_pcm_plugin_params(m->pcm, &params);
    if (rc < 0) {
        return failed(m, "capture_params", rc);
    }
    memset(&setup, 0, sizeof(setup));
    setup.channel = SND_PCM_CHANNEL_CAPTURE;
    rc = snd_pcm_plugin_setup(m->pcm, &setup);
    if (rc < 0) {
        return failed(m, "capture_setup", rc);
    }
    if (setup.channel != SND_PCM_CHANNEL_CAPTURE || setup.mode != SND_PCM_MODE_BLOCK ||
        !setup.format.interleave || setup.format.rate != (int)m->rate ||
        setup.format.voices != WAM_CHANNELS || setup.format.format != SND_PCM_SFMT_S16_LE ||
        setup.buf.block.frag_size <= 0 || setup.buf.block.frags <= 0 ||
        (unsigned)setup.buf.block.frag_size % WAC_PCM_SAMPLE_BYTES ||
        (uint64_t)setup.buf.block.frag_size * setup.buf.block.frags > capacity) {
        return failed(m, "capture_negotiated_format", EINVAL);
    }
    rc = snd_pcm_plugin_prepare(m->pcm, SND_PCM_CHANNEL_CAPTURE);
    if (rc < 0) {
        return failed(m, "capture_prepare", rc);
    }
    m->active = 1;
    m->progress = m->next_packet = now;
    m->status_sampled = 0;
    m->last_status_ms = 0;
    m->status_result = m->capture_state = m->capture_count = m->capture_free = -1;
    cp_log_printf("microphone_ready route=mic2_dio rate=%u channels=%u frame_ms=%u "
                  "rtp_samples=%u fragment_bytes=%d fragments=%d\n",
                  m->rate, WAM_CHANNELS, WAM_FRAME_MS,
                  m->plain_pcm ? WAM_PCM_FRAME_SAMPLES : m->packetizer.rtp_samples,
                  setup.buf.block.frag_size, setup.buf.block.frags);
    return 1;
}
int microphone_tick(struct microphone *m, uint64_t now) {
    unsigned char body[WAM_OPUS_MAX_BYTES], wire[WAM_WIRE_MAX_BYTES];
    opus_int16 samples[WAM_FRAME_SAMPLES];
    ssize_t got, sent;
    int encoded;
    size_t bytes;
    if (!m->active) {
        return failed(m, "inactive", EINVAL);
    }
    if (m->recovering && now >= m->recovery_deadline) {
        microphone_snapshot(m, now, "recovery_stall");
        return failed(m, "capture_recovery_stall", ETIMEDOUT);
    }
    if (!m->recovering && now > m->next_packet &&
        now - m->next_packet > WAM_CAPTURE_BUFFER_MAX_MS) {
        return recover_capture(m, now, "service_backlog");
    }
    /* Read fragments to complete frames without adding a new 20 ms pause
     * after every short read. Bound both CPU work and catch-up packets. */
    unsigned attempts = 0, packets = 0;
    while (now >= m->next_packet && attempts < WAM_READ_ATTEMPTS_PER_TICK &&
           packets < WAM_PACKETS_PER_TICK) {
        ++attempts;
        uint64_t read_at = monotonic_ms();
        errno = 0;
        got = snd_pcm_plugin_read(m->pcm, m->frame + m->filled, m->frame_bytes - m->filled);
        int read_errno = errno;
        uint64_t duration = elapsed_ms(read_at);
        if (duration > m->read_max_ms) {
            m->read_max_ms = duration;
        }
        now += duration;
        if (got <= 0) {
            if (got == 0 ||
                (got < 0 && got != -EAGAIN && got != -EINTR &&
                 !(got == -1 &&
                   (read_errno == EAGAIN || read_errno == EWOULDBLOCK || read_errno == EINTR))) ||
                now - m->last_status_ms >= WAM_FRAME_MS) {
                capture_status(m, now);
                if (m->status_result >= 0 && m->capture_state == SND_PCM_STATUS_OVERRUN) {
                    return recover_capture(m, now, "driver_overrun");
                }
            }
            if (got == 0 || got == -EAGAIN || got == -EINTR ||
                (got == -1 &&
                 (read_errno == EAGAIN || read_errno == EWOULDBLOCK || read_errno == EINTR))) {
                if (!m->recovering && now - m->progress >= WAM_CAPTURE_STALL_MS) {
                    microphone_snapshot(m, now, "capture_stall");
                    return failed(m, "capture_stall", ETIMEDOUT);
                }
                return 1;
            }
            cp_log_printf("microphone_read result=%ld call_errno=%d state=%d status_result=%d\n",
                          (long)got, read_errno, m->capture_state, m->status_result);
            return failed(m, "capture_read",
                          got == -1 ? (read_errno ? read_errno : EIO) : (int)got);
        }
        if ((size_t)got > m->frame_bytes - m->filled || got % WAC_PCM_SAMPLE_BYTES) {
            return failed(m, "capture_read_size", EPROTO);
        }
        m->filled += (unsigned)got;
        m->progress = now;
        if (m->recovering && now >= m->recovery_deadline) {
            return failed(m, "capture_recovery_stall", ETIMEDOUT);
        }
        if (!m->recovering && now > m->next_packet &&
            now - m->next_packet > WAM_CAPTURE_BUFFER_MAX_MS) {
            return recover_capture(m, now, "read_backlog");
        }
        if (m->filled != m->frame_bytes) {
            continue;
        }
        if (m->recovering) {
            skip_to(m, now);
            m->recovering = m->recovery_streak = 0;
        }
        if (m->plain_pcm) {
            bytes = wam_pcm_packet(&m->packetizer, m->frame, m->frame_bytes, wire, sizeof(wire));
        } else {
            for (unsigned i = 0; i < WAM_FRAME_SAMPLES; ++i) {
                samples[i] = (opus_int16)((unsigned)m->frame[i * WAC_PCM_SAMPLE_BYTES] |
                                          (unsigned)m->frame[i * WAC_PCM_SAMPLE_BYTES + 1u] << 8);
            }
            encoded = opus_encode(m->encoder, samples, WAM_FRAME_SAMPLES, body, sizeof(body));
            crypto_wipe(samples, sizeof(samples));
            crypto_wipe(m->frame, sizeof(m->frame));
            m->filled = 0;
            if (encoded <= 0) {
                return failed(m, "encode", EILSEQ);
            }
            bytes = wam_seal(&m->packetizer, body, (size_t)encoded, wire, sizeof(wire));
            crypto_wipe(body, sizeof(body));
        }
        crypto_wipe(m->frame, sizeof(m->frame));
        m->filled = 0;
        if (!bytes) {
            return failed(m, "packet_seal", EOVERFLOW);
        }
        sent = sendto(m->fd, wire, bytes, 0, (struct sockaddr *)&m->peer, m->peer_bytes);
        crypto_wipe(wire, sizeof(wire));
        ++packets;
        m->samples += m->frame_bytes / WAC_PCM_SAMPLE_BYTES;
        m->next_packet += WAM_FRAME_MS; /* Keep the capture timeline across late/partial reads. */
        if (sent == (ssize_t)bytes) {
            ++m->packets;
            m->bytes += bytes;
        } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ||
                                errno == ENOBUFS)) {
            ++m->drops;
        } else {
            return failed(m, "send", sent < 0 ? errno : EIO);
        }
    }
    return 1;
}
