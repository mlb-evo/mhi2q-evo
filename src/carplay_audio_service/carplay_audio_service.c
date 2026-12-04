#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../common/async_log.h"
#include "../common/wireless_audio/audio_ipc.h"
#include "audio_session.h"
#include "aac_decoder.h"
#include "buffered_session.h"
#include "pcm_playout.h"
#include "speech_playout.h"
#include "microphone.h"
#include "../../third_party/monocypher/monocypher.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
/* Local diagnostic cadence of the realtime PCM timing/write lines. */
#define WAS_PCM_REPORT_MS 30000u
struct media_state {
    struct aac_decoder decoder;
    struct pcm_playout playout;
    unsigned anchored, gap_reported;
    uint32_t expected;
    uint64_t samples, now, gap_samples;
    int error;
};
/* Called only for authenticated, timestamp-ordered units by was_tick. */
static int decode_unit(void *context, const unsigned char *unit, size_t size,
                       const struct wac_packet *packet) {
    struct media_state *m = context;
    struct pcm_slot *slot;
    unsigned decoded;
    if (m->playout.count == WAI_PCM_SLOTS) {
        return 0;
    }
    if (!size || (m->anchored && wai_difference(packet->timestamp, m->expected) < 0)) {
        m->error = EPROTO;
        return -1;
    }
    if (m->anchored && packet->timestamp != m->expected) {
        uint32_t gap = (uint32_t)wai_difference(packet->timestamp, m->expected);
        if (gap > WAI_MEDIA_GAP_MAX_SAMPLES) {
            m->error = EPROTO;
            return -1;
        }
        if (!m->gap_reported && m->playout.started && !m->playout.count &&
            gap > WAI_START_FRAMES * WAC_AAC_FRAME_SAMPLES &&
            (uint64_t)gap * WAS_MS_PER_SECOND >
                (uint64_t)m->playout.output.buffer_ms * WAC_MEDIA_RATE &&
            pcm_output_underrun(&m->playout.output)) {
            /* The missing interval already passed in the driver. Put fresh PCM
             * first and let the existing write path prepare and refill it. */
            cp_log_printf("audio_helper gap_samples=%u action=resume_live mono_ms=%llu\n", gap,
                          (unsigned long long)m->now);
            aac_decoder_reset(&m->decoder);
            m->playout.origin = packet->timestamp;
            m->playout.play_at = m->playout.progress = m->now;
            gap = 0;
        }
        if (gap && !m->gap_reported) {
            cp_log_printf("audio_helper gap_samples=%u action=fdk_conceal\n", gap);
        }
        m->gap_reported = gap != 0;
        while (gap && m->playout.count < WAI_PCM_SLOTS) {
            unsigned samples = gap > WAC_AAC_FRAME_SAMPLES ? WAC_AAC_FRAME_SAMPLES : gap;
            slot = &m->playout.slots[(m->playout.head + m->playout.count) % WAI_PCM_SLOTS];
            memset(slot, 0, sizeof(*slot));
            if (samples == WAC_AAC_FRAME_SAMPLES &&
                aac_decoder_conceal(&m->decoder, slot->bytes) != samples) {
                m->error = EILSEQ;
                return -1;
            }
            /* A fractional timestamp gap is not a full missing AAC unit.
             * Retain decoder history and pad only that PCM fraction. */
            slot->packet = *packet;
            slot->packet.timestamp = m->expected;
            slot->packet.samples = samples;
            slot->packet.bytes = samples * WAC_MEDIA_CHANNELS * WAC_PCM_SAMPLE_BYTES;
            m->expected += samples;
            m->gap_samples += samples;
            ++m->playout.count;
            gap -= samples;
        }
        if (gap || m->playout.count == WAI_PCM_SLOTS) {
            return 0;
        }
    }
    m->gap_reported = 0;
    slot = &m->playout.slots[(m->playout.head + m->playout.count) % WAI_PCM_SLOTS];
    decoded = aac_decoder_decode(&m->decoder, unit, size, slot->bytes);
    if (!decoded) {
        m->error = EILSEQ;
        return -1;
    }
    slot->packet = *packet;
    slot->packet.samples = decoded;
    slot->packet.bytes = decoded * WAC_MEDIA_CHANNELS * WAC_PCM_SAMPLE_BYTES;
    m->expected = packet->timestamp + decoded;
    m->anchored = 1;
    m->samples += decoded;
    if (!m->playout.count && !m->playout.started) {
        m->playout.first = m->now;
    }
    ++m->playout.count;
    return 1;
}
/* Stale media rebuffer from was_tick: the session discards late backlog and
 * re-anchors, so decoded PCM, driver backlog and AAC history are revoked
 * together. The next unit re-anchors decoder gap tracking. */
static int media_reset(void *context) {
    struct media_state *m = context;
    cp_log_printf("audio_media_rebuffer queued_pcm=%u started=%u driver_bytes=%llu "
                  "gap_samples=%llu\n",
                  m->playout.count, m->playout.started,
                  (unsigned long long)m->playout.output.driver_bytes,
                  (unsigned long long)m->gap_samples);
    if (m->playout.output.prepared) {
        if (!pcm_playout_reset(&m->playout)) {
            m->error = m->playout.error;
            return 0;
        }
    } else {
        pcm_playout_discard(&m->playout);
    }
    aac_decoder_reset(&m->decoder);
    m->anchored = m->gap_reported = 0;
    m->expected = 0;
    return 1;
}
struct service_lane {
    struct microphone microphone;
    struct speech_state speech;
    struct was_session session;
    struct pcm_playout playout;
    struct wai_pcm_configuration pcm_config;
    unsigned pcm_configured, capture_paused, buffered;
    int control_fd;
    unsigned active, enabled, terminal_pending, anchor_reported, input, output_role;
    uint64_t generation, last_generation, discarded_bytes, controls;
    struct wai_message terminal;
};
struct audio_service {
    unsigned status_lane;
    struct service_lane lanes[WAI_LANES];
    struct media_state media;
    struct buffered_session buffered;
};
static volatile sig_atomic_t stopping;
static void stop_signal(int n) {
    (void)n;
    stopping = 1;
}
static uint64_t now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        return 0;
    }
    return (uint64_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u;
}
static int discard_pcm(void *context, const unsigned char *pcm, size_t size,
                       const struct wac_packet *packet) {
    struct service_lane *lane = context;
    (void)pcm;
    (void)packet;
    lane->discarded_bytes += size;
    return 1;
}
static void lane_status(struct wai_message *message, enum wai_op op, uint64_t generation,
                        unsigned index, const struct audio_service *service) {
    const struct service_lane *lane = &service->lanes[index];
    const struct was_session *session = &lane->session;
    wai_init(message, op, generation);
    message->lane = index;
    message->stream_generation = lane->generation;
    message->stats.authenticated = session->authenticated;
    message->stats.authenticated_bytes = session->authenticated_bytes;
    message->stats.auth_failures = session->auth_failures;
    message->stats.replays = session->replays;
    message->stats.queue_drops = session->queue_drops;
    message->stats.delivered = session->delivered;
    message->stats.discarded_bytes = lane->discarded_bytes;
    message->stats.dropped = session->dropped;
    message->stats.gap_samples = session->gap_samples;
    message->stats.control_packets = lane->controls;
    message->stats.play_at = session->play_at;
    message->stats.sample_rate = session->codec.format.rate;
    message->stats.origin = session->origin;
    message->stats.anchored = session->anchored;
    message->stats.queued = session->queued;
    message->stats.error = session->error;
    if (lane->buffered) {
        const struct buffered_session *b = &service->buffered;
        message->stats.authenticated = b->authenticated;
        message->stats.auth_failures = b->auth_failures;
        message->stats.decoded_samples = b->decoded_samples;
        message->stats.delivered = b->delivered;
        message->stats.driver_bytes = b->output.driver_bytes;
        message->stats.sample_rate = WAC_MEDIA_RATE;
        message->stats.origin = (uint32_t)b->anchor_sample;
        message->stats.anchored = b->anchored;
        message->stats.play_at = b->anchor_ms;
        return;
    }
    if (lane->input) {
        if (!lane->pcm_configured) {
            message->stats.sample_rate = WAM_RATE;
        }
        message->stats.captured_samples = lane->microphone.samples;
        message->stats.sent_packets = lane->microphone.packets;
        message->stats.sent_bytes = lane->microphone.bytes;
        message->stats.send_drops = lane->microphone.drops;
    }
    if (!lane->pcm_configured && (lane->input || lane->output_role)) {
        message->stats.decoded_samples = lane->speech.samples;
        message->stats.gap_samples = lane->speech.concealed_samples;
        message->stats.driver_bytes = lane->speech.playout.output.driver_bytes;
    }
    if (lane->pcm_configured) {
        message->stats.decoded_samples = lane->playout.samples;
        message->stats.gap_samples = lane->playout.gap_samples;
        message->stats.driver_bytes = lane->playout.output.driver_bytes;
    }
    if (index == WAI_MEDIA) {
        message->stats.decoded_samples = service->media.samples;
        message->stats.gap_samples = service->media.gap_samples;
        message->stats.driver_bytes = service->media.playout.output.driver_bytes;
    }
}
/* Any lane status also refreshes service liveness in the parent. Send just one
 * status per pass, round-robin, so a small QNX datagram queue cannot accept
 * only an empty heartbeat and starve every following lane snapshot. Retry
 * backpressure without advancing the cursor; lifecycle ACKs run first. */
static int service_report(struct audio_service *service, int fd, uint64_t generation) {
    struct wai_message message;
    for (unsigned n = 0; n < WAI_LANES; ++n) {
        unsigned i = (service->status_lane + n) % WAI_LANES;
        if (!service->lanes[i].active) {
            continue;
        }
        lane_status(&message, WAI_STATUS, generation, i, service);
        int rc = wai_send(fd, &message);
        if (rc == 1) {
            service->status_lane = (i + 1) % WAI_LANES;
        }
        return rc;
    }
    wai_init(&message, WAI_STATUS, generation);
    return wai_send(fd, &message);
}
static void lane_close(struct audio_service *service, unsigned index) {
    struct service_lane *lane = &service->lanes[index];
    pcm_output_close(&lane->playout.output);
    crypto_wipe(&lane->playout, sizeof(lane->playout));
    if (lane->input) {
        microphone_close(&lane->microphone);
    }
    if (!lane->pcm_configured && (lane->input || lane->output_role)) {
        pcm_output_close(&lane->speech.playout.output);
        if (lane->speech.decoder) {
            opus_decoder_destroy(lane->speech.decoder);
        }
        crypto_wipe(&lane->speech, sizeof(lane->speech));
    }
    if (lane->buffered) {
        buffered_session_close(&service->buffered);
    }
    lane->buffered = 0;
    lane->pcm_configured = 0;
    was_close(&lane->session);
    if (lane->control_fd >= 0) {
        close(lane->control_fd);
    }
    lane->control_fd = -1;
    lane->active = lane->enabled = lane->input = lane->output_role = 0;
    if (index == WAI_MEDIA) {
        pcm_output_close(&service->media.playout.output);
        aac_decoder_close(&service->media.decoder);
        crypto_wipe(&service->media, sizeof(service->media));
    }
}
static void lane_finish(struct audio_service *service, unsigned index, uint64_t generation,
                        enum wai_op op, int error) {
    struct service_lane *lane = &service->lanes[index];
    lane_status(&lane->terminal, op, generation, index, service);
    if (error) {
        lane->terminal.stats.error = (uint32_t)error;
    }
    lane_close(service, index);
    lane->terminal.stats.queued = 0;
    lane->terminal_pending = 1;
    cp_log_printf("audio_helper lane=%u generation=%llu stage=close op=%u error=%d "
                  "authenticated_packets=%llu discarded_bytes=%llu driver_bytes=%llu\n",
                  index, (unsigned long long)lane->generation, op, error,
                  (unsigned long long)lane->terminal.stats.authenticated,
                  (unsigned long long)lane->terminal.stats.discarded_bytes,
                  (unsigned long long)lane->terminal.stats.driver_bytes);
}
static void receive_failure_log(const struct service_lane *lane, unsigned index, int ipc_error) {
    const struct was_session *s = &lane->session;
    const struct was_failure *f = &s->failure;
    cp_log_printf(
        "audio_receive_failure lane=%u generation=%llu was_error=%s was_code=%u "
        "operation=%s socket_errno=%d ipc_error=%d pcm_operation=%s pcm_error=%d\n",
        index, (unsigned long long)lane->generation, was_error_name(s->error), (unsigned)s->error,
        s->operation ? s->operation : "unset", f->socket_errno, ipc_error,
        lane->pcm_configured && lane->playout.output.operation ? lane->playout.output.operation
                                                               : "none",
        lane->pcm_configured ? lane->playout.output.error : 0);
    cp_log_printf("audio_receive_queue lane=%u generation=%llu queued=%u capacity=%u "
                  "sink_slot=%u rate=%u anchored=%u playing=%u origin=%u expected=%u "
                  "head_present=%u head_sequence=%u head_timestamp=%u head_bytes=%u "
                  "received=%llu delivered=%llu dropped=%llu queue_drops=%llu "
                  "sequence_skips=%llu sequence_reordered=%llu\n",
                  index, (unsigned long long)lane->generation, f->queued, f->capacity, f->sink_slot,
                  f->rate, f->anchored, f->playing, f->origin, f->expected, f->head_present,
                  f->head_sequence, f->head_timestamp, f->head_bytes,
                  (unsigned long long)s->received, (unsigned long long)s->delivered,
                  (unsigned long long)s->dropped, (unsigned long long)s->queue_drops,
                  (unsigned long long)s->sequence_skips, (unsigned long long)s->sequence_reordered);
    cp_log_printf("audio_receive_timing lane=%u generation=%llu tick_at_ms=%llu "
                  "session_now_ms=%llu tick_gap_ms=%llu tick_max_ms=%llu "
                  "play_at_ms=%llu due_valid=%u due_ms=%llu late_ms=%llu stale_limit_ms=%u\n",
                  index, (unsigned long long)lane->generation, (unsigned long long)f->tick_at_ms,
                  (unsigned long long)s->now, (unsigned long long)f->tick_gap_ms,
                  (unsigned long long)s->tick_max_ms, (unsigned long long)s->play_at, f->due_valid,
                  (unsigned long long)f->due_ms, (unsigned long long)f->late_ms, WAS_STALE_MS);
}
static int udp_bind(uint32_t address, unsigned port) {
    struct sockaddr_in bound;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (fd >= FD_SETSIZE) {
        close(fd);
        errno = EMFILE;
        return -1;
    }
    memset(&bound, 0, sizeof(bound));
    bound.sin_family = AF_INET;
    bound.sin_addr.s_addr = address;
    bound.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&bound, sizeof(bound)) || fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}
static int lane_open(struct audio_service *service, unsigned index,
                     const struct wai_configuration *config, uint64_t now) {
    struct service_lane *lane = &service->lanes[index];
    struct wac_wire_format format;
    struct in_addr peer;
    int fd;
    if (config->reserved ||
        (index == WAI_MEDIA ? config->stream_type != RX_STREAM_MAIN_HIGH_AUDIO
                            : (config->stream_type != RX_STREAM_MAIN_AUDIO &&
                               config->stream_type != RX_STREAM_ALT_AUDIO)) ||
        config->output_role > WAI_OUTPUT_TELEPHONY ||
        (config->output_role && (config->stream_type != RX_STREAM_MAIN_AUDIO ||
                                 (config->input && config->output_role != WAI_OUTPUT_TELEPHONY))) ||
        !config->peer_address || !config->data_port || config->data_port > UINT16_MAX ||
        !config->control_port || config->control_port > UINT16_MAX ||
        config->data_port == config->control_port ||
        (config->input ? (config->input != 1 || config->stream_type != RX_STREAM_MAIN_AUDIO ||
                          !wam_rtp_rate(config->format))
                       : (config->peer_data_port || !wac_wire_format(config->format, &format) ||
                          (index == WAI_MEDIA    ? format.encoding != WAC_AAC_LC
                           : config->output_role ? format.encoding != WAC_OPUS
                                                 : format.encoding != WAC_LPCM)))) {
        errno = EINVAL;
        return 0;
    }
    if (config->input) {
        lane->input = 1;
        lane->output_role = config->output_role;
        if (config->stream_type != RX_STREAM_MAIN_AUDIO ||
            !microphone_open(&lane->microphone, config)) {
            return 0;
        }
        lane->speech.clock_rate = wam_rtp_rate(config->format);
        int error;
        lane->speech.decoder = opus_decoder_create(WAC_VOICE_RATE, WAC_VOICE_CHANNELS, &error);
        if (!lane->speech.decoder) {
            return 0;
        }
        /* Both directions use the SETUP reply port. Separate fd ownership
         * avoids closing the receive side when capture is paused. */
        fd = dup(lane->microphone.fd);
        peer.s_addr = config->peer_address;
        if (!was_init_key(&lane->session, fd, peer, config->read_key, config->format, speech_sink,
                          &lane->speech, now)) {
            return 0;
        }
        lane->session.packet_samples = speech_packet_samples;
        lane->session.reset_sink = speech_reset;
        lane->speech.playout.rate = WAC_VOICE_RATE;
        lane->control_fd = udp_bind(config->bind_address, config->control_port);
        if (lane->control_fd < 0) {
            return 0;
        }
        lane->active = 1;
        return 1;
    }
    lane->output_role = config->output_role;
    if (lane->output_role) {
        lane->speech.clock_rate = format.rate;
        int error;
        lane->speech.decoder = opus_decoder_create(WAC_VOICE_RATE, WAC_VOICE_CHANNELS, &error);
        if (!lane->speech.decoder) {
            errno = ENOMEM;
            return 0;
        }
    }
    fd = udp_bind(config->bind_address, config->data_port);
    if (fd < 0) {
        return 0;
    }
    peer.s_addr = config->peer_address;
    if (!was_init_key(&lane->session, fd, peer, config->key, config->format,
                      index == WAI_MEDIA  ? decode_unit
                      : lane->output_role ? speech_sink
                                          : discard_pcm,
                      index == WAI_MEDIA  ? (void *)&service->media
                      : lane->output_role ? (void *)&lane->speech
                                          : (void *)lane,
                      now)) {
        return 0;
    }
    if (lane->output_role) {
        lane->session.packet_samples = speech_packet_samples;
        lane->session.reset_sink = speech_reset;
        lane->speech.playout.rate = WAC_VOICE_RATE;
    }
    lane->control_fd = udp_bind(config->bind_address, config->control_port);
    if (lane->control_fd < 0) {
        return 0;
    }
    cp_log_printf("audio_socket_prepared lane=%u get_flags=%d set_nonblock=%d set_cloexec=%d\n",
                  index, lane->session.socket_flags, lane->session.nonblock_result,
                  lane->session.cloexec_result);
    if (index == WAI_MEDIA) {
        service->media.playout.rate = WAC_MEDIA_RATE;
        lane->session.reset_sink = media_reset;
        if (!was_set_media_latency(&lane->session, config->latency_ms) ||
            !aac_decoder_open(&service->media.decoder)) {
            return 0;
        }
    }
    cp_log_printf("audio_buffer lane=%u latency_ms=%u capacity_units=%u\n", index,
                  index == WAI_MEDIA ? lane->session.media_delay_ms : WAS_DELAY_MS,
                  lane->session.capacity);
    lane->active = 1;
    return 1;
}
static int pcm_sink(void *context, const unsigned char *bytes, size_t size,
                    const struct wac_packet *packet) {
    struct service_lane *lane = context;
    return pcm_playout_enqueue(&lane->playout, bytes, size, packet);
}
static int pcm_sink_reset(void *context) {
    struct service_lane *lane = context;
    cp_log_printf("audio_pcm_rebuffer generation=%llu late_ms=%llu queued=%u queued_pcm=%u "
                  "now_ms=%llu tick_gap_ms=%llu sequence_skips=%llu sequence_reordered=%llu "
                  "receive_backpressure=%llu\n",
                  (unsigned long long)lane->generation, (unsigned long long)lane->session.late_ms,
                  lane->session.queued, lane->playout.count, (unsigned long long)lane->session.now,
                  (unsigned long long)lane->session.failure.tick_gap_ms,
                  (unsigned long long)lane->session.sequence_skips,
                  (unsigned long long)lane->session.sequence_reordered,
                  (unsigned long long)lane->session.receive_backpressure);
    return pcm_playout_reset(&lane->playout);
}
static int pcm_udp_bind(const struct cp_ip_address *address, unsigned port) {
    struct sockaddr_storage bound;
    socklen_t n = cp_ip_sockaddr(address, port, &bound);
    int fd;
    if (!n || !port || port > UINT16_MAX) {
        errno = EINVAL;
        return -1;
    }
    fd = socket(bound.ss_family, SOCK_DGRAM, 0);
    if (fd >= 0 && (!wai_nonblock(fd) || bind(fd, (struct sockaddr *)&bound, n))) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}
static int lane_open_pcm(struct audio_service *service, unsigned index,
                         const struct wai_pcm_configuration *config, uint64_t now) {
    struct service_lane *lane = &service->lanes[index];
    struct cp_ip_address local, peer;
    if (config->reserved ||
        !wai_pcm_geometry_valid(config->stream_type, config->format, config->role,
                                config->peer_data_port) ||
        !cp_ip_decode(&local, config->bind) || !cp_ip_valid(&local, 0) ||
        !cp_ip_decode(&peer, config->peer) || !cp_ip_valid(&peer, 0) ||
        peer.version != local.version || !config->control_port ||
        config->data_port == config->control_port) {
        errno = EINVAL;
        return 0;
    }
    lane->pcm_configured = 1;
    lane->pcm_config = *config;
    int fd = pcm_udp_bind(&local, config->data_port);
    if (fd < 0 || !was_init_pcm(&lane->session, fd, &peer, config->format, pcm_sink, lane, now)) {
        return 0;
    }
    lane->session.reset_sink = pcm_sink_reset;
    lane->playout.rate = lane->session.codec.format.rate;
    if (config->peer_data_port) {
        lane->input = 1;
        if (!microphone_open_pcm(&lane->microphone, config, lane->session.fd)) {
            return 0;
        }
    }
    lane->control_fd = pcm_udp_bind(&local, config->control_port);
    if (lane->control_fd < 0) {
        return 0;
    }
    lane->active = 1;
    return 1;
}
int main(int argc, char **argv) {
    struct audio_service *service = NULL;
    struct wai_message message;
    struct wai_configuration config;
    struct wai_pcm_configuration pcm_config;
    struct wai_buffered_configuration buffered_config;
    uint64_t generation = 0, deadline, report = 0, pcm_report = 0;
    int fd = -1, status = 1;
    char *end;
    if (cp_log_start(STDERR_FILENO, "WA")) {
        return 1;
    }
    if (argc != 3) {
        goto done;
    }
    fd = (int)strtol(argv[1], &end, 10);
    if (*end || fd != WAI_CONTROL_FD) {
        goto done;
    }
    generation = strtoull(argv[2], &end, 10);
    if (*end || !generation || !wai_nonblock(fd)) {
        goto done;
    }
    service = calloc(1, sizeof(*service));
    if (!service) {
        goto done;
    }
    for (unsigned i = 0; i < WAI_LANES; ++i) {
        service->lanes[i].session.fd = service->lanes[i].control_fd = -1;
        service->lanes[i].microphone.fd = -1;
    }
    service->buffered.fd = service->buffered.listener = -1;
    signal(SIGTERM, stop_signal);
    signal(SIGINT, stop_signal);
    signal(SIGPIPE, SIG_IGN);
    deadline = now_ms() + WAI_LIVENESS_MS;
    while (!stopping) {
        uint64_t now = now_ms();
        if (!now || now >= deadline) {
            goto done;
        }
        /* Drain control before every bounded per-lane work pass. */
        for (unsigned attempt = 0; attempt < WAI_KERNEL_SLOTS; ++attempt) {
            struct service_lane *lane;
            int rc = wai_receive(fd, &message, generation);
            if (rc < 0 || message.reserved) {
                goto done;
            }
            if (!rc) {
                break;
            }
            deadline = now + WAI_LIVENESS_MS;
            if (message.lane == WAI_SERVICE_LANE) {
                if (message.size || message.stream_generation) {
                    goto done;
                }
                if (message.op == WAI_STOP) {
                    status = 0;
                    goto done;
                }
                if (message.op != WAI_STATUS) {
                    goto done;
                }
                continue;
            }
            if (message.lane >= WAI_LANES || !message.stream_generation) {
                goto done;
            }
            lane = &service->lanes[message.lane];
            if (message.op == WAI_CONFIGURE || message.op == WAI_CONFIGURE_PCM ||
                message.op == WAI_CONFIGURE_BUFFERED) {
                unsigned pcm = message.op == WAI_CONFIGURE_PCM;
                unsigned buffered = message.op == WAI_CONFIGURE_BUFFERED;
                if (message.size != (pcm        ? WAI_PCM_CONFIG_BYTES
                                     : buffered ? WAI_BUFFERED_CONFIG_BYTES
                                                : WAI_CONFIG_BYTES) ||
                    lane->active || lane->terminal_pending ||
                    message.stream_generation <= lane->last_generation) {
                    goto done;
                }
                memset(lane, 0, sizeof(*lane));
                lane->session.fd = lane->control_fd = lane->microphone.fd = -1;
                lane->last_generation = lane->generation = message.stream_generation;
                if (pcm) {
                    memcpy(&pcm_config, message.payload, sizeof(pcm_config));
                } else if (buffered) {
                    memcpy(&buffered_config, message.payload, sizeof(buffered_config));
                } else {
                    memcpy(&config, message.payload, sizeof(config));
                }
                crypto_wipe(&message.payload, sizeof(message.payload));
                lane->buffered = buffered;
                rc = lane->buffered ? (message.lane == WAI_MEDIA &&
                                       buffered_session_open(&service->buffered, &buffered_config))
                     : pcm          ? lane_open_pcm(service, message.lane, &pcm_config, now)
                                    : lane_open(service, message.lane, &config, now);
                crypto_wipe(&pcm_config, sizeof(pcm_config));
                crypto_wipe(&buffered_config, sizeof(buffered_config));
                crypto_wipe(&config, sizeof(config));
                if (rc && lane->buffered) {
                    lane->active = 1;
                }
                if (!rc) {
                    int error = errno ? errno : EIO;
                    lane_finish(service, message.lane, generation, WAI_FAILED, error);
                } else {
                    lane_status(&lane->terminal, WAI_READY, generation, message.lane, service);
                    lane->terminal_pending = 1;
                }
            } else if (message.op == WAI_BUFFERED_COMMAND) {
                if (message.size != sizeof(struct bap_command) || message.lane != WAI_MEDIA) {
                    goto done;
                }
                if (message.stream_generation != lane->generation) {
                    continue;
                }
                if (!lane->active || !lane->enabled || !lane->buffered) {
                    goto done;
                }
                struct bap_command command;
                memcpy(&command, message.payload, sizeof(command));
                if (lane->terminal_pending) {
                    goto done;
                }
                int accepted = buffered_session_command(&service->buffered, &command);
                if (!accepted && service->buffered.output.error) {
                    lane_finish(service, message.lane, generation, WAI_FAILED,
                                service->buffered.output.error);
                    crypto_wipe(&command, sizeof(command));
                    continue;
                }
                lane_status(&lane->terminal, WAI_BUFFERED_ACK, generation, message.lane, service);
                lane->terminal.size = sizeof(command.request_id);
                memcpy(lane->terminal.payload, &command.request_id, sizeof(command.request_id));
                lane->terminal.stats.error = accepted ? 0 : EPROTO;
                lane->terminal_pending = 1;
                crypto_wipe(&command, sizeof(command));
            } else {
                if (message.size) {
                    goto done;
                }
                /* A delayed command cannot close or start a replacement lane. */
                if (message.stream_generation != lane->generation) {
                    continue;
                }
                if (message.op == WAI_CLOSE) {
                    if (lane->active) {
                        lane_finish(service, message.lane, generation, WAI_CLOSED, 0);
                    }
                    /* Duplicate CLOSE is harmless while its terminal ACK waits. */
                } else if (lane->active && (lane->enabled || lane->pcm_configured) && lane->input &&
                           !lane->output_role &&
                           (!lane->pcm_configured || lane->pcm_config.role == WAI_PCM_SPEECH) &&
                           (message.op == WAI_CAPTURE_PAUSE || message.op == WAI_CAPTURE_RESUME)) {
                    unsigned paused = message.op == WAI_CAPTURE_PAUSE;
                    if (paused != lane->capture_paused) {
                        if (paused) {
                            microphone_pause(&lane->microphone);
                        } else if (lane->enabled &&
                                   !microphone_start(&lane->microphone, now_ms())) {
                            lane_finish(service, message.lane, generation, WAI_FAILED,
                                        lane->microphone.error);
                            continue;
                        }
                        lane->capture_paused = paused;
                        if (!paused) {
                            now = now_ms();
                            lane->microphone.progress = lane->microphone.next_packet = now;
                        }
                        cp_log_printf("microphone_capture paused=%u stream_generation=%llu\n",
                                      paused, (unsigned long long)lane->generation);
                    }
                } else if (message.op == WAI_START && lane->active && !lane->enabled) {
                    uint64_t prepare_at = now_ms();
                    /* Receiver authorizes START only after the HMI ACK. Driver
                     * preparation must not run during pre-HMI CONFIGURE. */
                    if (lane->pcm_configured &&
                        !pcm_output_open(
                            &lane->playout.output,
                            lane->pcm_config.role == WAI_PCM_MEDIA       ? PCM_OUTPUT_MEDIA
                            : lane->pcm_config.role == WAI_PCM_TELEPHONY ? PCM_OUTPUT_PHONE
                            : lane->pcm_config.role == WAI_PCM_SPEECH    ? PCM_OUTPUT_VOICE
                                                                         : PCM_OUTPUT_ANNOUNCEMENT,
                            lane->pcm_config.format, 0)) {
                        lane_finish(service, message.lane, generation, WAI_FAILED,
                                    lane->playout.output.error ? lane->playout.output.error : EIO);
                        continue;
                    }
                    if (lane->input && !lane->capture_paused &&
                        !microphone_start(&lane->microphone, now)) {
                        lane_finish(service, message.lane, generation, WAI_FAILED,
                                    lane->microphone.error ? lane->microphone.error : EIO);
                        continue;
                    }
                    if (!lane->pcm_configured && (lane->input || lane->output_role)) {
                        const struct wac_format pcm = {WAC_VOICE_RATE, WAC_VOICE_CHANNELS,
                                                       WAC_PCM_BITS};
                        enum pcm_output_route route =
                            lane->output_role == WAI_OUTPUT_TELEPHONY ? PCM_OUTPUT_PHONE
                            : lane->output_role == WAI_OUTPUT_ALERT   ? PCM_OUTPUT_ANNOUNCEMENT
                                                                      : PCM_OUTPUT_VOICE;
                        if (!pcm_output_open_pcm(&lane->speech.playout.output, route, &pcm, 0)) {
                            lane_finish(service, message.lane, generation, WAI_FAILED,
                                        lane->speech.playout.output.error);
                            continue;
                        }
                        cp_log_printf("opus_output ready role=%u route=%s rate=%u channels=%u\n",
                                      lane->output_role, lane->speech.playout.output.route_path,
                                      WAC_VOICE_RATE, WAC_VOICE_CHANNELS);
                        /* Driver preparation may take time; capture deadlines
                         * start after it completes, not before the blocking API. */
                        now = now_ms();
                        if (lane->input) {
                            lane->microphone.progress = lane->microphone.next_packet = now;
                        }
                    }
                    if (lane->buffered && !buffered_session_start(&service->buffered)) {
                        lane_finish(service, message.lane, generation, WAI_FAILED,
                                    errno ? errno : EIO);
                        continue;
                    }
                    if (message.lane == WAI_MEDIA && !lane->buffered) {
                        const struct wac_format pcm = {WAC_MEDIA_RATE, WAC_MEDIA_CHANNELS,
                                                       WAC_PCM_BITS};
                        if (!pcm_output_open_pcm(&service->media.playout.output, PCM_OUTPUT_MEDIA,
                                                 &pcm, 0)) {
                            int error = service->media.playout.output.error;
                            lane_finish(service, message.lane, generation, WAI_FAILED,
                                        error ? error : EIO);
                            continue;
                        }
                    }
                    /* PCM preparation can block. START and the first packet
                     * must use the clock after all driver preparation. */
                    now = now_ms();
                    cp_log_printf("audio_start_prepared lane=%u generation=%llu now_ms=%llu "
                                  "prepare_elapsed_ms=%llu\n",
                                  message.lane, (unsigned long long)lane->generation,
                                  (unsigned long long)now, (unsigned long long)(now - prepare_at));
                    if (lane->input) {
                        lane->microphone.progress = lane->microphone.next_packet = now;
                    }
                    lane->enabled = 1;
                    lane_status(&lane->terminal, WAI_STARTED, generation, message.lane, service);
                    lane->terminal_pending = 1;
                } else {
                    goto done;
                }
            }
        }
        for (unsigned i = 0; i < WAI_LANES; ++i) {
            struct service_lane *lane = &service->lanes[i];
            if (lane->terminal_pending) {
                int rc = wai_send(fd, &lane->terminal);
                if (rc < 0) {
                    goto done;
                }
                if (rc == 1) {
                    lane->terminal_pending = 0;
                }
            }
            if (!lane->active || !lane->enabled) {
                continue;
            }
            now = now_ms();
            if (lane->buffered) {
                if (!buffered_session_tick(&service->buffered, now)) {
                    cp_log_printf("buffered_audio failed errno=%d buffered_bytes=%u\n", errno,
                                  service->buffered.used);
                    lane_finish(service, i, generation, WAI_FAILED, errno ? errno : EIO);
                }
                continue;
            }
            if (lane->input) {
                if (!lane->capture_paused && !microphone_tick(&lane->microphone, now)) {
                    lane_finish(service, i, generation, WAI_FAILED, lane->microphone.error);
                    continue;
                }
            }
            for (unsigned attempt = 0; attempt < WAI_STREAM_QUEUE_SLOTS; ++attempt) {
                unsigned char wire[WAC_MAX_DATAGRAM];
                struct sockaddr_storage peer;
                socklen_t n = sizeof(peer);
                ssize_t got =
                    recvfrom(lane->control_fd, wire, sizeof(wire), 0, (struct sockaddr *)&peer, &n);
                if (got < 0) {
                    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        lane_finish(service, i, generation, WAI_FAILED, errno);
                    }
                    break;
                }
                if (((n == sizeof(struct sockaddr_in) && peer.ss_family == AF_INET) ||
                     (n == sizeof(struct sockaddr_in6) && peer.ss_family == AF_INET6)) &&
                    cp_ip_matches(&lane->session.peer, &peer)) {
                    ++lane->controls;
                }
            }
            if (!lane->active) {
                continue;
            }
            now = now_ms();
            service->media.now = now;
            service->media.playout.now = now;
            lane->playout.now = now;
            lane->speech.playout.now = now;
            uint64_t rebuffers = lane->session.rebuffers;
            int session_ok = was_tick(&lane->session, now);
            if (i == WAI_MEDIA && lane->session.rebuffers != rebuffers) {
                const struct was_session *audio = &lane->session;
                cp_log_printf("audio_media_reanchor mono_ms=%llu late_ms=%llu tick_gap_ms=%llu "
                              "compressed_queued=%u stale_drops=%llu sequence_skips=%llu\n",
                              (unsigned long long)now, (unsigned long long)audio->late_ms,
                              (unsigned long long)audio->failure.tick_gap_ms, audio->queued,
                              (unsigned long long)audio->rebuffer_drops,
                              (unsigned long long)audio->sequence_skips);
            }
            /* A sink reset may flush/prepare a driver. Never carry its old
             * timestamp into playout, the next lane or microphone deadlines. */
            now = now_ms();
            service->media.playout.now = lane->playout.now = lane->speech.playout.now = now;
            if (!session_ok ||
                (i == WAI_MEDIA &&
                 !pcm_playout_tick(&service->media.playout, now, lane->generation)) ||
                (!lane->pcm_configured && (lane->input || lane->output_role) &&
                 !pcm_playout_tick(&lane->speech.playout, now, lane->generation)) ||
                (lane->pcm_configured &&
                 !pcm_playout_tick(&lane->playout, now, lane->generation))) {
                int error = !lane->pcm_configured && (lane->input || lane->output_role)
                                ? lane->speech.playout.error
                            : lane->pcm_configured ? lane->playout.error
                                                   : (i == WAI_MEDIA && service->media.error
                                                          ? service->media.error
                                                          : service->media.playout.error);
                if (!error) {
                    error = EIO;
                }
                if (!session_ok) {
                    receive_failure_log(lane, i, error);
                    if (lane->pcm_configured) {
                        pcm_output_snapshot(&lane->playout.output, "receive_failure");
                    }
                }
                lane_finish(service, i, generation, WAI_FAILED, error);
            }
            if (lane->active && lane->session.anchored && !lane->anchor_reported) {
                lane_status(&message, WAI_STATUS, generation, i, service);
                int sent = wai_send(fd, &message);
                if (sent < 0) {
                    goto done;
                }
                if (sent == 1) {
                    lane->anchor_reported = 1;
                }
            }
        }
        if (now >= report) {
            int sent = service_report(service, fd, generation);
            if (sent < 0) {
                goto done;
            }
            if (sent == 1 && service->lanes[WAI_MEDIA].active &&
                service->lanes[WAI_MEDIA].buffered) {
                const struct buffered_session *b = &service->buffered;
                cp_log_printf("buffered_audio queued_bytes=%u playing=%u authenticated=%llu "
                              "auth_failures=%llu decoded_samples=%llu driver_bytes=%llu\n",
                              b->used, b->running, (unsigned long long)b->authenticated,
                              (unsigned long long)b->auth_failures,
                              (unsigned long long)b->decoded_samples,
                              (unsigned long long)b->output.driver_bytes);
                /* Arrival vs. schedule: tells a sender that stopped from a head
                 * record waiting for a far due time. Timestamps are timeline
                 * values (RTP unwrapped), never payload or key bytes. */
                cp_log_printf("buffered_timeline received_bytes=%llu receive_age_ms=%lld "
                              "last_sequence=%u last_sample=%lld anchor_sample=%lld "
                              "anchor_ms=%llu head_waiting=%u head_sample=%lld "
                              "head_due_in_ms=%lld now_ms=%llu\n",
                              (unsigned long long)b->received_bytes,
                              b->received_bytes ? (long long)(now - b->last_receive_ms) : -1LL,
                              b->last_sequence, (long long)b->last_sample,
                              (long long)b->anchor_sample, (unsigned long long)b->anchor_ms,
                              b->head_waiting, (long long)b->head_sample,
                              b->head_waiting ? (long long)b->head_due_ms - (long long)now : 0LL,
                              (unsigned long long)now);
            }
            /* Realtime PCM detail is diagnostic only: WAS_PCM_REPORT_MS cadence;
             * the manager's audio_state lines carry the per-second start-up view. */
            int pcm_due = sent == 1 && now >= pcm_report;
            if (pcm_due && service->lanes[WAI_MEDIA].active &&
                !service->lanes[WAI_MEDIA].buffered) {
                const struct was_session *audio = &service->lanes[WAI_MEDIA].session;
                cp_log_printf(
                    "audio_receive rcvbuf_bytes=%d tick_max_ms=%llu "
                    "budget_hits=%llu sequence_skips=%llu sequence_reordered=%llu "
                    "aac_concealed_units=%llu aac_last_conceal_error=0x%x "
                    "authenticated=%llu decoded_samples=%llu driver_bytes=%llu "
                    "late_max_ms=%llu rebuffers=%llu stale_drops=%llu "
                    "full_drops=%llu timeline_drops=%llu pcm_queued=%u "
                    "underrun_recoveries=%u\n",
                    audio->receive_buffer_bytes, (unsigned long long)audio->tick_max_ms,
                    (unsigned long long)audio->receive_budget_hits,
                    (unsigned long long)audio->sequence_skips,
                    (unsigned long long)audio->sequence_reordered,
                    (unsigned long long)service->media.decoder.concealed_units,
                    service->media.decoder.last_conceal_error,
                    (unsigned long long)audio->authenticated,
                    (unsigned long long)service->media.samples,
                    (unsigned long long)service->media.playout.output.driver_bytes,
                    (unsigned long long)audio->late_max_ms, (unsigned long long)audio->rebuffers,
                    (unsigned long long)audio->rebuffer_drops,
                    (unsigned long long)audio->full_drops,
                    (unsigned long long)audio->timeline_drops, service->media.playout.count,
                    service->media.playout.output.underrun_recoveries);
            }
            if (pcm_due) {
                pcm_report = now + WAS_PCM_REPORT_MS;
                for (unsigned i = 0; i < WAI_LANES; ++i) {
                    struct service_lane *lane = &service->lanes[i];
                    const struct was_session *audio = &lane->session;
                    if (lane->active && lane->enabled && !lane->pcm_configured &&
                        (lane->input || lane->output_role)) {
                        const struct speech_state *speech = &lane->speech;
                        cp_log_printf(
                            "speech_timing lane=%u due_ms=%llu late_ms=%llu tick_gap_ms=%llu "
                            "tick_max_ms=%llu compressed_queued=%u pcm_queued=%u "
                            "rebuffers=%llu stale_drops=%llu full_drops=%llu "
                            "timeline_drops=%llu duplicate_drops=%llu "
                            "plc_samples=%llu discontinuities=%llu recoveries=%u "
                            "recovery_duration_ms=%llu recovering=%u\n",
                            i, (unsigned long long)audio->due_ms,
                            (unsigned long long)audio->late_ms,
                            (unsigned long long)audio->failure.tick_gap_ms,
                            (unsigned long long)audio->tick_max_ms, audio->queued,
                            speech->playout.count, (unsigned long long)audio->rebuffers,
                            (unsigned long long)audio->rebuffer_drops,
                            (unsigned long long)audio->full_drops,
                            (unsigned long long)audio->timeline_drops,
                            (unsigned long long)audio->duplicate_drops,
                            (unsigned long long)speech->concealed_samples,
                            (unsigned long long)speech->discontinuities,
                            speech->playout.output.underrun_recoveries,
                            (unsigned long long)speech->playout.recovery_duration_ms,
                            speech->playout.recovering);
                        pcm_output_snapshot(&lane->speech.playout.output, "speech_periodic");
                    }
                    if (!lane->active || !lane->enabled || !lane->pcm_configured || lane->input) {
                        continue;
                    }
                    cp_log_printf(
                        "audio_pcm_timing lane=%u generation=%llu now_ms=%llu "
                        "late_ms=%llu late_max_ms=%llu queued=%u rebuffers=%llu "
                        "rebuffer_drops=%llu delivered=%llu tick_max_ms=%llu "
                        "pcm_queued=%u pcm_gap_samples=%llu underrun_recoveries=%u "
                        "queue_drops=%llu receive_backpressure=%llu sequence_skips=%llu "
                        "sequence_reordered=%llu rcvbuf_bytes=%d tick_gap_ms=%llu\n",
                        i, (unsigned long long)lane->generation, (unsigned long long)audio->now,
                        (unsigned long long)audio->late_ms, (unsigned long long)audio->late_max_ms,
                        audio->queued, (unsigned long long)audio->rebuffers,
                        (unsigned long long)audio->rebuffer_drops,
                        (unsigned long long)audio->delivered,
                        (unsigned long long)audio->tick_max_ms, lane->playout.count,
                        (unsigned long long)lane->playout.gap_samples,
                        lane->playout.output.underrun_recoveries,
                        (unsigned long long)audio->queue_drops,
                        (unsigned long long)audio->receive_backpressure,
                        (unsigned long long)audio->sequence_skips,
                        (unsigned long long)audio->sequence_reordered, audio->receive_buffer_bytes,
                        (unsigned long long)audio->failure.tick_gap_ms);
                    pcm_output_snapshot(&lane->playout.output, "periodic");
                }
            }
            for (unsigned i = 0; i < WAI_LANES; ++i) {
                struct service_lane *lane = &service->lanes[i];
                if (lane->microphone.active &&
                    now - lane->microphone.last_report_ms >= WAS_MS_PER_SECOND) {
                    microphone_snapshot(&lane->microphone, now, "periodic");
                    lane->microphone.last_report_ms = now;
                }
            }
            report = now + (sent == 1 ? WAI_STATUS_MS : WAI_TICK_MS);
        }
        {
            struct timeval wait = {0, WAI_TICK_MS * 1000u};
            fd_set reads;
            int max = fd;
            FD_ZERO(&reads);
            FD_SET(fd, &reads);
            for (unsigned i = 0; i < WAI_LANES; ++i) {
                const struct service_lane *lane = &service->lanes[i];
                if (!lane->active || !lane->enabled || lane->buffered) {
                    continue;
                }
                if (lane->session.queued < lane->session.capacity) {
                    FD_SET(lane->session.fd, &reads);
                    if (lane->session.fd > max) {
                        max = lane->session.fd;
                    }
                }
                FD_SET(lane->control_fd, &reads);
                if (lane->control_fd > max) {
                    max = lane->control_fd;
                }
            }
            if (select(max + 1, &reads, NULL, NULL, &wait) < 0 && errno != EINTR) {
                goto done;
            }
        }
    }
    status = 0;
done:
    if (service) {
        for (unsigned i = 0; i < WAI_LANES; ++i) {
            lane_close(service, i);
        }
        crypto_wipe(service, sizeof(*service));
        free(service);
    }
    if (fd >= 0) {
        close(fd);
    }
    crypto_wipe(&config, sizeof(config));
    crypto_wipe(&buffered_config, sizeof(buffered_config));
    crypto_wipe(&message, sizeof(message));
    cp_log_puts("audio_helper service=exit keys=cleared queues=cleared");
    cp_log_stop();
    return status;
}
