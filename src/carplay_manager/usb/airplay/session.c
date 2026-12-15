#include "session.h"
#include "../../session/streams.h"
#include "../../session/engine.h"
#include "../../session/feedback.h"
#include "../../session/request.h"
#include "../../session/io.h"
#include "../../session/command.h"
#include "../../session/buffered_setup.h"
#include "../../airplay/setup.h"
#include "../../../common/airplay/stream.h"
#include "../../profile/commands.h"
#include "../../../common/carplay_video/receiver_ipc.h"
#include "../../../common/async_log.h"
#include "../../airplay/clock.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
/* Type 103 is the buffered AAC media lane (user decision 2026-12-02), shared
 * with WLAN through session/buffered_setup and session/buffered. */
static int playback_reply_event(struct usb_airplay_session *);
static const uint64_t setup_types[] = {RX_STREAM_MAIN_AUDIO, RX_STREAM_ALT_AUDIO,
                                       RX_STREAM_MAIN_BUFFERED_AUDIO, RX_STREAM_SCREEN_MAIN,
                                       RX_STREAM_SCREEN_CLUSTER};
/* The WLAN role set for types 100/101, limited to PCM (user-approved item 13,
 * 2026-11-08). A stream without audioType is refused in audio_format. */
static const enum ap_setup_role setup_roles[] = {AP_SETUP_ROLE_ABSENT,
                                                 AP_SETUP_ROLE_DEFAULT,
                                                 AP_SETUP_ROLE_COMPATIBILITY,
                                                 AP_SETUP_ROLE_ALERT,
                                                 AP_SETUP_ROLE_MEDIA,
                                                 AP_SETUP_ROLE_TELEPHONY,
                                                 AP_SETUP_ROLE_SPEECH_RECOGNITION};
static const struct ap_setup_policy setup_policy = {
    setup_types, sizeof(setup_types) / sizeof(setup_types[0]), setup_roles,
    sizeof(setup_roles) / sizeof(setup_roles[0])};
static int index_for(uint64_t type) {
    return type == RX_STREAM_SCREEN_MAIN      ? WIRED_SCREEN_MAIN
           : type == RX_STREAM_SCREEN_CLUSTER ? WIRED_SCREEN_CLUSTER
                                              : -1;
}
/* Wired screens index the shared demand and close records directly. */
typedef char wired_screen_slots_match[((int)WIRED_SCREEN_MAIN == (int)CP_VIDEO_MAIN &&
                                       (int)WIRED_SCREEN_CLUSTER == (int)CP_VIDEO_CLUSTER)
                                          ? 1
                                          : -1];
void usb_airplay_session_init(struct usb_airplay_session *s) {
    memset(s, 0, sizeof(*s));
    usb_airplay_audio_init(&s->audio);
    usb_airplay_settings_init(&s->settings);
    cp_session_init(&s->core);
    cp_channel_clear(&s->event);
}
static void retire_commands(struct usb_airplay_session *s) {
    if (s->core.events.transaction[CP_EVENT_COMMAND].pending) {
        cp_hmi_fail(&s->core.hmi, &s->platform.hmi, WD_ERR_SESSION_CLOSED,
                    s->core.events.transaction[CP_EVENT_COMMAND].pending);
    }
    cp_hmi_reset(&s->core.hmi);
    s->core.events.transaction[CP_EVENT_COMMAND].pending = 0;
    s->core.events.transaction[CP_EVENT_COMMAND].deadline = 0;
    if (s->platform.withdraw) {
        s->platform.withdraw(s->platform.context);
    }
}
void usb_airplay_session_stop(struct usb_airplay_session *s) {
    retire_commands(s);
    s->playback_pending = 0;
    usb_airplay_settings_stop(&s->settings);
    usb_airplay_audio_stop(&s->audio, airplay_clock_now_ms());
    cp_session_screens_end(&s->core, 0, airplay_clock_now_ms());
    /* Retain the one live helper owner until server_reap; never copy or wipe it. */
    mss_wipe(s->screen, sizeof(s->screen));
    s->clock = NULL;
    cp_session_release(&s->core, CP_PHASE_END);
    cp_channel_clear(&s->event);
}
int usb_airplay_session_ready(const struct usb_airplay_session *s,
                              const struct usb_airplay_control *c, int event_fd) {
    return c->session->record.accepted && event_fd >= 0 &&
           !cp_phase_finishing(s->core.lifetime.phase);
}
int usb_airplay_session_started(const struct usb_airplay_session *s,
                                const struct usb_airplay_control *c, int event_fd) {
    return usb_airplay_session_ready(s, c, event_fd) && c->session->record.delivered;
}
/* Protocol identifiers only: bounded single-line names, never command params.
 * Query/fragment text in a request path is excluded from diagnostics. */
static void diagnostic_name(char out[WIRED_DIAGNOSTIC_NAME_BYTES + 1], const unsigned char *p,
                            size_t n) {
    size_t used = 0;
    while (used < n && used < WIRED_DIAGNOSTIC_NAME_BYTES && p[used] != '?' && p[used] != '#') {
        unsigned char c = p[used];
        out[used] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                            c == '/' || c == '_' || c == '-' || c == '.'
                        ? (char)c
                        : '?';
        ++used;
    }
    out[used] = 0;
}
static int response(struct usb_airplay_control *c, struct usb_airplay_control_owner owner,
                    unsigned status, const char *type, const unsigned char *p, size_t n,
                    uint64_t now) {
    const struct ap_http_request *q = usb_airplay_control_reply_request(c);
    char path[WIRED_DIAGNOSTIC_NAME_BYTES + 1];
    if (!q) {
        return usb_airplay_control_session_reply(c, owner, status, type, p, n, now);
    }
    diagnostic_name(path, (const unsigned char *)q->path, strlen(q->path));
    cp_log_printf("wired_session_response method=%s status=%u path=%s\n", q->method, status, path);
    return usb_airplay_control_session_reply(c, owner, status, type, p, n, now);
}
/* The request being handled: the engine port context. */
struct wired_request {
    struct usb_airplay_session *session;
    const char *channel;
    struct usb_airplay_control *control;
    struct usb_airplay_control_owner owner;
    const struct ap_http_request *request;
    const struct sockaddr_in6 *local, *peer;
    struct bp_writer *writer;
    uint64_t now;
    const struct cp_session_port *port;
};
static void command_received(void *context, const struct bp_view *v, const unsigned char *p,
                             size_t len) {
    const char *channel = ((struct wired_request *)context)->channel;
    (void)v; /* The command name below is enough; SETUP bodies stay logged. */
    char name[WIRED_DIAGNOSTIC_NAME_BYTES + 1];
    diagnostic_name(name, p, len);
    cp_log_printf("wired_command channel=%s type=%s type_bytes=%lu truncated=%u\n", channel, name,
                  (unsigned long)len, len > WIRED_DIAGNOSTIC_NAME_BYTES);
}
static void command_bluetooth(void *context, const char *address) {
    struct wired_request *c = context;
    struct usb_airplay_session *s = c->session;
    int accepted = s->platform.bluetooth_handoff &&
                   s->platform.bluetooth_handoff(s->platform.context, address);
    cp_log_printf("wired_bluetooth_handoff channel=%s accepted=%d completion=unconfirmed\n",
                  c->channel, accepted);
}
static const struct cp_command_policy command_policy = {.received = command_received,
                                                        .bluetooth = command_bluetooth};
static int alive(void *context) {
    struct usb_airplay_session *s = context;
    return !cp_phase_finishing(s->core.lifetime.phase) &&
           (!s->platform.alive || s->platform.alive(s->platform.context));
}
/* A blocking owner open keeps draining detached owners, as on WLAN. */
static int video_progress(void *context) {
    struct usb_airplay_session *s = context;
    cp_video_closer_tick(&s->core.closer, airplay_clock_now_ms(), cp_video_owner_detached, NULL);
    return alive(s);
}
static int audio_index(uint64_t type) {
    return type == RX_STREAM_MAIN_AUDIO  ? WIRED_AUDIO_MAIN
           : type == RX_STREAM_ALT_AUDIO ? WIRED_AUDIO_ALT
                                         : -1;
}
/* Diagnostic name for a received audioType: only allowlisted role names are
 * echoed; anything else is reported as unrecognized with its byte length. */
static const char *audio_role_name(const unsigned char *role, size_t size) {
    const char *name = ap_setup_role_name(ap_setup_classify_role(role, size));
    return name ? name : "unrecognized";
}
static int audio_rejected(unsigned lane, const char *reason, const unsigned char *role,
                          size_t role_size, int format_present, uint64_t format) {
    cp_log_printf("wired_audio_rejected lane=%u reason=%s audio_type=%s audio_type_bytes=%lu "
                  "format_present=%d format=%llu\n",
                  lane, reason, role ? audio_role_name(role, role_size) : "absent",
                  (unsigned long)role_size, format_present, (unsigned long long)format);
    return 0;
}
/* Routes come from the explicit audioType, as on WLAN; nothing is guessed
 * from modesChanged. default/compatibility take the lane's fixed PCM route:
 * main 48 kHz stereo plays as media, main 16 kHz mono and the alt lane as
 * announcement. Capture requires an explicit telephony/speechRecognition role. */
static int audio_format(struct usb_airplay_session *s, const struct ap_setup_descriptor *d,
                        unsigned lane, uint64_t *format, unsigned *route, unsigned *peer_port) {
    const unsigned char *role = d->role_text;
    size_t size = d->role_size;
    (void)s;
    *route = WAI_PCM_ANNOUNCEMENT;
    *peer_port = 0;
    *format = 0;
    int format_present = d->format.present;
    if (!d->format.valid) {
        return audio_rejected(lane, format_present ? "format_not_integer" : "format_absent", NULL,
                              0, format_present, 0);
    }
    *format = d->format.value;
    if (d->role == AP_SETUP_ROLE_ABSENT) {
        return audio_rejected(lane, "audio_type_absent", NULL, 0, 1, *format);
    }
    if (d->role == AP_SETUP_ROLE_INVALID) {
        return audio_rejected(lane, "audio_type_not_ascii", NULL, 0, 1, *format);
    }
    int fixed = d->role == AP_SETUP_ROLE_DEFAULT || d->role == AP_SETUP_ROLE_COMPATIBILITY;
    if (!d->role_allowed) {
        return audio_rejected(lane, "audio_type_not_supported", role, size, 1, *format);
    }
    if (!fixed && lane != WIRED_AUDIO_MAIN) {
        return audio_rejected(lane, "audio_type_not_supported_on_lane", role, size, 1, *format);
    }
    if (fixed) {
        *route = lane == WIRED_AUDIO_MAIN && *format == WAC_FORMAT_PCM_S16_48000_STEREO
                     ? WAI_PCM_MEDIA
                     : WAI_PCM_ANNOUNCEMENT;
    } else if (!ap_setup_pcm_role(d->role, route)) {
        return audio_rejected(lane, "audio_type_not_supported", role, size, 1, *format);
    }
    if (d->data_port.present) {
        if (!d->data_port.valid || d->data_port.value > UINT16_MAX) {
            return audio_rejected(lane, "data_port_invalid", role, size, 1, *format);
        }
        *peer_port = (unsigned)d->data_port.value;
    }
    if (*peer_port && *route != WAI_PCM_TELEPHONY && *route != WAI_PCM_SPEECH) {
        return audio_rejected(lane, "input_role_not_supported", role, size, 1, *format);
    }
    if (d->control_port.present && (!d->control_port.valid || d->control_port.value > UINT16_MAX)) {
        return audio_rejected(lane, "control_port_invalid", role, size, 1, *format);
    }
    int valid = wai_pcm_geometry_valid((unsigned)d->type.value, *format, *route, *peer_port);
    cp_log_printf("wired_audio_role=resolved fixed=%d lane=%u role=%u format=%llu input=%u "
                  "valid=%d\n",
                  fixed, lane, *route, (unsigned long long)*format, *peer_port != 0, valid);
    return valid;
}
/* Admission of one entry against the live session, including streams this
 * request already accepted. */
static unsigned setup_admit(const struct wired_request *ctx, const struct ap_setup_descriptor *d,
                            uint64_t *format, unsigned *role, unsigned *peer_port) {
    struct usb_airplay_session *s = ctx->session;
    uint64_t type = d->type.value;
    if (!d->dictionary_valid || !d->type.valid) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    cp_log_printf("wired_setup_stream type=%llu\n", (unsigned long long)type);
    int index = index_for(type), lane = audio_index(type);
    if (!d->type_allowed || (index == WIRED_SCREEN_CLUSTER && !ctx->control->alt_screen)) {
        cp_log_printf("wired_setup_rejected type=%llu reason=%s\n", (unsigned long long)type,
                      index < 0 && lane < 0 ? "stream_type_not_supported"
                                            : "alt_screen_not_negotiated");
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    /* Stock wired PCM 100/101 does not consume a connection ID. Screens
     * require it for key derivation; a supplied ID must always be valid. */
    if ((d->id.present && !d->id.integer) ||
        (index >= 0 &&
         (!d->id.present || !d->uuid_valid || d->uuid_size != sizeof(s->screen[index].uuid) - 1 ||
          memchr(d->uuid, 0, d->uuid_size)))) {
        cp_log_printf("wired_setup_rejected type=%llu reason=invalid_stream_identity "
                      "id_present=%u\n",
                      (unsigned long long)type, d->id.present);
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    if (lane >= 0 && !audio_format(s, d, (unsigned)lane, format, role, peer_port)) {
        cp_log_printf("wired_setup_rejected type=%llu reason=audio_format\n",
                      (unsigned long long)type);
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    if (index >= 0 && s->core.screen[index].owner >= 0) {
        cp_log_printf("wired_setup_rejected type=%llu reason=stream_already_active\n",
                      (unsigned long long)type);
        return AP_HTTP_RESPONSE_INVALID_STATE;
    }
    if (d->id.present && cp_stream_ids_used(&s->core.ids, d->id.value)) {
        cp_log_printf("wired_setup_rejected type=%llu reason=stream_id_reused\n",
                      (unsigned long long)type);
        return AP_HTTP_RESPONSE_INVALID_STATE;
    }
    return AP_HTTP_RESPONSE_OK;
}
/* An exposed identity stays reserved for the epoch even if the entry fails. */
static int setup_reserve(struct usb_airplay_session *s, const struct ap_setup_descriptor *d) {
    return !d->id.present || cp_stream_ids_reserve(&s->core.ids, d->id.value);
}
static struct cp_setup_result buffered_refused(uint64_t type, const char *reason, unsigned status) {
    cp_log_printf("wired_setup_rejected type=%llu reason=%s\n", (unsigned long long)type, reason);
    return (struct cp_setup_result){CP_SETUP_ERROR, status};
}
/* Type 103 on the session's USB IPv6 tuple; identity as on WLAN. */
static struct cp_setup_result buffered_open(const struct wired_request *ctx,
                                            const struct ap_setup_descriptor *d,
                                            struct setup_stream *stream) {
    struct usb_airplay_session *s = ctx->session;
    const struct cp_audio_lane *lane = &s->audio.lane[WIRED_AUDIO_MEDIA];
    uint64_t type = d->type.value;
    if (!cp_buffered_setup_profile_matches(d, ctx->control->main_buffered != 0)) {
        return buffered_refused(type, "buffered_profile", AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT);
    }
    if ((lane->state.active && lane->type != RX_STREAM_MAIN_BUFFERED_AUDIO) ||
        s->audio.helper.stopping || s->audio.buffered.pending) {
        return buffered_refused(type, "buffered_lane_busy", AP_HTTP_RESPONSE_INVALID_STATE);
    }
    unsigned status =
        cp_buffered_stream_id(&s->core.ids, d, s->audio.next_generation + 1, &stream->id);
    if (status != AP_HTTP_RESPONSE_OK) {
        return buffered_refused(type, "buffered_stream_identity", status);
    }
    stream->connection_id_present = d->id.present;
    stream->format = d->format.value;
    struct cp_ip_address local, peer;
    cp_ip_v6(&local, ctx->local);
    cp_ip_v6(&peer, ctx->peer);
    if (!usb_airplay_audio_buffered(&s->audio, d, stream->id, &local, &peer, ctx->now)) {
        return buffered_refused(type, "buffered_lane_open", AP_HTTP_RESPONSE_UNAVAILABLE);
    }
    stream->data_port = lane->data_port;
    stream->audio_buffer_bytes = BAP_BUFFER_BYTES;
    stream->audio_lane_present = 1;
    stream->audio_lane = WIRED_AUDIO_MEDIA;
    cp_log_printf("wired_buffered_setup accepted=aac_lc_48000_stereo packet_format=%s "
                  "data_port=%u stream_id_present=%u\n",
                  d->apap.value ? "apap" : "rtp", lane->data_port, d->id.present);
    return (struct cp_setup_result){CP_SETUP_WAIT, AP_HTTP_RESPONSE_OK};
}
static struct cp_setup_result stream_open(void *context, const struct ap_setup_descriptor *d,
                                          struct setup_stream *stream) {
    const struct wired_request *ctx = context;
    struct usb_airplay_session *s = ctx->session;
    uint64_t format = 0, now = ctx->now;
    unsigned role = 0, peer_port = 0;
    unsigned status = setup_admit(ctx, d, &format, &role, &peer_port);
    if (status != AP_HTTP_RESPONSE_OK) {
        return (struct cp_setup_result){CP_SETUP_ERROR, status};
    }
    if (d->type.value == RX_STREAM_MAIN_BUFFERED_AUDIO) {
        return buffered_open(ctx, d, stream);
    }
    if (!setup_reserve(s, d)) {
        return (struct cp_setup_result){CP_SETUP_ERROR, AP_HTTP_RESPONSE_UNAVAILABLE};
    }
    stream->id = d->id.value;
    stream->connection_id_present = d->id.present;
    int index = index_for(stream->type);
    if (index >= 0) {
        struct cv_request request;
        memset(&request, 0, sizeof(request));
        request.mode = CV_AES_CTR;
        request.port = index == WIRED_SCREEN_MAIN ? CV_WIRELESS_MAIN_PORT : CV_USB_PORT;
        request.connection_id = d->id.value;
        cp_ip_v6(&request.bind, ctx->local);
        cp_ip_v6(&request.peer, ctx->peer);
        if (!usb_airplay_control_screen_keys(ctx->control, ctx->owner, d->id.value, request.key,
                                             request.iv, now)) {
            mss_wipe(&request, sizeof(request));
            return (struct cp_setup_result){CP_SETUP_ERROR, AP_HTTP_RESPONSE_UNAVAILABLE};
        }
        struct usb_airplay_screen *screen = &s->screen[index];
        struct cp_video_lane_state *state = &s->core.screen[index];
        if (!cp_session_screen_open(&s->core, (unsigned)index, &request, 0, video_progress, s)) {
            return (struct cp_setup_result){CP_SETUP_ERROR, AP_HTTP_RESPONSE_UNAVAILABLE};
        }
        memcpy(screen->uuid, d->uuid, d->uuid_size);
        screen->uuid[d->uuid_size] = 0;
        stream->data_port = state->port;
        return (struct cp_setup_result){CP_SETUP_READY, AP_HTTP_RESPONSE_OK};
    }
    int selected = cp_audio_slot(&s->audio.engine, stream->type, d->role);
    if (selected < 0) {
        return (struct cp_setup_result){CP_SETUP_ERROR, AP_HTTP_RESPONSE_UNAVAILABLE};
    }
    unsigned lane = (unsigned)selected;
    struct cp_ip_address bind_address, peer_address;
    cp_ip_v6(&bind_address, ctx->local);
    cp_ip_v6(&peer_address, ctx->peer);
    if (!usb_airplay_audio_instance(&s->audio, lane, stream->type, d->role, d->id.value,
                                    d->id.present, format, role, peer_port, &bind_address,
                                    &peer_address, now)) {
        return (struct cp_setup_result){CP_SETUP_ERROR, AP_HTTP_RESPONSE_UNAVAILABLE};
    }
    stream->audio_lane_present = 1;
    stream->audio_lane = lane;
    stream->format = format;
    stream->data_port = s->audio.lane[lane].data_port;
    stream->control_port = s->audio.lane[lane].control_port;
    return (struct cp_setup_result){CP_SETUP_WAIT, AP_HTTP_RESPONSE_OK};
}
static int port_reply(void *context, unsigned status, const char *type, const unsigned char *body,
                      size_t size) {
    const struct wired_request *r = context;
    return response(r->control, r->owner, status, type, body, size, r->now);
}
static void port_body_diagnostic(void *context, const char *stage, const struct bp_view *v) {
    (void)context;
    if (v) {
        usb_airplay_control_log_plist(stage, v, v->root);
    }
}
static void port_stage_diagnostic(void *context, const char *stage) {
    const struct wired_request *r = context;
    const struct usb_airplay_session *s = r->session;
    if (strcmp(stage, "teardown")) {
        return;
    }
    cp_log_printf("wired_teardown mono_ms=%llu body_bytes=%lu record_written=%u "
                  "main_screen=%u cluster_screen=%u main_audio=%u alt_audio=%u "
                  "pending_command=%u\n",
                  (unsigned long long)r->now, (unsigned long)r->request->body,
                  s->core.record.delivered, s->core.screen[WIRED_SCREEN_MAIN].identity_set,
                  s->core.screen[WIRED_SCREEN_CLUSTER].identity_set,
                  s->audio.lane[WIRED_AUDIO_MAIN].state.started,
                  s->audio.lane[WIRED_AUDIO_ALT].state.started,
                  s->core.events.transaction[CP_EVENT_COMMAND].pending);
}
/* The control channel admitted this SETUP; the session SETUP is the
 * control's. Stream SETUP needs a dictionary body. */
static int port_setup(void *context, const struct ap_http_request *q, const unsigned char *body) {
    const struct wired_request *r = context;
    struct bp_view v;
    unsigned streams;
    if (!bp_open(&v, body, q->body) || !bp_dict_valid(&v, v.root)) {
        return port_reply(context, AP_HTTP_RESPONSE_BAD_REQUEST, NULL, NULL, 0);
    }
    /* Field names, kinds and public scalars only; key material is redacted.
     * A rejected stream must be diagnosable from one capture. */
    usb_airplay_control_log_plist("setup", &v, v.root);
    /* The control channel keeps the session SETUP before the session exists;
     * here a body without streams is a second session SETUP. */
    int stream_setup = bp_dict(&v, v.root, AP_STREAM_FIELD_LIST, &streams);
    /* One deferred stream SETUP at a time, as on WLAN. */
    if (stream_setup && r->session->core.setup.active) {
        return port_reply(context, AP_HTTP_RESPONSE_INVALID_STATE, NULL, NULL, 0);
    }
    struct cp_admission admission =
        cp_phase_admit(r->session->core.lifetime.phase,
                       stream_setup ? CP_REQUEST_STREAM_SETUP : CP_REQUEST_SESSION_SETUP);
    if (admission.action == CP_ADMIT_FAIL) {
        return 0;
    }
    if (admission.action == CP_ADMIT_REFUSE) {
        return port_reply(context, admission.status, NULL, NULL, 0);
    }
    return cp_session_stream_setup(&r->session->core, r->port, &v, streams);
}
static void port_auxiliary_diagnostic(void *context, const char *source,
                                      const struct ap_http_request *q, const unsigned char *body) {
    (void)context;
    usb_airplay_control_log_request(source, q, body);
}
static void port_withdraw(void *context) {
    retire_commands(((const struct wired_request *)context)->session);
}
/* Stock wired PCM replies with its control port and no connection ID;
 * screens add nothing. */
static const struct cp_stream_entry wired_streams[] = {
    {RX_STREAM_SCREEN_MAIN, CP_STREAM_SCREEN, WIRED_SCREEN_MAIN, 0},
    {RX_STREAM_SCREEN_CLUSTER, CP_STREAM_SCREEN, WIRED_SCREEN_CLUSTER, 0},
    {RX_STREAM_MAIN_AUDIO, CP_STREAM_AUDIO, WIRED_AUDIO_MAIN, CP_SETUP_REPLY_CONTROL_PORT},
    {RX_STREAM_ALT_AUDIO, CP_STREAM_AUDIO, WIRED_AUDIO_ALT, CP_SETUP_REPLY_CONTROL_PORT},
    {RX_STREAM_MAIN_BUFFERED_AUDIO, CP_STREAM_AUDIO, WIRED_AUDIO_MEDIA, CP_SETUP_REPLY_BUFFERED}};
static void port_close_screen(void *owner, unsigned screen, const char *reason) {
    cp_session_screen_close(&((struct usb_airplay_session *)owner)->core, screen, 0, reason);
}
static unsigned settings_open(void *owner, const struct ap_setup_descriptor *d,
                              struct setup_stream *stream) {
    struct usb_airplay_session *s = owner;
    if (!d->seed.integer || (d->id.present && !d->id.integer)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    if (cp_stream_ids_used(&s->core.ids, d->seed.value)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    if (!cp_stream_ids_reserve(&s->core.ids, d->seed.value)) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    return usb_airplay_settings_open(&s->settings, d, stream);
}
static void settings_close(void *owner) {
    usb_airplay_settings_close(&((struct usb_airplay_session *)owner)->settings);
}
static unsigned playback_message(void *context, uint64_t stream,
                                 const struct cp_playback_command *command) {
    struct wired_request *r = context;
    struct usb_airplay_session *s = r->session;
    if (s->playback_pending || s->playback_key == UINT64_MAX) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    uint64_t key = ++s->playback_key;
    unsigned status = s->platform.playback
                          ? s->platform.playback(s->platform.context, key, stream, command, r->now)
                          : AP_HTTP_RESPONSE_UNAVAILABLE;
    if (!status) {
        s->playback_pending = 1;
        s->playback_event = !r->control;
        s->playback_request = *r->request;
    }
    return status;
}
static void playback_closed(void *owner, uint64_t stream) {
    struct usb_airplay_session *s = owner;
    if (s->platform.playback_close) {
        s->platform.playback_close(s->platform.context, stream);
    }
}
static struct cp_session_port session_port(struct wired_request *r) {
    struct usb_airplay_session *s = r->session;
    s->player = (struct cp_playback_player){r, playback_message};
    return (struct cp_session_port){.context = r,
                                    .owner = s,
                                    .reply = port_reply,
                                    .body_diagnostic = port_body_diagnostic,
                                    .stage_diagnostic = port_stage_diagnostic,
                                    .setup = port_setup,
                                    .streams = wired_streams,
                                    .stream_count =
                                        sizeof(wired_streams) / sizeof(wired_streams[0]),
                                    .lane_capacity = CP_SETUP_PENDING_STREAMS,
                                    .audio = &s->audio.engine,
                                    .close_screen = port_close_screen,
                                    .withdraw = port_withdraw,
                                    .queue = &r->control->channel,
                                    .command = &command_policy,
                                    .hmi = &s->platform.hmi,
                                    .channel = r->channel,
                                    .writer = r->writer,
                                    .clock = s->clock,
                                    .receiver_name = r->control->configuration.name,
                                    .auxiliary_diagnostic = port_auxiliary_diagnostic,
                                    .setup_policy = &setup_policy,
                                    .setup_capacity = CP_SETUP_PENDING_STREAMS,
                                    .stream_open = stream_open,
                                    .settings_open = settings_open,
                                    .settings_close = settings_close,
                                    .player = &s->player,
                                    .playback_closed = playback_closed};
}
static int buffered_answer(struct wired_request *r, enum cp_buffered_result rc) {
    const struct cp_buffered *b = &r->session->audio.buffered;
    switch (rc) {
    case CP_BUFFERED_REPLY:
        cp_log_printf("wired_buffered_reply status=%u bytes=%lu\n", b->status,
                      (unsigned long)b->reply_bytes);
        return port_reply(r, b->status, NULL, b->reply_bytes ? b->reply : NULL, b->reply_bytes);
    case CP_BUFFERED_PENDING:
        return 1; /* the request stays lent until the service acknowledges it */
    case CP_BUFFERED_FAIL:
        return 0;
    default:
        return -1;
    }
}
/* Type-103 control on the lent request: -1 when it is not buffered control.
 * A parked command keeps the request lent; pipelined input waits behind it.
 * The deferred stream SETUP answers first, so buffered control is refused
 * while one is pending rather than parked behind it. */
static int wired_buffered(struct wired_request *r, const unsigned char *body) {
    struct usb_airplay_session *s = r->session;
    struct cp_buffered *b = &s->audio.buffered;
    if (b->pending) {
        return buffered_answer(r, cp_buffered_poll(b, &s->audio.engine, WIRED_AUDIO_MEDIA, r->now));
    }
    if (!cp_buffered_method(r->request)) {
        return -1;
    }
    usb_airplay_control_log_request("buffered", r->request, body);
    if (s->core.setup.active) {
        cp_log_puts("wired_buffered_refused reason=setup_pending");
        return port_reply(r, AP_HTTP_RESPONSE_INVALID_STATE, NULL, NULL, 0);
    }
    return buffered_answer(r, cp_buffered_request(b, &s->audio.lane[WIRED_AUDIO_MEDIA],
                                                  r->control->main_buffered != 0, s->clock,
                                                  r->writer, r->request, body, r->now));
}
int usb_airplay_session_request(struct usb_airplay_session *s, struct usb_airplay_control *c,
                                struct usb_airplay_control_owner owner,
                                const struct sockaddr_in6 *local, const struct sockaddr_in6 *peer,
                                struct bp_writer *w, uint64_t now) {
    struct wired_request request = {s, "control", c, owner, NULL, local, peer, w, now, NULL};
    const struct cp_session_port port = session_port(&request);
    request.port = &port;
    /* The deferred stream SETUP reply answers the parked control request. */
    if (s->core.setup.active && c->have_deferred) {
        request.request = &c->deferred.request;
        if (!cp_session_stream_setup_complete(&s->core, &port)) {
            return 0;
        }
    }
    const struct ap_http_request *q;
    const unsigned char *body;
    if (!usb_airplay_control_session_request(c, owner, &q, &body, now)) {
        return 1;
    }
    request.request = q;
    if (s->playback_pending && !s->playback_event) {
        unsigned status = s->platform.playback_poll
                              ? s->platform.playback_poll(s->platform.context, s->playback_key, now)
                              : AP_HTTP_RESPONSE_UNAVAILABLE;
        if (!status) {
            return 1;
        }
        s->playback_pending = 0;
        if (status == AP_HTTP_RESPONSE_OK && !playback_reply_event(s)) {
            return 0;
        }
        return port_reply(&request, status, NULL, NULL, 0);
    }
    int buffered = wired_buffered(&request, body);
    if (buffered >= 0) {
        return buffered;
    }
    if (!cp_session_handle(&s->core, &port, q, body, now)) {
        return 0;
    }
    /* A deferred reply parks the request; the input continues. */
    if (c->state == WIRED_CONTROL_SESSION_PENDING && s->core.setup.active) {
        return usb_airplay_control_session_defer(c, owner, now);
    }
    return 1;
}
/* The event-scheduler port context. */
struct wired_event {
    struct usb_airplay_session *session;
    struct usb_airplay_control *control;
    int event_fd;
};
static int event_emit(void *context, const unsigned char *header, size_t head,
                      const unsigned char *body, size_t size, uint64_t *boundary) {
    struct usb_airplay_session *s = ((struct wired_event *)context)->session;
    if (!cp_channel_queue(&s->event, header, head) || !cp_channel_queue(&s->event, body, size)) {
        return 0;
    }
    *boundary = s->core.events.written + cp_channel_pending(&s->event);
    return 1;
}
static int playback_reply_event(struct usb_airplay_session *s) {
    if (!s->platform.playback_reply) {
        return 1;
    }
    const unsigned char *body = NULL;
    uint64_t stream = 0, boundary;
    size_t n = s->platform.playback_reply(s->platform.context, s->playback_key, &body, &stream);
    if (!n) {
        return 1;
    }
    if (s->event.fd < 0) {
        return 0;
    }
    char header[WIRED_CONTROL_HEADER_BYTES];
    struct wired_event context = {.session = s};
    return cp_event_queue_playback(header, sizeof(header), cp_event_next(&s->core.events), stream,
                                   body, n, event_emit, &context, &boundary) == CP_EVENT_QUEUED;
}
/* An engine reply to an event-channel request queues on that channel. */
static int event_reply(void *context, unsigned status, const char *type, const unsigned char *body,
                       size_t size) {
    const struct wired_request *r = context;
    return cp_channel_reply(&r->session->event, r->request, status, type, body, size);
}
static int event_failure(const struct usb_airplay_session *s, const char *reason, int detail) {
    cp_log_printf("wired_event=failed reason=%s detail=%d pending_cseq=%u last_cseq=%u "
                  "rx_bytes=%zu tx_remaining=%zu\n",
                  reason, detail, s->core.events.transaction[CP_EVENT_COMMAND].pending,
                  s->core.events.sequence, s->event.input_n, cp_channel_pending(&s->event));
    return 0;
}
static int event_delivery_written(void *context, enum cp_event_kind kind) {
    struct usb_airplay_session *s = context;
    if (kind == CP_EVENT_PLAYBACK_PERMISSION) {
        cp_session_playback_written(&s->core);
    } else if (kind == CP_EVENT_VIDEO) {
        cp_session_video_written(&s->core);
    } else {
        cp_session_command_written(&s->core, &s->platform.hmi, airplay_clock_now_ms());
    }
    return 1;
}
static const enum cp_event_kind event_delivery_order[] = {CP_EVENT_COMMAND, CP_EVENT_VIDEO,
                                                          CP_EVENT_PLAYBACK_PERMISSION};
static const struct cp_event_delivery_policy event_delivery_policy = {
    event_delivery_written, event_delivery_order,
    sizeof(event_delivery_order) / sizeof(event_delivery_order[0])};
/* The shared event scheduler (WLAN model): one command write at a time,
 * screen commands before native HMI commands, queued behind replies while
 * the output has room for a whole command. */
static int event_ready(void *context) {
    const struct wired_event *e = context;
    return usb_airplay_session_ready(e->session, e->control, e->event_fd) &&
           e->control->state == WIRED_CONTROL_READY &&
           CP_CHANNEL_TX_BYTES - cp_channel_pending(&e->session->event) >=
               BP_MAX_BYTES + WIRED_CONTROL_HEADER_BYTES;
}
static int event_permission_ready(void *context) {
    const struct wired_event *e = context;
    return e->event_fd >= 0 && e->control->state == WIRED_CONTROL_READY &&
           !cp_phase_finishing(e->session->core.lifetime.phase) &&
           CP_CHANNEL_TX_BYTES - cp_channel_pending(&e->session->event) >=
               BP_MAX_BYTES + WIRED_CONTROL_HEADER_BYTES;
}
static const char *event_screen_uuid(void *context, unsigned screen) {
    const struct wired_event *e = context;
    return e->session->screen[screen].uuid;
}
static void event_screen_failed(void *context, unsigned screen) {
    cp_session_screen_close(&((const struct wired_event *)context)->session->core, screen, 0,
                            "command_failed");
}
static struct cp_event_port event_port(struct wired_event *e, struct bp_writer *w) {
    return (struct cp_event_port){.context = e,
                                  .emit = event_emit,
                                  .writer = w,
                                  .hmi = &e->session->platform.hmi,
                                  .video_ready = event_ready,
                                  .permission_ready = event_permission_ready,
                                  .screen_uuid = event_screen_uuid,
                                  .screen_failed = event_screen_failed,
                                  .command_ready = event_ready};
}
int usb_airplay_session_tick(struct usb_airplay_session *s, struct usb_airplay_control *c,
                             int event_fd, struct bp_writer *w, uint64_t now) {
    if (cp_phase_finishing(s->core.lifetime.phase)) {
        cp_video_closer_tick(&s->core.closer, now, cp_video_owner_detached, NULL);
        return 1;
    }
    if (s->platform.alive && !s->platform.alive(s->platform.context)) {
        return event_failure(s, "owner_lost", 0);
    }
    struct wired_event event = {s, c, event_fd};
    const struct cp_event_port port = event_port(&event, w);
    if (!cp_session_event_deadlines(&s->core, &port, now)) {
        return event_failure(s, "write_timeout", 0);
    }
    cp_session_screens_tick(&s->core, 0, now);
    if (event_fd < 0) {
        return 1;
    }
    /* The channel borrows the server's event socket. */
    s->event.fd = event_fd;
    if (s->playback_pending && s->playback_event) {
        unsigned status = s->platform.playback_poll
                              ? s->platform.playback_poll(s->platform.context, s->playback_key, now)
                              : AP_HTTP_RESPONSE_UNAVAILABLE;
        if (status) {
            s->playback_pending = 0;
            if (status == AP_HTTP_RESPONSE_OK && !playback_reply_event(s)) {
                return event_failure(s, "playback_response", 0);
            }
            if (!cp_channel_reply(&s->event, &s->playback_request, status, NULL, NULL, 0)) {
                return event_failure(s, "playback_reply", 0);
            }
        }
    }
    if (s->core.playback.negotiated && s->platform.playback_event) {
        const unsigned char *body;
        uint64_t stream, boundary;
        size_t n = s->platform.playback_event(s->platform.context, &body, &stream);
        if (n && cp_playback_find(&s->core.playback, stream) >= 0) {
            char header[WIRED_CONTROL_HEADER_BYTES];
            if (cp_event_queue_playback(header, sizeof(header), cp_event_next(&s->core.events),
                                        stream, body, n, event_emit, &event,
                                        &boundary) != CP_EVENT_QUEUED) {
                return event_failure(s, "playback_notification", 0);
            }
        }
    }
    int error = 0;
    enum cp_io io;
    if (cp_channel_pending(&s->event) &&
        !cp_session_event_flush(&s->core, &s->event, &event_delivery_policy, s, now, &io, &error)) {
        return event_failure(s, "write", error);
    }
    enum cp_io in = cp_channel_read(&s->event, now, &error);
    if (in == CP_IO_ERROR && error == EMSGSIZE) {
        return event_failure(s, "input_full", 0);
    }
    if (in == CP_IO_CLOSED || in == CP_IO_ERROR) {
        return event_failure(s, in == CP_IO_ERROR ? "read" : "peer_eof", error);
    }
    struct ap_http_request q;
    s->event.allow_resources = s->core.playback.negotiated;
    enum cp_channel_input parsed;
    while ((parsed = cp_channel_next(&s->event, &q)) == CP_CHANNEL_REQUEST) {
        /* As on WLAN, the event channel acknowledges everything but
         * /command, which goes through the shared engine. */
        struct wired_request request = {s, "event", NULL, {0}, &q, NULL, NULL, NULL, now, NULL};
        const struct cp_playback_player player = {&request, playback_message};
        const struct cp_session_port request_port = {.context = &request,
                                                     .owner = s,
                                                     .reply = event_reply,
                                                     .command = &command_policy,
                                                     .hmi = &s->platform.hmi,
                                                     .channel = "event",
                                                     .player = &player,
                                                     .playback_closed = playback_closed};
        if (!cp_session_event_request(&s->core, &s->event, &request_port, &q,
                                      cp_channel_data(&s->event) + q.head)) {
            return event_failure(s, "dispatch", q.response);
        }
        cp_channel_consume(&s->event, &q);
    }
    if (parsed != CP_CHANNEL_INCOMPLETE) {
        return event_failure(s, parsed == CP_CHANNEL_OVERFLOW ? "input_full" : "parse", parsed);
    }
    if (!cp_session_playback_step(&s->core, &port, now)) {
        return event_failure(s, "playback_permission", 0);
    }
    if (!cp_session_video_step(&s->core, &port, now)) {
        return event_failure(s, "video_command", 0);
    }
    if (!cp_session_command_step(&s->core, &port, now)) {
        return event_failure(s, "hmi_command", 0);
    }
    if (s->core.events.exhausted) {
        return event_failure(s, "cseq_exhausted", 0);
    }
    return 1;
}
