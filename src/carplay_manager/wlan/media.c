/* Receiver-local audio and video IPC implementation. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../../common/async_log.h"
#include "receiver_internal.h"
#include "event.h"
#include "media.h"
#include "hmi_bridge.h"
#include "receiver.h"
#include "../session/feedback.h"
#include "../session/buffered.h"
#include "setup_policy.h"
#include "../profile/commands.h"
#include "../airplay/clock.h"
#include "ports.h"
#include "../../common/wireless_audio/microphone_protocol.h"
#include "../../common/iap2/iap2_tunnel_key.h"
#include "../../common/crypto/crypto_primitives.h"
#include "../../common/airplay/stream.h"
#include "../../common/carplay_video/receiver_ipc.h"
#include "../../common/carplay_video_config.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
/* Bounded host ephemeral selection policy; fixed HU ports never retry a claim. */
#define RX_AUDIO_PORT_BIND_ATTEMPTS 16u
int wlan_media_index(uint64_t type) {
    switch (type) {
    case RX_STREAM_MAIN_AUDIO:
        return RX_AUDIO_MAIN;
    case RX_STREAM_ALT_AUDIO:
        return RX_AUDIO_ALT;
    case RX_STREAM_MAIN_HIGH_AUDIO:
    case RX_STREAM_MAIN_BUFFERED_AUDIO:
        return RX_AUDIO_MEDIA;
    case RX_STREAM_SCREEN_MAIN:
        return RX_SCREEN_MAIN;
    case RX_STREAM_SCREEN_CLUSTER:
        return RX_SCREEN_CLUSTER;
    default:
        return -1;
    }
}
static unsigned audio_focus_role(const struct cp_audio_lane *a) {
    return a->output_role == WAI_OUTPUT_TELEPHONY ? WAI_PCM_TELEPHONY
           : a->output_role                       ? WAI_PCM_ANNOUNCEMENT
           : a->input                             ? WAI_PCM_SPEECH
                                                  : WAI_PCM_MEDIA;
}
static const struct cp_audio_policy wlan_audio_policy;
struct cp_audio_engine wireless_audio_engine(struct receiver *r) {
    return (struct cp_audio_engine){
        &r->audio_service, &r->audio_helper, &r->audio_generation, r->audio,
        RX_AUDIO_COUNT,    &r->focus,        &wlan_audio_policy,   r};
}
void wireless_audio_close(struct receiver *r, unsigned i, enum cp_audio_close_reason why,
                          const char *reason) {
    const struct cp_audio_engine e = wireless_audio_engine(r);
    (void)cp_audio_close(&e, i, why, reason);
    crypto_wipe(r->audio[i].buffered_key, sizeof(r->audio[i].buffered_key));
}
void wireless_audio_service_stop(struct receiver *r) {
    wai_helper_stop(&r->audio_service, airplay_clock_now_ms());
}
static enum cp_audio_flow wlan_audio_configure(void *context, unsigned i,
                                               struct cp_audio_packet *packet, uint64_t now) {
    struct receiver *r = context;
    struct cp_audio_lane *a = &r->audio[i];
    struct wai_configuration config;
    struct wac_stream codec;
    (void)now;
    memset(&config, 0, sizeof(config));
    memset(&codec, 0, sizeof(codec));
    if (a->type == RX_STREAM_MAIN_BUFFERED_AUDIO) {
        struct cp_ip_address bind, peer;
        cp_ip_v4(&bind, r->bind_address.s_addr);
        cp_ip_v4(&peer, r->peer_address.s_addr);
        cp_buffered_configure(a, &bind, &peer, packet);
        return CP_AUDIO_ADVANCE;
    }
    if (a->input ? !iap2_tunnel_derive_write_key(r->verify.shared, a->id, crypto_hmac_sha512, NULL,
                                                 codec.key)
                 : !wac_init(&codec, r->verify.shared, a->id, a->format)) {
        wireless_audio_close(r, i, CP_AUDIO_CLOSE_OTHER, "helper_key");
        return CP_AUDIO_SKIP_LANE;
    }
    config.stream_type = (uint32_t)a->type;
    config.input = a->input;
    config.output_role = a->output_role;
    config.peer_data_port = a->peer_data_port;
    config.format = a->format;
    config.latency_ms = a->latency_ms;
    config.peer_address = r->peer_address.s_addr;
    config.bind_address = r->bind_address.s_addr;
    config.data_port = a->data_port;
    config.control_port = a->control_port;
    memcpy(config.key, codec.key, sizeof(config.key));
    if (a->input && !iap2_tunnel_derive_read_key(r->verify.shared, a->id, crypto_hmac_sha512, NULL,
                                                 config.read_key)) {
        wac_clear(&codec);
        crypto_wipe(&config, sizeof(config));
        wireless_audio_close(r, i, CP_AUDIO_CLOSE_OTHER, "helper_read_key");
        return CP_AUDIO_SKIP_LANE;
    }
    wac_clear(&codec);
    packet->op = WAI_CONFIGURE;
    packet->size = WAI_CONFIG_BYTES;
    memcpy(packet->payload, &config, sizeof(config));
    crypto_wipe(&config, sizeof(config));
    return CP_AUDIO_ADVANCE;
}
static const struct cp_audio_policy wlan_audio_policy = {.configure = wlan_audio_configure,
                                                         .control_reply = wireless_buffered_reply};
void wireless_audio_tick(struct receiver *r) {
    const struct cp_audio_engine e = wireless_audio_engine(r);
    cp_audio_tick(&e, airplay_clock_now_ms());
}
/* Log only negotiated format metadata; never keys, raw audio or arbitrary strings. */
void wireless_audio_setup_report(const struct bp_view *v, unsigned entry, unsigned type) {
    static const char *numbers[] = {WAC_FIELD_AUDIO_FORMAT,     AP_SETUP_SAMPLE_RATE,
                                    AP_SETUP_SAMPLES_PER_FRAME, AP_SETUP_FRAMES_PER_PACKET,
                                    WAC_FIELD_AUDIO_LATENCY_MS, AP_STREAM_FIELD_DATA_PORT,
                                    WAC_FIELD_CONTROL_PORT};
    unsigned i, obj;
    uint64_t value;
    const unsigned char *text;
    size_t n;
    struct wac_wire_format format;
    const char *kind = "absent_or_invalid";
    cp_log_printf("audio_setup type=%u audio_sink=%s\n", type,
                  type == RX_STREAM_MAIN_HIGH_AUDIO       ? "qnx_media_helper"
                  : type == RX_STREAM_MAIN_BUFFERED_AUDIO ? "buffered_aac_helper"
                                                          : "discard");
    for (i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        if (bp_dict(v, entry, numbers[i], &obj) && bp_uint(v, obj, &value)) {
            cp_log_printf("audio_setup_field %s=%llu\n", numbers[i], (unsigned long long)value);
        }
    }
    if (bp_dict(v, entry, WAC_FIELD_AUDIO_TYPE, &obj) &&
        bp_bytes(v, obj, BP_ASCII_STRING, &text, &n)) {
        const char *name = ap_setup_role_name(ap_setup_classify_role(text, n));
        kind = name ? name : "other";
    }
    cp_log_printf("audio_setup_kind=%s\n", kind);
    if (bp_dict(v, entry, WAC_FIELD_AUDIO_FORMAT, &obj) && bp_uint(v, obj, &value) &&
        wac_wire_format(value, &format)) {
        cp_log_printf("audio_format_candidate=%s rate=%u channels=%u bits=%u\n",
                      format.encoding == WAC_AAC_LC ? "AAC_LC"
                      : format.encoding == WAC_OPUS ? "Opus"
                                                    : "LPCM",
                      format.rate, format.channels,
                      format.encoding == WAC_LPCM ? WAC_PCM_BITS : 0u);
    } else {
        cp_log_puts("audio_format_candidate=unsupported_or_missing");
    }
}
int wireless_audio_bind_port(struct receiver *r, unsigned *port, unsigned requested) {
    for (unsigned attempt = 0; attempt < RX_AUDIO_PORT_BIND_ATTEMPTS; ++attempt) {
        unsigned candidate = 0, claimed = 0;
        int fd = receiver_listen_on(r, &candidate, 1, requested);
        if (fd < 0) {
            return -1;
        }
        for (unsigned i = 0; i < RX_AUDIO_COUNT; ++i) {
            const struct cp_audio_lane *lane = &r->audio[i];
            if (((lane->state.active || lane->state.closing || lane->state.retiring_generation) &&
                 (candidate == lane->data_port || candidate == lane->control_port)) ||
                (lane->state.retiring_generation && lane->retired_type &&
                 (candidate == lane->retired_data_port ||
                  candidate == lane->retired_control_port))) {
                claimed = 1;
                break;
            }
        }
        if (!claimed) {
            *port = candidate;
            return fd;
        }
        close(fd);
        if (requested) {
            break;
        }
    }
    errno = EADDRINUSE;
    return -1;
}
int wireless_audio_setup(struct receiver *r, const struct ap_setup_descriptor *d,
                         struct setup_stream *stream) {
    if (stream->type == RX_STREAM_MAIN_BUFFERED_AUDIO) {
        return wireless_buffered_setup(r, d, stream);
    }
    const struct cp_audio_engine engine = wireless_audio_engine(r);
    const int audio_index = cp_audio_slot(&engine, stream->type, d->role);
    const char *operation = "data_bind";
    struct wac_wire_format format;
    const int media = stream->type == RX_STREAM_MAIN_HIGH_AUDIO;
    unsigned peer_control = 0, latency_ms = 0, input = 0, peer_data = 0;
    unsigned output_role = WAI_OUTPUT_DISCARD;
    const char *reason = "invalid_request";
    int status = AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    uint64_t previous_id = 0;
    unsigned previous_type = 0;
    if (audio_index < 0) {
        cp_log_puts("audio_setup_rejected=stream_type_not_supported audio_sink=discard");
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    if (d->data_port.present) {
        if (!d->data_port.valid || d->data_port.value > UINT16_MAX) {
            reason = "invalid_input_port";
            goto reject;
        }
        peer_data = (unsigned)d->data_port.value;
        input = peer_data != 0;
    }
    if (input && stream->type != RX_STREAM_MAIN_AUDIO) {
        reason = "input_stream_type_not_supported";
        goto reject;
    }
    if (input && d->role != AP_SETUP_ROLE_SPEECH_RECOGNITION &&
        d->role != AP_SETUP_ROLE_TELEPHONY) {
        reason = "input_role_not_supported";
        goto reject;
    }
    if (d->role != AP_SETUP_ROLE_ABSENT &&
        (!d->role_allowed || (media && d->role != AP_SETUP_ROLE_MEDIA))) {
        reason = "audio_type_not_supported";
        goto reject;
    }
    if (stream->type == RX_STREAM_MAIN_AUDIO) {
        unsigned pcm_role;
        if (ap_setup_pcm_role(d->role, &pcm_role)) {
            if (!input && pcm_role == WAI_PCM_ANNOUNCEMENT) {
                output_role = WAI_OUTPUT_ALERT;
            } else if (pcm_role == WAI_PCM_TELEPHONY) {
                output_role = WAI_OUTPUT_TELEPHONY;
            }
        }
    }
    if (media && d->role == AP_SETUP_ROLE_ABSENT) {
        reason = "explicit_media_required";
        goto reject;
    }
    if ((media || input) && d->latency_ms.present) {
        if (!d->latency_ms.valid ||
            d->latency_ms.value > (input ? WAM_LATENCY_MAX_MS : WAI_MEDIA_BUFFER_MAX_MS)) {
            reason = "media_latency_outside_buffer_policy";
            goto reject;
        }
        latency_ms = (unsigned)d->latency_ms.value;
    }
    /* A live media stream of the other type is handed over (cp_audio_open). */
    if ((r->audio[audio_index].state.active &&
         (r->audio[audio_index].type != stream->type ||
          r->audio[audio_index].audio_type != ap_setup_normalized_role(d->role)) &&
         !(media && cp_audio_media_lane(&r->audio[audio_index]))) ||
        r->audio_service.stopping) {
        reason = "lane_already_active";
        status = AP_HTTP_RESPONSE_INVALID_STATE;
        goto reject;
    }
    if (d->control_port.present && (!d->control_port.valid || d->control_port.value > UINT16_MAX ||
                                    (!media && d->control_port.value != 0))) {
        reason = "peer_control_mode_not_supported";
        goto reject;
    }
    if (d->control_port.valid) {
        peer_control = (unsigned)d->control_port.value;
    }
    stream->format = d->format.value;
    if (!d->format.valid || (input ? !wam_rtp_rate(stream->format)
                                   : (!wac_wire_format(stream->format, &format) ||
                                      (media ? format.encoding != WAC_AAC_LC
                                             : (format.encoding != WAC_LPCM &&
                                                !(output_role && format.encoding == WAC_OPUS)))))) {
        reason = "format_not_supported";
        goto reject;
    }
    /* Keep the negotiated codec routes unchanged: legacy WLAN LPCM is
     * diagnostic discard; explicit Opus roles and AAC own native output. */
    if (!input && format.encoding != WAC_OPUS) {
        output_role = WAI_OUTPUT_DISCARD;
    }
    if (input && d->samples_per_frame.present &&
        (!d->samples_per_frame.valid || d->samples_per_frame.value != WAM_FRAME_SAMPLES)) {
        reason = "input_packet_geometry_not_supported";
        goto reject;
    }
    if (media && d->samples_per_frame.present &&
        (!d->samples_per_frame.valid || d->samples_per_frame.value != WAC_AAC_FRAME_SAMPLES)) {
        reason = "samples_per_frame_not_supported";
        goto reject;
    }
    if (media && d->frames_per_packet.present &&
        (!d->frames_per_packet.valid || d->frames_per_packet.value != WAC_AAC_UNITS_PER_PACKET)) {
        reason = "frames_per_packet_not_supported";
        goto reject;
    }
    if (d->sample_rate.present &&
        (!d->sample_rate.valid ||
         d->sample_rate.value != (input ? wam_rtp_rate(stream->format) : format.rate))) {
        reason = "sample_rate_mismatch";
        goto reject;
    }
    stream->id = d->id.value;
    if (!d->id.valid) {
        reason = "connection_id_missing";
        status = AP_HTTP_RESPONSE_BAD_REQUEST;
        goto reject;
    }
    status = receiver_reserve_setup_id(r, stream);
    if (status != AP_HTTP_RESPONSE_OK) {
        return status;
    }
    {
        struct cp_audio_lane *a = &r->audio[audio_index];
        struct cp_audio_lane request = {.type = stream->type,
                                        .audio_type = d->role,
                                        .id = stream->id,
                                        .format = stream->format,
                                        .input = input,
                                        .output_role = output_role,
                                        .connection_id_present = 1,
                                        .peer_data_port = peer_data,
                                        .peer_control_port = peer_control,
                                        .latency_ms = latency_ms};
        int fd, control_fd;
        previous_id = a->id;
        previous_type = (unsigned)a->type;
        request.role = audio_focus_role(&request);
        request.focus_required = media || input || output_role;
        request.capture = input && !output_role;
        if (cp_audio_inherited_ports(a, stream->type, &request.data_port, &request.control_port)) {
            /* The retiring configuration keeps its ports; the new lane waits.
             * A handed-over stream of the other type keeps its own. */
        } else {
            fd = wireless_audio_bind_port(r, &request.data_port,
                                          WCP_BIND_PORT(wai_data_port((unsigned)audio_index)));
            if (fd < 0) {
                goto resource_failure;
            }
            operation = "control_bind";
            control_fd = wireless_audio_bind_port(
                r, &request.control_port, WCP_BIND_PORT(wai_control_port((unsigned)audio_index)));
            close(fd);
            if (control_fd < 0) {
                goto resource_failure;
            }
            close(control_fd);
        }
        /* Ports are reserved for the reply; only the child opens runtime sockets.
         * A competing bind is caught by asynchronous service readiness. */
        operation = "hmi_begin";
        errno = 0;
        const struct cp_audio_engine e = wireless_audio_engine(r);
        if (!cp_audio_open(&e, (unsigned)audio_index, &request, airplay_clock_now_ms())) {
            r->audio[audio_index].id = previous_id;
            r->audio[audio_index].type = previous_type;
            goto resource_failure;
        }
        stream->audio_lane_present = 1;
        stream->audio_lane = (unsigned)audio_index;
        stream->data_port = a->data_port;
        stream->control_port = a->control_port;
    }
    return RX_AUDIO_SETUP_PENDING;
resource_failure:
    cp_log_printf("audio_resource_failure errno=%d operation=%s audio_sink=%s\n", errno, operation,
                  media ? "qnx_media_helper" : "discard");
    return AP_HTTP_RESPONSE_UNAVAILABLE;
reject:
    cp_log_printf("audio_setup_rejected=%s audio_sink=%s\n", reason,
                  media ? "qnx_media_helper" : "discard");
    return status;
}
int wireless_video_has_view_areas(const struct receiver *r) {
    struct bp_view v;
    unsigned list, count, entry, obj, areas, area_count;
    uint64_t type;
    if (!bp_open(&v, r->info, r->info_n) || !bp_dict(&v, v.root, "displays", &list) ||
        !bp_array_count(&v, list, &count)) {
        return 0;
    }
    for (unsigned i = 0; i < count; i++) {
        if (bp_array_at(&v, list, i, &entry) && bp_dict(&v, entry, "type", &obj) &&
            bp_uint(&v, obj, &type) && type == RX_STREAM_SCREEN_CLUSTER &&
            bp_dict(&v, entry, "viewAreas", &areas) && bp_array_count(&v, areas, &area_count) &&
            area_count > CV_VIEW_CLASSIC) {
            return 1;
        }
    }
    return 0;
}
int wireless_video_has_pending_close(const struct receiver *r) {
    return cp_video_closer_pending(&r->core.closer);
}
void wireless_video_close_tick(struct receiver *r, uint64_t now) {
    cp_video_closer_tick(&r->core.closer, now, cp_video_owner_detached, NULL);
}
/* Receiver screen slots index the shared demand and close records directly. */
typedef char rx_screen_slots_match[((int)RX_SCREEN_MAIN == (int)CP_VIDEO_MAIN &&
                                    (int)RX_SCREEN_CLUSTER == (int)CP_VIDEO_CLUSTER)
                                       ? 1
                                       : -1];
static uint64_t video_generation(const struct receiver *r) {
    return r->host ? r->host->session->generation : 0;
}
void wireless_video_lane_close(struct receiver *r, unsigned screen_index, const char *reason) {
    cp_session_screen_close(&r->core, screen_index, video_generation(r), reason);
}
int wireless_video_setup(struct receiver *r, const struct ap_setup_descriptor *d,
                         struct setup_stream *stream) {
    const int screen_index = wlan_media_index(stream->type);
    const struct video_lane *lane;
    struct cp_video_lane_state *state;
    struct cv_request request;
    int status;
    if (screen_index < 0) {
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    lane = &r->screens[screen_index];
    state = &r->core.screen[screen_index];
    if (!lane->video_enabled) {
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    if (state->opened) {
        return AP_HTTP_RESPONSE_INVALID_STATE;
    }
    if (!d->id.valid) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    stream->id = d->id.value;
    status = receiver_reserve_setup_id(r, stream);
    if (status != AP_HTTP_RESPONSE_OK) {
        return status;
    }
    memset(&request, 0, sizeof(request));
    request.mode = CV_CHACHA;
    request.port =
        WCP_BIND_PORT(screen_index == RX_SCREEN_CLUSTER ? WCP_CLUSTER_PORT : WCP_VIDEO_PORT);
    cp_ip_v4(&request.bind, r->bind_address.s_addr);
    cp_ip_v4(&request.peer, r->peer_address.s_addr);
    request.connection_id = stream->id;
    memcpy(request.key, r->verify.shared, sizeof(request.key));
    if (!cp_session_screen_open(&r->core, (unsigned)screen_index, &request, video_generation(r),
                                receiver_video_ipc_progress, r)) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    stream->data_port = state->port;
    return AP_HTTP_RESPONSE_OK;
}
void wireless_video_close(struct receiver *r) {
    cp_session_screens_end(&r->core, video_generation(r), airplay_clock_now_ms());
}
int wireless_video_screen_uuid(struct receiver *r, unsigned screen, char *uuid) {
    struct bp_view v;
    unsigned list, count, entry, obj;
    uint64_t type;
    const unsigned char *text;
    size_t n;
    if (!bp_open(&v, r->info, r->info_n) || !bp_dict(&v, v.root, WM_FIELD_DISPLAYS, &list) ||
        !bp_array_count(&v, list, &count)) {
        return 0;
    }
    for (unsigned i = 0; i < count; i++) {
        if (bp_array_at(&v, list, i, &entry) && bp_dict(&v, entry, WC_TYPE, &obj) &&
            bp_uint(&v, obj, &type) &&
            type == (screen == RX_SCREEN_MAIN ? RX_STREAM_SCREEN_MAIN : RX_STREAM_SCREEN_CLUSTER) &&
            bp_dict(&v, entry, AP_STREAM_FIELD_UUID, &obj) &&
            bp_bytes(&v, obj, BP_ASCII_STRING, &text, &n) && n == sizeof(r->cluster_uuid) - 1) {
            memcpy(uuid, text, n);
            uuid[n] = 0;
            return 1;
        }
    }
    return 0;
}
int wireless_video_tick(struct receiver *r, uint64_t now_ms) {
    const struct cp_event_port port = wlan_event_port(r);
    /* A command for demand read this tick waits for the next one. */
    if (!cp_session_video_step(&r->core, &port, now_ms)) {
        return 0;
    }
    cp_session_screens_tick(&r->core, video_generation(r), now_ms);
    return 1;
}
