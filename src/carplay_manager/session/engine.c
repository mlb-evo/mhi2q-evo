#include "engine.h"
#include "parameter.h"
#include "../profile/screen_commands.h"
#include "../../common/airplay/stream.h"
#include "../../common/async_log.h"
#include <string.h>
static int reply(const struct cp_session_port *p, unsigned status) {
    return p->reply(p->context, status, NULL, NULL, 0);
}
static const char *data_kind_name(enum ap_setup_data_kind kind) {
    switch (kind) {
    case AP_SETUP_DATA_IAP:
        return "iap";
    case AP_SETUP_DATA_SETTINGS:
        return "settings";
    case AP_SETUP_DATA_PLAYBACK:
        return "playback";
    case AP_SETUP_DATA_OVERLAY:
        return "overlay";
    case AP_SETUP_DATA_UNKNOWN:
        return "unknown";
    case AP_SETUP_DATA_MISSING:
        return "missing";
    default:
        return "none";
    }
}
static void data_setup_log(const struct cp_session *s, const struct ap_setup_descriptor *d) {
    if (!d->type.integer || d->type.value != RX_STREAM_DATA) {
        return;
    }
    /* This is the protocol class UUID, never the peer's instance/client UUID. */
    int canonical =
        d->client_uuid_valid && ap_setup_uuid_valid(d->client_uuid, d->client_uuid_size);
    cp_log_printf(
        "setup_data kind=%s playback_negotiated=%u client_type=%.*s "
        "channel_id_present=%u channel_id_integer=%u channel_id_kind=%u dedicated_present=%u "
        "dedicated_valid=%u dedicated_value=%llu\n",
        data_kind_name(ap_setup_data_kind(d)), s->playback.negotiated,
        canonical ? (int)d->client_uuid_size : (int)(sizeof("invalid") - 1),
        canonical ? (const char *)d->client_uuid : "invalid", d->channel_id.present,
        d->channel_id.integer, d->channel_id_kind, d->wants_dedicated_socket.present,
        d->wants_dedicated_socket.valid, (unsigned long long)d->wants_dedicated_socket.value);
}
static int record(struct cp_session *s, const struct cp_session_port *p,
                  const struct ap_http_request *q, uint64_t now) {
    /* Saved MMI USB exchange: session SETUP -> RECORD -> stream SETUP.
     * Activate the control session, not a yet-unrequested media stream. */
    unsigned status = cp_record_status(q->body);
    if (status != AP_HTTP_RESPONSE_OK) {
        return reply(p, status);
    }
    if (!reply(p, AP_HTTP_RESPONSE_OK)) {
        return 0;
    }
    cp_log_printf("record_control=accepted repeated=%u media_backend=absent\n", s->record.accepted);
    if (p->queue) {
        cp_record_queued(&s->record, p->queue->diagnostic.tx_bytes + cp_channel_pending(p->queue),
                         s->record.accepted ? s->record.queued_at : now);
    }
    if (p->stage_diagnostic) {
        p->stage_diagnostic(p->context, "record");
    }
    return 1;
}
static const struct cp_stream_entry *stream_entry(const struct cp_session_port *p, uint64_t type) {
    for (unsigned i = 0; i < p->stream_count; ++i) {
        if (p->streams[i].type == type) {
            return &p->streams[i];
        }
    }
    return NULL;
}
/* Selective TEARDOWN lanes: screens, then audio lanes. */
struct stream_call {
    struct cp_session *session;
    const struct cp_session_port *port;
};
/* Playback V2 control sessions take lanes after every transport lane; the
 * last one stands for any issued and already closed streamID. Local. */
enum {
    SETTINGS_LANE = 1023,
    PLAYBACK_LANE = 1024,
    PLAYBACK_CLOSED_LANE = PLAYBACK_LANE + CP_PLAYBACK_STREAMS
};
static int playback_lane(const struct cp_session *s, const struct cp_stream_selector *selector) {
    if (!s->playback.negotiated || !selector->stream_id_present ||
        selector->stream_id < CP_PLAYBACK_FIRST_STREAM_ID) {
        return -1;
    }
    if (selector->type != RX_STREAM_DATA) {
        return -3;
    }
    int slot = cp_playback_find(&s->playback, selector->stream_id);
    return slot >= 0 ? PLAYBACK_LANE + slot : slot == -1 ? PLAYBACK_CLOSED_LANE : -3;
}
static int lane_of(void *context, const struct cp_stream_selector *selector) {
    const struct stream_call *call = context;
    const struct cp_session_port *p = call->port;
    if (selector->stream_id_present && selector->stream_id == RX_SETTINGS_STREAM_ID) {
        return selector->type == RX_STREAM_DATA && call->session->settings.known ? SETTINGS_LANE
                                                                                 : -3;
    }
    int playback = playback_lane(call->session, selector);
    if (playback != -1) {
        return playback;
    }
    const struct cp_stream_entry *e = stream_entry(p, selector->type);
    if (e && e->kind == CP_STREAM_AUDIO) {
        int i = cp_audio_select(p->audio, selector->type, selector->id_present, selector->id,
                                selector->role_present, selector->role);
        if (i == -2) {
            return -2;
        }
        /* Unmatched supplied ID must fail identity validation; a type-only
         * already-closed selector is still idempotent. */
        if (i >= 0) {
            return CP_VIDEO_SCREENS + i;
        }
        if (selector->role_present) {
            return -2;
        }
    }
    return !e || e->kind == CP_STREAM_OTHER ? -1
           : e->kind == CP_STREAM_SCREEN    ? (int)e->index
                                            : CP_VIDEO_SCREENS + (int)e->index;
}
static uint64_t lane_identity(void *context, int lane, uint64_t type, unsigned *known) {
    const struct stream_call *c = context;
    if (lane == SETTINGS_LANE) {
        *known = c->session->settings.id_present;
        return c->session->settings.id;
    }
    if (lane >= PLAYBACK_LANE) {
        /* A control session has no streamConnectionID to match. */
        *known = 0;
        return 0;
    }
    if (lane < CP_VIDEO_SCREENS) {
        *known = c->session->screen[lane].identity_set;
        return c->session->screen[lane].id;
    }
    const struct cp_audio_lane *a = &c->port->audio->lane[lane - CP_VIDEO_SCREENS];
    if (a->type != type && a->retired_type == type) {
        /* A media handover replaced this stream on its shared lane. */
        *known = a->retired_id_present;
        return a->retired_id;
    }
    *known = a->connection_id_present && a->type == type;
    return a->id;
}
static unsigned lane_close(void *context, int lane, uint64_t type) {
    const struct stream_call *c = context;
    const struct cp_session_port *p = c->port;
    if (lane == SETTINGS_LANE) {
        unsigned active = c->session->settings.opened;
        if (p->settings_close) {
            p->settings_close(p->owner);
        }
        c->session->settings.opened = 0;
        return active;
    }
    if (lane >= PLAYBACK_LANE) {
        /* Only this control session ends: never the iAP2 tunnel, audio,
         * screens or the session. */
        if (lane == PLAYBACK_CLOSED_LANE) {
            return 0;
        }
        uint64_t id = c->session->playback.stream[lane - PLAYBACK_LANE].stream_id;
        unsigned active = cp_playback_close(&c->session->playback, id);
        if (active && p->playback_closed) {
            p->playback_closed(p->owner, id);
        }
        cp_log_printf("playback_stream=closed stream_id=%llu reason=peer_stream_teardown\n",
                      (unsigned long long)id);
        return active;
    }
    if (lane < CP_VIDEO_SCREENS) {
        unsigned active = c->session->screen[lane].opened;
        p->close_screen(p->owner, (unsigned)lane, "peer_stream_teardown");
        return active;
    }
    unsigned audio = (unsigned)(lane - CP_VIDEO_SCREENS);
    if (p->audio->lane[audio].type != type) {
        return 0;
    }
    unsigned active = p->audio->lane[audio].state.active;
    (void)cp_audio_close(p->audio, audio, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
    return active;
}
static const struct cp_teardown_lanes teardown_lanes = {lane_of, lane_identity, lane_close};
static int teardown(struct cp_session *s, const struct cp_session_port *p,
                    const struct ap_http_request *q, const unsigned char *body, uint64_t now) {
    struct bp_view v;
    unsigned streams;
    if (q->body && (!bp_open(&v, body, q->body) || !bp_dict_valid(&v, v.root))) {
        cp_teardown_rejected_log(AP_HTTP_RESPONSE_BAD_REQUEST, "invalid_dictionary");
        return reply(p, AP_HTTP_RESPONSE_BAD_REQUEST);
    }
    if (p->body_diagnostic) {
        p->body_diagnostic(p->context, "teardown", q->body ? &v : NULL);
    }
    if (p->stage_diagnostic) {
        p->stage_diagnostic(p->context, "teardown");
    }
    if (q->body && bp_dict(&v, v.root, AP_STREAM_FIELD_LIST, &streams)) {
        struct cp_stream_selector selected[CP_SETUP_PENDING_STREAMS];
        unsigned capacity = p->lane_capacity < CP_SETUP_PENDING_STREAMS ? p->lane_capacity
                                                                        : CP_SETUP_PENDING_STREAMS;
        struct stream_call call = {s, p};
        return reply(p,
                     cp_stream_teardown(&v, streams, selected, capacity, &teardown_lanes, &call));
    }
    /* Whole TEARDOWN (user-approved, 2026-11-08): queue the reply, enter
     * CLOSING, withdraw native and application publication, then arm a
     * bounded reply drain. Media is released when the drained or timed-out
     * session closes. */
    enum cp_session_phase closing = s->lifetime.phase;
    if (!cp_phase_advance(&closing, CP_PHASE_CLOSE)) {
        return 0;
    }
    if (!reply(p, AP_HTTP_RESPONSE_OK)) {
        cp_log_puts("teardown scope=session reason=peer_request result=reply_queue_failed");
        return 0;
    }
    cp_log_puts("peer_teardown=whole_session");
    cp_log_puts("teardown scope=session reason=peer_request result=response_draining");
    s->lifetime.phase = closing;
    if (p->withdraw) {
        p->withdraw(p->context);
    }
    s->lifetime.deadline = now + CP_SESSION_TEARDOWN_DRAIN_MS;
    return 1;
}
static int audio_feedback(void *audio, unsigned i, struct carplay_audio_feedback *entry) {
    if (!cp_audio_feedback_entry(&((const struct cp_audio_engine *)audio)->lane[i], entry)) {
        return 0;
    }
    if (entry->type == RX_STREAM_MAIN_BUFFERED_AUDIO) {
        /* Diagnostic: the buffered timeline the phone sees (sampleTime is
         * origin + elapsed since play_at at sample_rate). */
        cp_log_printf("feedback_buffered anchored=%u sample_rate=%u origin=%u play_at_ms=%llu "
                      "now_ms=%llu\n",
                      entry->anchored, entry->sample_rate, entry->origin,
                      (unsigned long long)entry->play_at,
                      (unsigned long long)airplay_clock_now_ms());
    }
    return 1;
}
static int feedback(const struct cp_session_port *p, const struct ap_http_request *q) {
    unsigned count;
    size_t n;
    if (strcmp(q->method, AP_HTTP_METHOD_POST)) {
        return reply(p, AP_HTTP_RESPONSE_NOT_FOUND);
    }
    int root = cp_feedback_build(p->writer, p->clock, airplay_clock_now_ns(),
                                 p->audio ? p->audio->lane_count : 0, audio_feedback,
                                 (void *)p->audio, &count);
    if (!count) {
        return reply(p, AP_HTTP_RESPONSE_OK);
    }
    return root >= 0 && bp_finish(p->writer, (unsigned)root, &n) &&
           p->reply(p->context, AP_HTTP_RESPONSE_OK, AP_HTTP_TYPE_BINARY_PLIST, p->writer->bytes,
                    n);
}
int cp_session_command(struct cp_session *s, const struct cp_session_port *p,
                       const struct ap_http_request *q, const unsigned char *body) {
    struct cp_admission admission = cp_phase_admit(s->lifetime.phase, CP_REQUEST_COMMAND);
    if (admission.action == CP_ADMIT_FAIL) {
        cp_log_printf("session_request=failed reason=request_phase method=%s phase=%s\n", q->method,
                      cp_phase_name(s->lifetime.phase));
        return 0;
    }
    if (admission.action == CP_ADMIT_REFUSE || (p->authorised && !p->authorised(p->context))) {
        return reply(p, AP_HTTP_RESPONSE_FORBIDDEN);
    }
    if (strcmp(q->method, AP_HTTP_METHOD_POST)) {
        return reply(p, AP_HTTP_RESPONSE_OK);
    }
    if (s->playback.negotiated && q->stream_id_state == AP_HTTP_STREAM_ID_INVALID) {
        cp_log_printf("playback_command channel=%s result=rejected reason=invalid_stream_id "
                      "status=%u\n",
                      p->channel, AP_HTTP_RESPONSE_BAD_REQUEST);
        return reply(p, AP_HTTP_RESPONSE_BAD_REQUEST);
    }
    struct cp_playback_command control;
    if (cp_playback_control_parse(body, q->body, &control)) {
        if (!s->playback.negotiated) {
            return reply(p, AP_HTTP_RESPONSE_UNAVAILABLE);
        }
        if (q->stream_id_state == AP_HTTP_STREAM_ID_VALID &&
            cp_playback_find(&s->playback, q->stream_id) < 0) {
            return reply(p, AP_HTTP_RESPONSE_NOT_FOUND);
        }
        if (control.message == AP_PLAYBACK_MESSAGE_PARAMETERS) {
            /* The field meanings are unconfirmed. Never override Park, routing or display. */
            unsigned params, count = 0;
            const struct bp_view *v = &control.inner;
            int present = bp_dict(v, v->root, AP_PLAYBACK_FIELD_PARAMS, &params);
            if (present && (!bp_dict_valid(v, params) || !bp_dict_count(v, params, &count))) {
                return reply(p, AP_HTTP_RESPONSE_BAD_REQUEST);
            }
            cp_log_printf("playback_parameters present=%d fields=%u native_effect=none\n", present,
                          count);
            if (present) {
                cp_playback_log_parameters(v, params);
            }
            return reply(p, AP_HTTP_RESPONSE_OK);
        }
        if (!p->player || !p->player->message) {
            return reply(p, AP_HTTP_RESPONSE_UNAVAILABLE);
        }
        if (control.message == AP_PLAYBACK_MESSAGE_AUDIO_ONLY) {
            cp_log_puts("playback_audio_only action=release_video");
        }
        unsigned status = p->player->message(
            p->player->context, q->stream_id_state == AP_HTTP_STREAM_ID_VALID ? q->stream_id : 0,
            &control);
        return status ? reply(p, status) : 1;
    }
    if (s->playback.negotiated && q->stream_id_state == AP_HTTP_STREAM_ID_VALID &&
        q->stream_id >= CP_PLAYBACK_FIRST_STREAM_ID) {
        int slot = cp_playback_find(&s->playback, q->stream_id);
        if (slot < 0) {
            cp_log_printf("playback_command channel=%s stream_id=%llu result=rejected "
                          "reason=%s status=%u\n",
                          p->channel, (unsigned long long)q->stream_id,
                          slot == -1 ? "stream_closed" : "stream_unknown",
                          AP_HTTP_RESPONSE_NOT_FOUND);
            return reply(p, AP_HTTP_RESPONSE_NOT_FOUND);
        }
        unsigned status =
            cp_playback_command_dispatch(body, q->body, q->stream_id, p->player, p->channel);
        return status ? reply(p, status) : 1; /* backend owns the deferred reply */
    }
    return reply(p, cp_command_dispatch(body, q->body, p->command, p->hmi, p->channel, p->context));
}
int cp_session_control_written(struct cp_session *s, const struct cp_channel *c, uint64_t now) {
    return cp_record_due(&s->record, c->diagnostic.tx_bytes) && cp_record_finish(&s->record, now);
}
int cp_session_handle(struct cp_session *s, const struct cp_session_port *p,
                      const struct ap_http_request *q, const unsigned char *body, uint64_t now) {
    enum cp_session_route route = cp_session_route(q);
    if (route == CP_ROUTE_COMMAND) {
        return cp_session_command(s, p, q, body);
    }
    /* An authenticated SETUP consults the table in the transport, after its
     * diagnostics and the pending-reply check (WLAN order). */
    if (route != CP_ROUTE_SETUP || !cp_phase_authenticated(s->lifetime.phase)) {
        struct cp_admission admission =
            cp_phase_admit(s->lifetime.phase, cp_session_request_class(route, 0));
        if (admission.action == CP_ADMIT_FAIL) {
            cp_log_printf("session_request=failed reason=request_phase method=%s phase=%s\n",
                          q->method, cp_phase_name(s->lifetime.phase));
            return 0;
        }
        if (admission.action == CP_ADMIT_REFUSE) {
            return reply(p, admission.status);
        }
    }
    switch (route) {
    case CP_ROUTE_OPTIONS:
    case CP_ROUTE_DIAG_INFO:
    case CP_ROUTE_GET_PARAMETER:
    case CP_ROUTE_SET_PARAMETER: {
        static const char *const sources[] = {[CP_ROUTE_OPTIONS] = "options",
                                              [CP_ROUTE_DIAG_INFO] = "diag_info",
                                              [CP_ROUTE_SET_PARAMETER] = "set_parameter"};
        struct cp_auxiliary_reply aux;
        if (p->auxiliary_diagnostic && route != CP_ROUTE_GET_PARAMETER) {
            p->auxiliary_diagnostic(p->context, sources[route], q, body);
        }
        (void)cp_session_auxiliary(route, q, body, p->receiver_name, &aux);
        return p->reply(p->context, aux.status, aux.type, aux.size ? aux.body : NULL, aux.size);
    }
    case CP_ROUTE_SETUP:
        return p->setup(p->context, q, body);
    case CP_ROUTE_TEARDOWN:
        return teardown(s, p, q, body, now);
    case CP_ROUTE_FEEDBACK:
        return feedback(p, q);
    case CP_ROUTE_RECORD:
        return record(s, p, q, now);
    default:
        return reply(p, AP_HTTP_RESPONSE_NOT_FOUND);
    }
}

/* A deferred reply waits for its audio lanes: a closed, failed or replaced
 * lane fails it. */
static enum cp_setup_readiness audio_readiness(const struct cp_session_port *p, uint64_t type,
                                               uint64_t id, unsigned index, uint64_t generation) {
    const struct cp_stream_entry *e = stream_entry(p, type);
    if (!e || e->kind != CP_STREAM_AUDIO) {
        return CP_SETUP_PREPARED;
    }
    const struct cp_audio_lane *l = &p->audio->lane[index];
    if (!l->state.active || l->state.failed || l->id != id || l->state.generation != generation) {
        return CP_SETUP_FAILED;
    }
    return cp_audio_lane_ready(l) ? CP_SETUP_PREPARED : CP_SETUP_PENDING;
}
/* Closes every accepted stream of the batch and forgets it. */
static void setup_rollback(struct cp_session *s, const struct cp_session_port *p) {
    for (unsigned i = 0; i < s->setup.count; ++i) {
        const struct cp_stream_entry *e = stream_entry(p, s->setup.types[i]);
        if (s->setup.control_ids[i] == RX_SETTINGS_STREAM_ID) {
            if (p->settings_close) {
                p->settings_close(p->owner);
            }
            s->settings.opened = 0;
        } else if (s->setup.control_ids[i]) {
            (void)cp_playback_close(&s->playback, s->setup.control_ids[i]);
            cp_log_printf("playback_stream=closed stream_id=%llu reason=setup_rollback\n",
                          (unsigned long long)s->setup.control_ids[i]);
        } else if (!e || e->kind == CP_STREAM_OTHER) {
            p->close_other(p->owner, s->setup.types[i]);
        } else if (e->kind == CP_STREAM_SCREEN) {
            p->close_screen(p->owner, e->index, "setup_rollback");
        } else {
            unsigned lane = s->setup.audio_lanes[i];
            if (p->audio->lane[lane].state.generation == s->setup.generations[i]) {
                (void)cp_audio_close(p->audio, lane, CP_AUDIO_CLOSE_OTHER, "setup_rollback");
            }
        }
    }
    cp_setup_pending_clear(&s->setup);
}
/* One SETUP contract for both transports: entries are opened once in request
 * order; a refused entry is logged and skipped and the reply lists every
 * accepted stream, or carries the last refusal when none was accepted. An
 * identity an entry exposed stays reserved even when it fails. */
int cp_session_stream_setup(struct cp_session *s, const struct cp_session_port *p,
                            const struct bp_view *v, unsigned streams) {
    struct ap_setup_descriptor descriptors[CP_SETUP_PENDING_STREAMS];
    unsigned count, accepted = 0, items[CP_SETUP_PENDING_STREAMS];
    enum ap_setup_role accepted_roles[CP_SETUP_PENDING_STREAMS];
    unsigned capacity =
        p->setup_capacity < CP_SETUP_PENDING_STREAMS ? p->setup_capacity : CP_SETUP_PENDING_STREAMS;
    unsigned error = AP_HTTP_RESPONSE_BAD_REQUEST;
    int waiting = 0, invalid = 0;
    if (!ap_setup_parse_streams(v, streams, p->setup_policy, descriptors, capacity, &count)) {
        return reply(p, AP_HTTP_RESPONSE_BAD_REQUEST);
    }
    bp_init(p->writer);
    s->setup.count = 0;
    for (unsigned i = 0; i < count; ++i) {
        const struct ap_setup_descriptor *d = &descriptors[i];
        data_setup_log(s, d);
        struct setup_stream stream = {0};
        stream.type = d->type.value;
        /* Playback V2 is a stream-130 subtype of its own: duplicates are
         * per clientUUID (the registry), never per numeric type. */
        int playback = s->playback.negotiated && ap_setup_data_kind(d) == AP_SETUP_DATA_PLAYBACK;
        int settings = ap_setup_data_kind(d) == AP_SETUP_DATA_SETTINGS;
        unsigned duplicate = 0;
        for (unsigned j = 0; j < accepted && !playback && !settings; ++j) {
            if (!s->setup.control_ids[j] && d->type.value == s->setup.types[j] &&
                ap_setup_normalized_role(d->role) == accepted_roles[j]) {
                duplicate = 1;
            }
        }
        if (duplicate) {
            error = AP_HTTP_RESPONSE_INVALID_STATE;
            continue;
        }
        if (settings) {
            unsigned status = !s->playback.negotiated || !p->settings_open
                                  ? AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT
                              : s->settings.opened ? AP_HTTP_RESPONSE_INVALID_STATE
                                                   : p->settings_open(p->owner, d, &stream);
            if (status != AP_HTTP_RESPONSE_OK) {
                error = status;
                cp_log_printf("settings_stream=rejected status=%u\n", status);
                continue;
            }
            s->settings.opened = s->settings.known = 1;
            s->settings.id_present = stream.connection_id_present;
            s->settings.id = stream.id;
            accepted_roles[accepted] = ap_setup_normalized_role(d->role);
            s->setup.types[accepted] = RX_STREAM_DATA;
            s->setup.ids[accepted] = stream.id;
            s->setup.generations[accepted] = 0;
            s->setup.audio_lanes[accepted] = 0;
            s->setup.control_ids[accepted] = RX_SETTINGS_STREAM_ID;
            s->setup.count = accepted + 1;
            int item = cp_setup_reply_item(
                p->writer, &stream, CP_SETUP_REPLY_STREAM_ID | CP_SETUP_REPLY_CONNECTION_ID_PRESENT,
                RX_SETTINGS_STREAM_ID);
            invalid |= item < 0;
            items[accepted++] = item < 0 ? 0 : (unsigned)item;
            cp_log_printf("settings_stream=opened stream_id=%u data_port=%u\n",
                          RX_SETTINGS_STREAM_ID, stream.data_port);
            continue;
        }
        if (playback) {
            uint64_t stream_id = 0;
            unsigned status = cp_playback_open(&s->playback, d, &stream_id);
            cp_log_printf("playback_stream=%s stream_id=%llu status=%u session_type_present=%u "
                          "session_type_integer=%u control_type_present=%u control_type_integer=%u "
                          "channel_id_present=%u instance_present=%u instance_canonical=%u\n",
                          status == AP_HTTP_RESPONSE_OK ? "opened" : "rejected",
                          (unsigned long long)stream_id, status, d->session_type.present,
                          d->session_type.integer, d->control_type.present, d->control_type.integer,
                          d->channel_id.present, d->instance_uuid_present,
                          d->instance_uuid_valid &&
                              ap_setup_uuid_valid(d->instance_uuid, d->instance_uuid_size));
            if (status != AP_HTTP_RESPONSE_OK) {
                error = status;
                continue;
            }
            accepted_roles[accepted] = ap_setup_normalized_role(d->role);
            s->setup.types[accepted] = RX_STREAM_DATA;
            s->setup.ids[accepted] = s->setup.generations[accepted] = 0;
            s->setup.audio_lanes[accepted] = 0;
            s->setup.control_ids[accepted] = stream_id;
            s->setup.count = accepted + 1;
            int item = cp_setup_reply_control_item(p->writer, RX_STREAM_DATA, stream_id);
            invalid |= item < 0;
            items[accepted++] = item < 0 ? 0 : (unsigned)item;
            continue;
        }
        struct cp_setup_result result = p->stream_open(p->context, d, &stream);
        if (result.flow == CP_SETUP_ERROR) {
            error = result.status;
            if (d->type.valid) {
                cp_log_printf("setup_stream_rejected type=%llu status=%u\n",
                              (unsigned long long)d->type.value, result.status);
            }
            continue;
        }
        waiting |= result.flow == CP_SETUP_WAIT;
        s->setup.control_ids[accepted] = 0;
        accepted_roles[accepted] = ap_setup_normalized_role(d->role);
        s->setup.types[accepted] = stream.type;
        s->setup.ids[accepted] = stream.id;
        s->setup.audio_lanes[accepted] = stream.audio_lane;
        s->setup.generations[accepted] =
            stream.audio_lane_present ? p->audio->lane[stream.audio_lane].state.generation : 0;
        s->setup.count = accepted + 1;
        const struct cp_stream_entry *entry = stream_entry(p, stream.type);
        int item = cp_setup_reply_item(p->writer, &stream, entry ? entry->reply_fields : 0,
                                       p->data_stream_id);
        invalid |= item < 0;
        items[accepted++] = item < 0 ? 0 : (unsigned)item;
        if (p->stream_accepted) {
            p->stream_accepted(p->context, &stream);
        }
    }
    if (!accepted) {
        return reply(p, error);
    }
    size_t n;
    int root = invalid ? -1 : cp_setup_reply_root(p->writer, items, accepted);
    if (root < 0 || !bp_finish(p->writer, (unsigned)root, &n) ||
        (waiting && n > sizeof(s->setup.reply))) {
        setup_rollback(s, p);
        return 0;
    }
    if (!waiting) {
        s->setup.count = 0;
        return p->reply(p->context, AP_HTTP_RESPONSE_OK, AP_HTTP_TYPE_BINARY_PLIST,
                        p->writer->bytes, n);
    }
    /* The reply waits until every accepted audio stream has started. */
    memcpy(s->setup.reply, p->writer->bytes, n);
    s->setup.reply_size = n;
    s->setup.active = 1;
    return 1;
}
int cp_session_stream_setup_complete(struct cp_session *s, const struct cp_session_port *p) {
    unsigned count = s->setup.count, status;
    int rc;
    if (!s->setup.active) {
        return 1;
    }
    /* A failure anywhere wins over pending lanes before it. */
    enum cp_setup_readiness readiness = CP_SETUP_PREPARED;
    for (unsigned i = 0; i < count && readiness != CP_SETUP_FAILED; ++i) {
        enum cp_setup_readiness lane =
            audio_readiness(p, s->setup.types[i], s->setup.ids[i], s->setup.audio_lanes[i],
                            s->setup.generations[i]);
        readiness = lane == CP_SETUP_PREPARED ? readiness : lane;
    }
    if (readiness == CP_SETUP_PENDING) {
        return 1;
    }
    if (readiness == CP_SETUP_FAILED) {
        setup_rollback(s, p);
        status = AP_HTTP_RESPONSE_UNAVAILABLE;
        rc = p->reply(p->context, status, NULL, NULL, 0);
    } else {
        status = AP_HTTP_RESPONSE_OK;
        rc = p->reply(p->context, status, AP_HTTP_TYPE_BINARY_PLIST, s->setup.reply,
                      s->setup.reply_size);
        cp_setup_pending_clear(&s->setup);
    }
    if (p->setup_completed) {
        p->setup_completed(p->owner, status, count);
    }
    return rc;
}

unsigned cp_session_event_cseq(struct cp_session *s) {
    for (unsigned kind = 0; kind < CP_EVENT_KINDS; ++kind) {
        if (s->events.transaction[kind].pending) {
            return 0;
        }
    }
    if (s->events.sequence == CP_EVENT_CSEQ_MAX) {
        if (!s->events.exhausted) {
            cp_log_puts("event_cseq_exhausted=1 action=close_session");
        }
        s->events.exhausted = 1;
        return 0;
    }
    return cp_event_next(&s->events);
}
static int any_pending(const struct cp_session *s) {
    for (unsigned kind = 0; kind < CP_EVENT_KINDS; ++kind) {
        if (s->events.transaction[kind].pending) {
            return 1;
        }
    }
    return 0;
}
static int video_failed(struct cp_session *s, const struct cp_event_port *p) {
    p->screen_failed(p->context, s->video_screen);
    /* Queue failure can leave a partial RTSP record: stop the session. */
    cp_log_puts("video_service_end reason=command_failed event_channel_failed");
    return 0;
}
static int video_deadline(struct cp_session *s, const struct cp_event_port *p, uint64_t now) {
    struct cp_event_transaction *video = &s->events.transaction[CP_EVENT_VIDEO];
    if (video->pending && cp_event_expired(video, now)) {
        cp_log_printf("video_command_write_timeout=1 cseq=%u action=close_session\n",
                      video->pending);
        return video_failed(s, p);
    }
    return 1;
}
static int command_deadline(struct cp_session *s, const struct cp_event_port *p, uint64_t now) {
    struct cp_event_transaction *command = &s->events.transaction[CP_EVENT_COMMAND];
    if (command->pending && cp_event_expired(command, now)) {
        cp_hmi_fail(&s->hmi, p->hmi, WD_ERR_RESPONSE_TIMEOUT, command->pending);
        /* Already completed with failure; close must not reply twice. */
        command->deadline = 0;
        cp_log_printf("dsicarplay=command_write_timeout cseq=%u action=close_session\n",
                      command->pending);
        return 0;
    }
    return 1;
}
int cp_session_event_deadlines(struct cp_session *s, const struct cp_event_port *p, uint64_t now) {
    if (cp_event_expired(&s->events.transaction[CP_EVENT_PLAYBACK_PERMISSION], now)) {
        cp_log_puts("playback_permission=failed reason=write_timeout");
        return 0;
    }
    return video_deadline(s, p, now) && command_deadline(s, p, now);
}
void cp_session_playback_written(struct cp_session *s) {
    s->playback.permission_sent = 1;
    s->playback.permission_value = s->playback.permission_queued;
    cp_event_retire(&s->events.transaction[CP_EVENT_PLAYBACK_PERMISSION]);
}
int cp_session_playback_step(struct cp_session *s, const struct cp_event_port *p, uint64_t now) {
    if (cp_event_expired(&s->events.transaction[CP_EVENT_PLAYBACK_PERMISSION], now)) {
        return 0;
    }
    if (!s->playback.negotiated) {
        s->playback.permission_sent = 0;
        return 1;
    }
    if ((s->playback.permission_sent && s->playback.permission_value == !!s->playback.allowed) ||
        any_pending(s) || !p->permission_ready || !p->permission_ready(p->context)) {
        return 1;
    }
    struct bp_writer *w = p->writer;
    bp_init(w);
    unsigned allowed_key = bp_text(w, AP_PLAYBACK_INFO_ALLOWED),
             allowed_value = bp_bool(w, s->playback.allowed);
    unsigned keys[] = {bp_text(w, WC_TYPE), bp_text(w, AP_PLAYBACK_FIELD_PARAMS)};
    unsigned values[] = {bp_text(w, AP_PLAYBACK_SET_ALLOWED),
                         bp_object(w, &allowed_key, &allowed_value, 1)};
    int root = bp_object(w, keys, values, sizeof(keys) / sizeof(keys[0]));
    size_t n;
    if (root < 0 || !bp_finish(w, (unsigned)root, &n)) {
        return 0;
    }
    unsigned seq = cp_session_event_cseq(s);
    char header[CP_EVENT_HEADER_BYTES];
    uint64_t boundary;
    if (!seq || cp_event_queue(header, sizeof(header), seq, w->bytes, n, p->emit, p->context,
                               &boundary) != CP_EVENT_QUEUED) {
        return 0;
    }
    s->playback.permission_queued = !!s->playback.allowed;
    struct cp_event_transaction *transaction = &s->events.transaction[CP_EVENT_PLAYBACK_PERMISSION];
    cp_event_begin(transaction, seq, boundary);
    transaction->deadline = now + CP_EVENT_PERMISSION_WRITE_TIMEOUT_MS;
    cp_log_printf("playback_permission=queued allowed=%u cseq=%u\n", s->playback.permission_queued,
                  seq);
    return 1;
}
int cp_session_video_step(struct cp_session *s, const struct cp_event_port *p, uint64_t now) {
    struct cp_event_transaction *video = &s->events.transaction[CP_EVENT_VIDEO];
    if (cp_video_demand_drop_view(&s->demand, (int)s->view_areas)) {
        cp_log_puts("video_command_skipped type=updateViewArea reason=viewAreas_not_negotiated");
    }
    if (!video_deadline(s, p, now)) {
        return 0;
    }
    if (!cp_video_demand_pending(&s->demand) || any_pending(s) || !p->video_ready(p->context)) {
        return 1;
    }
    unsigned screen;
    unsigned char event;
    cp_video_demand_next(&s->demand, &screen, &event);
    s->video_screen = screen;
    const char *uuid = p->screen_uuid(p->context, screen);
    if (!uuid) {
        cp_log_puts("video_command_failed stage=screen_uuid reason=missing_or_invalid");
        return video_failed(s, p);
    }
    size_t n;
    if (!carplay_screen_command(p->writer, uuid, event, &n)) {
        cp_log_puts("video_command_failed stage=plist_build reason=capacity_or_invalid");
        return video_failed(s, p);
    }
    unsigned seq = cp_session_event_cseq(s);
    if (!seq) {
        cp_log_puts("video_command_failed stage=cseq reason=unavailable");
        return video_failed(s, p);
    }
    char header[CP_EVENT_HEADER_BYTES];
    uint64_t boundary;
    if (cp_event_queue(header, sizeof(header), seq, p->writer->bytes, n, p->emit, p->context,
                       &boundary) != CP_EVENT_QUEUED) {
        cp_log_printf("video_command_failed stage=event_queue cseq=%u body_bytes=%lu\n", seq,
                      (unsigned long)n);
        return video_failed(s, p);
    }
    cp_log_printf("video_command_request cseq=%u type=%s screen=%u stream_id=%llu mono_ms=%llu\n",
                  seq,
                  event == CV_EVENT_IDR                                     ? WM_COMMAND_IDR
                  : event == CV_EVENT_ZOOM_IN || event == CV_EVENT_ZOOM_OUT ? WM_COMMAND_ZOOM
                                                                            : WM_COMMAND_VIEW,
                  screen, (unsigned long long)s->screen[screen].id, (unsigned long long)now);
    cp_event_begin(video, seq, boundary);
    video->deadline = now + CP_EVENT_VIDEO_WRITE_TIMEOUT_MS;
    cp_video_demand_sent(&s->demand, screen, event);
    return 1;
}
struct command_queue {
    struct cp_session *session;
    const struct cp_event_port *port;
    uint64_t now;
    /* CSeq and write end of the last command queued in this pass. */
    unsigned seq;
    uint64_t boundary;
};
/* Every command completes on full socket write. */
static enum cp_hmi_queue command_queue(void *context, struct bp_writer *w, size_t n, unsigned *cseq,
                                       enum wd_error *error) {
    const struct command_queue *q = context;
    struct cp_session *s = q->session;
    char header[CP_EVENT_HEADER_BYTES];
    uint64_t boundary;
    unsigned seq = cp_session_event_cseq(s);
    if (!seq) {
        *error = WD_ERR_CSEQ;
        return CP_HMI_QUEUE_SKIP;
    }
    *cseq = seq;
    int queued = cp_event_queue(header, sizeof(header), seq, w->bytes, n, q->port->emit,
                                q->port->context, &boundary);
    if (queued != CP_EVENT_QUEUED) {
        *error = queued == CP_EVENT_HEADER_ERROR ? WD_ERR_HEADER : WD_ERR_EVENT_QUEUE;
        return CP_HMI_QUEUE_FATAL;
    }
    ((struct command_queue *)context)->seq = seq;
    ((struct command_queue *)context)->boundary = boundary;
    return CP_HMI_QUEUE_OK;
}
/* The commands of one pass form one transaction: it completes when the last
 * record is fully written. */
static void command_begin(struct cp_session *s, const struct command_queue *queue,
                          unsigned queued) {
    struct cp_event_transaction *command = &s->events.transaction[CP_EVENT_COMMAND];
    cp_event_begin(command, queue->seq, queue->boundary);
    command->deadline = queue->now + DM_EVENT_WRITE_TIMEOUT_MS;
    if (queued > 1) {
        cp_log_printf("dsicarplay=input_batch commands=%u last_cseq=%u\n", queued, queue->seq);
    }
}
int cp_session_command_step(struct cp_session *s, const struct cp_event_port *p, uint64_t now) {
    if (!command_deadline(s, p, now)) {
        return 0;
    }
    /* The transport may note why it waits; nothing else is written meanwhile. */
    if (!p->command_ready(p->context) || any_pending(s)) {
        return 1;
    }
    /* Waiting knob and button input goes out in one pass, back to back, while
     * the channel has room (2026-11-10; formerly one command per pass). Any
     * other command ends the pass; a media key also keeps its hold (its
     * release waits until the press is written). */
    struct command_queue queue = {s, p, now, 0, 0};
    unsigned queued = 0, input = 0;
    for (unsigned i = 0; i < CP_HMI_PASS_COMMANDS; ++i) {
        if (queued && (!input || !p->command_ready(p->context))) {
            break;
        }
        struct dm_request request;
        enum cp_hmi_step step =
            cp_hmi_next(&s->hmi, p->hmi, p->writer, command_queue, &queue, now, &request);
        if (step == CP_HMI_FATAL) {
            if (queued) {
                command_begin(s, &queue, queued);
            }
            return 0;
        }
        if (step == CP_HMI_IDLE) {
            break;
        }
        if (step == CP_HMI_QUEUED) {
            ++queued;
            input = (request.kind == DM_COMMAND_BUTTON || request.kind == DM_COMMAND_ROTARY) &&
                    !dm_media_button(&request);
            if (p->command_queued) {
                p->command_queued(p->context, &request, queue.seq);
            }
            cp_log_printf("dsicarplay=command_sent rpc=%s cseq=%u client=%u\n",
                          dm_command_name(request.kind), queue.seq, request.client);
        }
    }
    if (queued) {
        command_begin(s, &queue, queued);
    }
    return 1;
}
void cp_session_command_written(struct cp_session *s, const struct cp_hmi_platform *hmi,
                                uint64_t now) {
    struct cp_event_transaction *command = &s->events.transaction[CP_EVENT_COMMAND];
    if (!command->pending) {
        return;
    }
    cp_log_printf("dsicarplay=command_written rpc=%s cseq=%u commands=%u policy=socket_write\n",
                  dm_command_name(s->hmi.kind), command->pending, s->hmi.earlier_count + 1);
    if (s->hmi.media) {
        cp_log_printf("dsicarplay=media_written value=%u client=%u policy=socket_write\n",
                      s->hmi.media_value, s->hmi.media_client);
    }
    cp_hmi_written(&s->hmi, hmi, command->pending, now);
    cp_event_retire(command);
}
void cp_session_video_written(struct cp_session *s) {
    struct cp_event_transaction *video = &s->events.transaction[CP_EVENT_VIDEO];
    cp_log_printf("video_command_send=written cseq=%u policy=socket_write\n", video->pending);
    cp_event_retire(video);
}
int cp_session_event_flush(struct cp_session *s, struct cp_channel *c,
                           const struct cp_event_delivery_policy *policy, void *context,
                           uint64_t now, enum cp_io *io, int *error) {
    size_t n;
    *io = cp_channel_flush(c, now, &n, error);
    if (*io == CP_IO_DONE) {
        s->events.written += (uint64_t)n;
        return cp_event_delivered(&s->events, s->events.written, policy, context);
    }
    return *io == CP_IO_AGAIN;
}
int cp_session_event_request(struct cp_session *s, struct cp_channel *c,
                             const struct cp_session_port *p, const struct ap_http_request *q,
                             const unsigned char *body) {
    if (q->response) {
        /* Socket delivery completes every event command; a reply cannot
         * acknowledge or fail one. */
        cp_log_printf("event_response=ignored policy=socket_write cseq=%s status=%s\n",
                      q->cseq[0] ? q->cseq : "absent", q->path);
        return 1;
    }
    if (cp_session_route(q) == CP_ROUTE_COMMAND) {
        return cp_session_command(s, p, q, body);
    }
    return cp_channel_reply(c, q, AP_HTTP_RESPONSE_OK, NULL, NULL, 0);
}
struct screen_call {
    struct cp_session *session;
    unsigned screen;
    uint64_t generation, stream_id;
    const char *reason;
};
static int screen_admit(int owner, unsigned port) {
    return owner >= 0 && port;
}
static void screen_opened(void *context, int fd, uint64_t open_at, uint64_t opened_at,
                          int open_error) {
    const struct screen_call *c = context;
    cp_log_printf("video_owner_open mono_ms=%llu si_generation=%llu screen=%u stream_id=%llu "
                  "result=%s duration_ms=%llu errno=%d\n",
                  (unsigned long long)opened_at, (unsigned long long)c->generation, c->screen,
                  (unsigned long long)c->stream_id, fd >= 0 ? "accepted" : "failed",
                  (unsigned long long)(opened_at >= open_at ? opened_at - open_at : 0), open_error);
}
static void screen_close_owner(void *context, int fd) {
    const struct screen_call *c = context;
    const struct cp_video_close_info info = {c->screen, c->generation,
                                             c->session->screen[c->screen].id, c->reason};
    cp_video_owner_close(&c->session->closer, fd, &info, airplay_clock_now_ms());
}
static void screen_closed(void *context, struct cp_video_lane_state *state) {
    const struct screen_call *c = context;
    struct cp_session *s = c->session;
    (void)state;
    cp_video_demand_closed(&s->demand, c->screen);
    /* An old encrypted write still owns its records until full write or cleanup. */
    if (c->screen == CP_VIDEO_CLUSTER && s->video_screen == c->screen) {
        s->events.transaction[CP_EVENT_VIDEO].deadline = 0;
    }
}
static const struct cp_video_policy screen_policy = {.admit = screen_admit,
                                                     .opened = screen_opened,
                                                     .close_owner = screen_close_owner,
                                                     .closed = screen_closed};
int cp_session_screen_open(struct cp_session *s, unsigned screen, struct cv_request *request,
                           uint64_t generation, cv_progress_fn progress, void *context) {
    struct screen_call call = {s, screen, generation, request->connection_id, "setup_failed"};
    const struct cp_video_lane lane = {&s->screen[screen], &screen_policy, &call};
    return cp_video_open(&lane, request, screen == CP_VIDEO_MAIN, progress, context);
}
void cp_session_screen_close(struct cp_session *s, unsigned screen, uint64_t generation,
                             const char *reason) {
    struct screen_call call = {s, screen, generation, 0, reason};
    const struct cp_video_lane lane = {&s->screen[screen], &screen_policy, &call};
    cp_video_close(&lane);
}
struct owner_call {
    struct cp_session *session;
    uint64_t generation;
};
static void owner_ended(void *context, unsigned screen, enum cp_video_owner_end why,
                        unsigned char event, int error) {
    const struct owner_call *c = context;
    cp_session_screen_close(c->session, screen, c->generation, cp_video_owner_end_name(why));
    cp_log_printf("video_service_end type=%u reason=%s event=%u errno=%d\n",
                  screen ? RX_STREAM_SCREEN_CLUSTER : RX_STREAM_SCREEN_MAIN,
                  cp_video_owner_end_name(why), event, error);
}
void cp_session_screens_tick(struct cp_session *s, uint64_t generation, uint64_t now) {
    struct owner_call call = {s, generation};
    struct cp_video_lane_state *const lanes[CP_VIDEO_SCREENS] = {&s->screen[CP_VIDEO_MAIN],
                                                                 &s->screen[CP_VIDEO_CLUSTER]};
    cp_video_closer_tick(&s->closer, now, cp_video_owner_detached, NULL);
    cp_video_demand_poll(&s->demand, lanes, owner_ended, &call);
}
void cp_session_screens_end(struct cp_session *s, uint64_t generation, uint64_t now) {
    for (unsigned i = 0; i < CP_VIDEO_SCREENS; ++i) {
        cp_session_screen_close(s, i, generation, "session_end");
    }
    cp_video_closer_flush(&s->closer, now, "session_end", cp_video_owner_detached, NULL);
}
