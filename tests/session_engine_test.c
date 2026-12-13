/* Shared session engine routing with a fake transport port: literal RTSP
 * statuses and hook order, independent of USB and WLAN. */
#include "../src/carplay_manager/session/engine.h"
#include <assert.h>
#include <string.h>
#include "fixtures/airplay-session.inc"
#include "fixtures/airplay-playback.inc"
#include "fixtures/airplay-playback-anonymous.inc"
#include "fixtures/airplay-settings.inc"
struct fake {
    char trace[64];
    unsigned used, status[8], replies, closes, lanes_closed, closed;
    char closed_types[8];
    int fail_reply, authorised, setup_rc;
    const char *type;
};
static void mark(struct fake *f, char c) {
    f->trace[f->used++] = c;
    f->trace[f->used] = 0;
}
/* The last reply body, for SETUP reply checks. */
static unsigned char reply_body[4096];
static size_t reply_size;
static int fake_reply(void *context, unsigned status, const char *type, const unsigned char *body,
                      size_t size) {
    struct fake *f = context;
    reply_size = body && size <= sizeof(reply_body) ? size : 0;
    if (reply_size) {
        memcpy(reply_body, body, size);
    }
    mark(f, 'R');
    f->status[f->replies++ % 8] = status;
    f->type = type;
    return !f->fail_reply;
}
static void fake_body(void *context, const char *stage, const struct bp_view *v) {
    assert(!strcmp(stage, "teardown"));
    mark(context, v ? 'B' : 'b');
}
static void fake_stage(void *context, const char *stage) {
    mark(context, !strcmp(stage, "record") ? 'r' : 't');
}
static int fake_authorised(void *context) {
    return ((struct fake *)context)->authorised;
}
static int fake_setup(void *context, const struct ap_http_request *q, const unsigned char *body) {
    (void)q;
    (void)body;
    mark(context, 'S');
    return ((struct fake *)context)->setup_rc;
}
static void fake_withdraw(void *context) {
    mark(context, 'W');
}
/* Streams: screen 110, audio lanes 100 and 101. */
static const struct cp_stream_entry streams[] = {
    {110, CP_STREAM_SCREEN, 0, 0},
    {100, CP_STREAM_AUDIO, 0, CP_SETUP_REPLY_CONTROL_PORT},
    {101, CP_STREAM_AUDIO, 1, CP_SETUP_REPLY_CONTROL_PORT}};
static void closed_stream(struct fake *f, uint64_t type) {
    ++f->lanes_closed;
    f->closed_types[f->closed++ % 7] = (char)('0' + type % 10);
}
static void fake_close_screen(void *owner, unsigned screen, const char *reason) {
    (void)screen;
    (void)reason;
    closed_stream(owner, 110);
}
static struct wai_helper helper = {.fd = -1};
static uint64_t generation;
static struct cp_audio_lane audio_lanes[2];
static const struct cp_audio_policy audio_policy = {0};
static int audio_closed(void) {
    return !audio_lanes[0].state.active && !audio_lanes[1].state.active;
}
static const char *helper_path = "unused";
static struct cp_audio_engine audio = {&helper, &helper_path, &generation,   audio_lanes,
                                       2,       NULL,         &audio_policy, NULL};
/* An open audio lane for stream type (100 or 101). */
static void open_lane(uint64_t type, uint64_t id) {
    struct cp_audio_lane *l = &audio_lanes[type - 100];
    memset(l, 0, sizeof(*l));
    l->type = type;
    l->id = id;
    l->connection_id_present = 1;
    l->state.active = 1;
}
static int text_input(void *context, int state) {
    (void)context;
    return state == 1;
}
static const struct cp_command_policy commands = {0};
static const struct cp_hmi_platform hmi = {.text_input = text_input};
static struct bp_writer writer;
static struct cp_channel queue;
static struct cp_session_port port(struct fake *f) {
    audio.context = f;
    return (struct cp_session_port){.context = f,
                                    .owner = f,
                                    .reply = fake_reply,
                                    .body_diagnostic = fake_body,
                                    .stage_diagnostic = fake_stage,
                                    .authorised = fake_authorised,
                                    .setup = fake_setup,
                                    .queue = &queue,
                                    .streams = streams,
                                    .stream_count = 3,
                                    .lane_capacity = 4,
                                    .audio = &audio,
                                    .close_screen = fake_close_screen,
                                    .withdraw = fake_withdraw,
                                    .command = &commands,
                                    .hmi = &hmi,
                                    .channel = "control",
                                    .writer = &writer,
                                    .clock = NULL,
                                    .receiver_name = "Audi"};
}
static struct ap_http_request request(const char *method, const char *path, size_t body) {
    struct ap_http_request q;
    memset(&q, 0, sizeof(q));
    strcpy(q.method, method);
    strcpy(q.path, path);
    q.body = body;
    return q;
}
static void fresh(struct fake *f, struct cp_session *s, enum cp_session_phase phase) {
    memset(f, 0, sizeof(*f));
    f->authorised = f->setup_rc = 1;
    cp_session_init(s);
    s->lifetime.phase = phase;
}
static const uint64_t setup_types[] = {100, 101, 110};
static const struct ap_setup_policy setup_table = {setup_types, 3, NULL, 0};
struct setup_fake {
    struct fake base;
    unsigned opened, completed_status, refuse_101, refuse_all, ready_all;
};
static struct cp_setup_result stream_open(void *context, const struct ap_setup_descriptor *d,
                                          struct setup_stream *stream) {
    struct setup_fake *f = context;
    ++f->opened;
    stream->id = d->id.value;
    stream->data_port = 7000 + (unsigned)d->type.value;
    if ((d->type.value == 101 && f->refuse_101) || f->refuse_all) {
        return (struct cp_setup_result){CP_SETUP_ERROR, f->refuse_all ? 453 : 461};
    }
    if (d->type.value != 110) {
        open_lane(d->type.value, d->id.value);
        stream->audio_lane_present = 1;
        stream->audio_lane = (unsigned)(d->type.value - 100);
    }
    return (struct cp_setup_result){
        d->type.value == 110 || f->ready_all ? CP_SETUP_READY : CP_SETUP_WAIT, 200};
}
/* Both audio lanes start, fail or keep preparing. */
static void lanes_become(enum cp_setup_readiness ready) {
    for (unsigned i = 0; i < 2; ++i) {
        audio_lanes[i].state.started = ready == CP_SETUP_PREPARED;
        audio_lanes[i].state.failed = ready == CP_SETUP_FAILED;
    }
}
static void completed(void *owner, unsigned status, unsigned streams) {
    assert(streams == 3 || streams == 2);
    ((struct setup_fake *)owner)->completed_status = status;
}
static unsigned setup_vector(struct cp_session *s, struct setup_fake *f) {
    struct cp_session_port p = port(&f->base);
    struct bp_view v;
    unsigned streams;
    p.context = p.owner = f;
    p.setup_policy = &setup_table;
    p.setup_capacity = 4;
    p.stream_open = stream_open;
    p.setup_completed = completed;
    assert(bp_open(&v, setup_batch, sizeof(setup_batch)) &&
           bp_dict(&v, v.root, "streams", &streams));
    return (unsigned)cp_session_stream_setup(s, &p, &v, streams);
}
static unsigned setup_complete(struct cp_session *s, struct setup_fake *f) {
    struct cp_session_port p = port(&f->base);
    p.context = p.owner = f;
    p.setup_completed = completed;
    return (unsigned)cp_session_stream_setup_complete(s, &p);
}
static void test_stream_setup(void) {
    struct cp_session s;
    struct setup_fake f;
    /* Audio preparing: the reply waits in core.setup in request order. */
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    assert(setup_vector(&s, &f) == 1 && f.opened == 3 && !f.base.replies && s.setup.active &&
           s.setup.count == 3 && s.setup.types[0] == 100 && s.setup.types[1] == 110 &&
           s.setup.types[2] == 101);
    lanes_become(CP_SETUP_PENDING);
    assert(setup_complete(&s, &f) == 1 && !f.base.replies && s.setup.active);
    lanes_become(CP_SETUP_PREPARED);
    assert(setup_complete(&s, &f) == 1 && f.base.status[0] == 200 &&
           !strcmp(f.base.type, AP_HTTP_TYPE_BINARY_PLIST) && f.completed_status == 200 &&
           !s.setup.active);
    /* Failure: every accepted stream closes in order, then 503. */
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    assert(setup_vector(&s, &f) == 1);
    lanes_become(CP_SETUP_FAILED);
    assert(setup_complete(&s, &f) == 1 && f.base.status[0] == 503 &&
           !strcmp(f.base.closed_types, "0") && audio_closed() && f.completed_status == 503 &&
           !s.setup.active);
    /* A refused entry is skipped; the reply still lists the accepted ones. */
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    f.refuse_101 = 1;
    assert(setup_vector(&s, &f) == 1 && s.setup.count == 2 && s.setup.active);
    /* Nothing accepted: every entry is tried, the last refusal is the reply. */
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    f.refuse_all = 1;
    assert(setup_vector(&s, &f) == 1 && f.opened == 3 && f.base.status[0] == 453 &&
           !s.setup.active);
    /* Nothing preparing: the reply is sent at once and nothing is pending. */
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    f.ready_all = 1;
    assert(setup_vector(&s, &f) == 1 && f.base.status[0] == 200 && !s.setup.active &&
           !s.setup.count && setup_complete(&s, &f) == 1 && f.base.replies == 1);
}
/* Playback V2 beside a transport that owns the iAP2 tunnel (WLAN shape:
 * the tunnel answers streamID 1 with a dataPort). */
struct playback_fake {
    struct setup_fake setup;
    unsigned tunnel_opened, tunnel_closed, settings_opened, settings_closed;
};
static struct cp_setup_result tunnel_open(void *context, const struct ap_setup_descriptor *d,
                                          struct setup_stream *stream) {
    struct playback_fake *f = context;
    if (d->type.value != 130) {
        return stream_open(&f->setup, d, stream);
    }
    ++f->setup.opened;
    if (ap_setup_data_kind(d) != AP_SETUP_DATA_IAP) {
        return (struct cp_setup_result){CP_SETUP_ERROR, 400};
    }
    ++f->tunnel_opened;
    stream->data_port = 7130;
    return (struct cp_setup_result){CP_SETUP_READY, 200};
}
static void tunnel_close(void *owner, uint64_t type) {
    assert(type == 130);
    ++((struct playback_fake *)owner)->tunnel_closed;
}
static const struct cp_stream_entry tunnel_streams[] = {
    {100, CP_STREAM_AUDIO, 0, CP_SETUP_REPLY_CONTROL_PORT},
    {130, CP_STREAM_OTHER, 0, CP_SETUP_REPLY_STREAM_ID | CP_SETUP_REPLY_CONNECTION_ID_PRESENT}};
static const uint64_t tunnel_types[] = {100, 130};
static const struct ap_setup_policy tunnel_table = {tunnel_types, 2, NULL, 0};
#include "fixtures/airplay-playback-ui.inc"
static unsigned player_calls, ui_calls, audio_only_calls;
static unsigned player_message(void *context, uint64_t stream_id,
                               const struct cp_playback_command *c) {
    (void)context;
    if (c->message == AP_PLAYBACK_MESSAGE_AUDIO_ONLY) {
        assert(stream_id == 0);
        ++audio_only_calls;
        return 200;
    }
    if (c->message == AP_PLAYBACK_MESSAGE_REQUEST_UI) {
        assert(stream_id == 0 || stream_id == 4);
        ++ui_calls;
        return 200;
    }
    assert(stream_id == 4 && c->message == AP_PLAYBACK_MESSAGE_INFO);
    ++player_calls;
    return 200;
}
static unsigned fake_settings_open(void *owner, const struct ap_setup_descriptor *d,
                                   struct setup_stream *stream) {
    struct playback_fake *f = owner;
    assert(ap_setup_data_kind(d) == AP_SETUP_DATA_SETTINGS);
    ++f->settings_opened;
    stream->type = 130;
    stream->data_port = 7132;
    stream->connection_id_present = d->id.present;
    stream->id = d->id.value;
    return 200;
}
static void fake_settings_close(void *owner) {
    ++((struct playback_fake *)owner)->settings_closed;
}
static struct cp_session_port tunnel_port(struct playback_fake *f) {
    struct cp_session_port p = port(&f->setup.base);
    p.context = p.owner = f;
    p.streams = tunnel_streams;
    p.stream_count = 2;
    p.close_other = tunnel_close;
    p.setup_policy = &tunnel_table;
    p.setup_capacity = 8;
    p.stream_open = tunnel_open;
    p.data_stream_id = 1;
    p.settings_open = fake_settings_open;
    p.settings_close = fake_settings_close;
    return p;
}
static unsigned playback_setup_vector(struct cp_session *s, struct playback_fake *f,
                                      const unsigned char *bytes, size_t size) {
    struct cp_session_port p = tunnel_port(f);
    struct bp_view v;
    unsigned streams;
    assert(bp_open(&v, bytes, size) && bp_dict(&v, v.root, "streams", &streams));
    return (unsigned)cp_session_stream_setup(s, &p, &v, streams);
}
/* Reply item i: its field count, type, streamID and dataPort (0 if absent). */
static void reply_item(unsigned i, unsigned fields, uint64_t stream_id, uint64_t data_port) {
    struct bp_view v;
    unsigned array, item, object, kind;
    size_t count;
    uint64_t value = 0;
    assert(bp_open(&v, reply_body, reply_size) && bp_dict(&v, v.root, "streams", &array) &&
           bp_array_at(&v, array, i, &item));
    assert(bp_object_info(&v, item, &kind, &count) && count == fields);
    assert(bp_dict(&v, item, "type", &object) && bp_uint(&v, object, &value) && value == 130);
    assert(bp_dict(&v, item, "streamID", &object) && bp_uint(&v, object, &value) &&
           value == stream_id);
    value = 0;
    assert(bp_dict(&v, item, "dataPort", &object) == (data_port != 0) &&
           (!data_port || (bp_uint(&v, object, &value) && value == data_port)));
}
static unsigned playback_request(struct cp_session *s, struct playback_fake *f, const char *method,
                                 const char *path, enum ap_http_stream_id state, uint64_t stream_id,
                                 const unsigned char *body, size_t size,
                                 const struct cp_playback_player *player) {
    struct cp_session_port p = tunnel_port(f);
    struct ap_http_request q = request(method, path, size);
    q.stream_id_state = state;
    q.stream_id = stream_id;
    p.player = player;
    unsigned replies = f->setup.base.replies;
    assert(cp_session_handle(s, &p, &q, body, 1) && f->setup.base.replies == replies + 1);
    return f->setup.base.status[replies % 8];
}
static void test_anonymous_playback(void) {
    struct cp_session s;
    struct playback_fake f = {0};
    f.setup.base.authorised = 1;
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    s.playback.negotiated = 1;
    assert(
        playback_setup_vector(&s, &f, playback_setup_anonymous, sizeof(playback_setup_anonymous)));
    assert(f.setup.base.status[0] == 200);
    reply_item(0, 2, 3, 0);
    reply_item(1, 2, 4, 0);
    assert(cp_playback_find(&s.playback, 3) == 0 && cp_playback_find(&s.playback, 4) == 1);
    assert(cp_playback_close(&s.playback, 3));
    assert(cp_playback_find(&s.playback, 3) == -1 && cp_playback_find(&s.playback, 4) == 1);
}
static void test_playback(void) {
    struct cp_session s;
    struct playback_fake f;
    /* Not negotiated: type-130 entries go to the transport as before; only
     * the iAP2 tunnel is accepted, with its legacy reply, and the overlay
     * after it is the legacy per-type duplicate (never opened). */
    memset(&f, 0, sizeof(f));
    f.setup.base.authorised = 1;
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    assert(playback_setup_vector(&s, &f, playback_setup, sizeof(playback_setup)) == 1);
    assert(f.setup.opened == 4 && f.tunnel_opened == 1 && f.setup.base.status[0] == 200);
    reply_item(0, 3, 1, 7130);
    assert(cp_playback_find(&s.playback, 3) == -2);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_INVALID, 0, playback_info,
                            sizeof(playback_info), NULL) == 200);
    /* Negotiated: Playback V2 entries open control sessions in request order
     * (3, 4), the duplicate clientUUID is refused, the iAP2 tunnel still
     * reaches the transport and is no duplicate of them. */
    memset(&f, 0, sizeof(f));
    f.setup.base.authorised = 1;
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    s.playback.negotiated = 1;
    assert(playback_setup_vector(&s, &f, playback_setup_dedicated_socket,
                                 sizeof(playback_setup_dedicated_socket)) == 1);
    assert(f.setup.base.status[0] == 461 && !s.playback.issued && !f.setup.opened);
    assert(playback_setup_vector(&s, &f, playback_setup, sizeof(playback_setup)) == 1);
    assert(f.setup.opened == 1 && f.tunnel_opened == 1 && f.setup.base.status[1] == 200);
    reply_item(0, 2, 3, 0);
    reply_item(1, 2, 4, 0);
    reply_item(2, 3, 1, 7130);
    assert(cp_playback_find(&s.playback, 3) >= 0 && cp_playback_find(&s.playback, 4) >= 0);
    /* /command bound to an active stream: no player is 503, a player
     * answers; a closed or foreign ID 404; an invalid header 400; an ID
     * outside the Playback V2 namespace keeps the legacy dispatch. */
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 4, playback_info,
                            sizeof(playback_info), NULL) == 503);
    const struct cp_playback_player player = {NULL, player_message};
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 4, playback_info,
                            sizeof(playback_info), &player) == 200 &&
           player_calls == 1);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 4,
                            playback_no_params, sizeof(playback_no_params), &player) == 400);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 9, playback_info,
                            sizeof(playback_info), &player) == 404);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_INVALID, 0, playback_info,
                            sizeof(playback_info), &player) == 400);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 1, playback_info,
                            sizeof(playback_info), &player) == 200 &&
           player_calls == 1);
    /* Independent Python plistlib vectors for top-level controls. */
    static const unsigned char audio_only[] = {
        0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd1, 0x1,  0x2,  0x54, 0x74, 0x79,
        0x70, 0x65, 0x5f, 0x10, 0x1e, 0x63, 0x68, 0x61, 0x6e, 0x67, 0x65, 0x56, 0x69, 0x64,
        0x65, 0x6f, 0x50, 0x6c, 0x61, 0x79, 0x62, 0x61, 0x63, 0x6b, 0x54, 0x6f, 0x41, 0x75,
        0x64, 0x69, 0x6f, 0x4f, 0x6e, 0x6c, 0x79, 0x8,  0xb,  0x10, 0x0,  0x0,  0x0,  0x0,
        0x0,  0x0,  0x1,  0x1,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x3,  0x0,  0x0,
        0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x31};
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0, audio_only,
                            sizeof(audio_only), &player) == 200);
    static const unsigned char params[] = {
        0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd2, 0x1,  0x2,  0x3,  0x6,  0x56, 0x70,
        0x61, 0x72, 0x61, 0x6d, 0x73, 0x54, 0x74, 0x79, 0x70, 0x65, 0xd1, 0x4,  0x5,  0x54, 0x68,
        0x69, 0x6e, 0x74, 0x9,  0x5f, 0x10, 0x1a, 0x73, 0x65, 0x74, 0x56, 0x69, 0x64, 0x65, 0x6f,
        0x50, 0x6c, 0x61, 0x79, 0x62, 0x61, 0x63, 0x6b, 0x50, 0x61, 0x72, 0x61, 0x6d, 0x65, 0x74,
        0x65, 0x72, 0x73, 0x8,  0xd,  0x14, 0x19, 0x1c, 0x21, 0x22, 0x0,  0x0,  0x0,  0x0,  0x0,
        0x0,  0x1,  0x1,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x7,  0x0,  0x0,  0x0,  0x0,
        0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x3f};
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0, params,
                            sizeof(params), &player) == 200);
    static const unsigned char invalid_params[] = {
        0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd2, 0x1,  0x2,  0x3,  0x4,  0x56,
        0x70, 0x61, 0x72, 0x61, 0x6d, 0x73, 0x54, 0x74, 0x79, 0x70, 0x65, 0x8,  0x5f, 0x10,
        0x1a, 0x73, 0x65, 0x74, 0x56, 0x69, 0x64, 0x65, 0x6f, 0x50, 0x6c, 0x61, 0x79, 0x62,
        0x61, 0x63, 0x6b, 0x50, 0x61, 0x72, 0x61, 0x6d, 0x65, 0x74, 0x65, 0x72, 0x73, 0x8,
        0xd,  0x14, 0x19, 0x1a, 0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x1,  0x1,  0x0,  0x0,
        0x0,  0x0,  0x0,  0x0,  0x0,  0x5,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,
        0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x0,  0x37};
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0, invalid_params,
                            sizeof(invalid_params), &player) == 400);
    assert(audio_only_calls == 1 && player_calls == 1 && ui_calls == 0);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_video_ui, sizeof(playback_video_ui), &player) == 200 &&
           ui_calls == 1);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 4,
                            playback_video_ui, sizeof(playback_video_ui), &player) == 200 &&
           ui_calls == 2);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 9,
                            playback_video_ui, sizeof(playback_video_ui), &player) == 404 &&
           ui_calls == 2);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_video_ui, sizeof(playback_video_ui), NULL) == 503);
    s.playback.negotiated = 0;
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_video_ui, sizeof(playback_video_ui), &player) == 503 &&
           ui_calls == 2);
    s.playback.negotiated = 1;
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_other_ui, sizeof(playback_other_ui), &player) == 200 &&
           ui_calls == 2);
    struct cp_playback_command ui;
    assert(!cp_playback_control_parse(playback_bad_ui, sizeof(playback_bad_ui), &ui));
    /* Selective TEARDOWN by streamID closes that session only; repeating it
     * is harmless; an ID never issued is 400; type 130 without streamID
     * keeps the legacy 461. The iAP2 tunnel stays open throughout. */
    open_lane(100, 2);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_teardown_mismatched_type,
                            sizeof(playback_teardown_mismatched_type), NULL) == 400);
    assert(audio_lanes[0].state.active && cp_playback_find(&s.playback, 3) >= 0);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_teardown_first, sizeof(playback_teardown_first), NULL) == 200);
    assert(cp_playback_find(&s.playback, 3) == -1 && cp_playback_find(&s.playback, 4) >= 0);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_teardown_first, sizeof(playback_teardown_first), NULL) == 200);
    assert(playback_request(&s, &f, "POST", "/command", AP_HTTP_STREAM_ID_VALID, 3, playback_info,
                            sizeof(playback_info), &player) == 404);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_teardown_unknown, sizeof(playback_teardown_unknown),
                            NULL) == 400);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_teardown_bad_id, sizeof(playback_teardown_bad_id),
                            NULL) == 400);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            playback_teardown_tunnel, sizeof(playback_teardown_tunnel),
                            NULL) == 461);
    assert(!f.tunnel_closed && f.setup.base.lanes_closed == 0);
    /* A failed batch rolls the control session back with the audio lane. */
    memset(audio_lanes, 0, sizeof(audio_lanes));
    memset(&f, 0, sizeof(f));
    f.setup.base.authorised = 1;
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    s.playback.negotiated = 1;
    assert(playback_setup_vector(&s, &f, playback_with_audio, sizeof(playback_with_audio)) == 1);
    assert(s.setup.active && s.setup.count == 2 && s.setup.control_ids[0] == 3 &&
           !s.setup.control_ids[1] && cp_playback_find(&s.playback, 3) >= 0);
    lanes_become(CP_SETUP_FAILED);
    struct cp_session_port p = tunnel_port(&f);
    assert(cp_session_stream_setup_complete(&s, &p) == 1 && f.setup.base.status[0] == 503);
    assert(cp_playback_find(&s.playback, 3) == -1 && !f.tunnel_closed &&
           !audio_lanes[0].state.active);
    /* Session release forgets the negotiation and every control session. */
    s.playback.negotiated = 1;
    cp_session_release(&s, CP_PHASE_DISCONNECT);
    assert(!s.playback.negotiated && !s.playback.issued && cp_playback_find(&s.playback, 3) == -2);
}
static void test_settings(void) {
    struct cp_session s;
    struct playback_fake f = {0};
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    s.playback.negotiated = 1;
    f.setup.base.authorised = 1;
    assert(playback_setup_vector(&s, &f, settings_with_tunnel, sizeof(settings_with_tunnel)));
    assert(f.settings_opened == 1 && f.tunnel_opened == 1 && s.settings.opened);
    reply_item(0, 4, 2, 7132);
    reply_item(1, 3, 1, 7130);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            settings_teardown_bad_id, sizeof(settings_teardown_bad_id),
                            NULL) == 400);
    assert(s.settings.opened && !f.settings_closed);
    assert(playback_request(&s, &f, "TEARDOWN", "rtsp://receiver", AP_HTTP_STREAM_ID_ABSENT, 0,
                            settings_teardown, sizeof(settings_teardown), NULL) == 200);
    assert(!s.settings.opened && s.settings.known && !f.tunnel_closed);
    cp_session_release(&s, CP_PHASE_DISCONNECT);
    assert(!s.settings.known);
    memset(&f, 0, sizeof(f));
    memset(audio_lanes, 0, sizeof(audio_lanes));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    s.playback.negotiated = 1;
    assert(playback_setup_vector(&s, &f, settings_with_audio, sizeof(settings_with_audio)));
    assert(s.setup.active && s.setup.control_ids[0] == 2 && s.settings.opened);
    lanes_become(CP_SETUP_FAILED);
    struct cp_session_port p = tunnel_port(&f);
    assert(cp_session_stream_setup_complete(&s, &p));
    assert(!s.settings.opened && f.settings_closed == 1 && !f.tunnel_closed);
}
struct event_fake {
    unsigned char out[8192];
    size_t used;
    uint64_t written;
    unsigned ready, failed_screen, failures, ready_calls, completes;
    enum wd_error last_error;
};
static int event_emit(void *context, const unsigned char *header, size_t head,
                      const unsigned char *body, size_t size, uint64_t *boundary) {
    struct event_fake *f = context;
    if (f->used + head + size > sizeof(f->out)) {
        return 0;
    }
    memcpy(f->out + f->used, header, head);
    memcpy(f->out + f->used + head, body, size);
    f->used += head + size;
    *boundary = f->written + f->used;
    return 1;
}
static int event_ready(void *context) {
    struct event_fake *f = context;
    ++f->ready_calls;
    return (int)f->ready;
}
static const char *event_uuid(void *context, unsigned screen) {
    (void)context;
    return screen == CP_VIDEO_MAIN ? "11111111-2222-3333-4444-555555555555" : NULL;
}
static void event_failed(void *context, unsigned screen) {
    struct event_fake *f = context;
    f->failed_screen = screen;
    ++f->failures;
}
static int no_take(void *context, struct dm_request *request) {
    (void)context;
    (void)request;
    return 0;
}
static void hmi_complete(void *context, unsigned client, unsigned kind, unsigned events,
                         enum wd_error error, unsigned cseq, int detail) {
    struct event_fake *f = context;
    (void)client;
    (void)kind;
    (void)events;
    (void)cseq;
    (void)detail;
    ++f->completes;
    f->last_error = error;
}
static void permission_value(struct event_fake *f, int expected) {
    struct ap_http_request q;
    struct bp_view v;
    unsigned type, params, allowed;
    const unsigned char *text;
    size_t n;
    uint64_t value;
    assert(ap_http_parse(f->out, f->used, &q) == 1 && !q.response);
    assert(bp_open(&v, f->out + q.head, q.body));
    assert(bp_dict(&v, v.root, "type", &type) && bp_bytes(&v, type, BP_ASCII_STRING, &text, &n));
    assert(n == strlen("setVideoPlaybackAllowed") && !memcmp(text, "setVideoPlaybackAllowed", n));
    assert(bp_dict(&v, v.root, "params", &params) &&
           bp_dict(&v, params, "videoPlaybackAllowed", &allowed) && bp_uint(&v, allowed, &value));
    assert(value == (unsigned)expected);
}
static void test_playback_permission(void) {
    static struct bp_writer writer;
    struct event_fake f = {0};
    struct cp_session s;
    cp_session_init(&s);
    const struct cp_event_port p = {
        .context = &f, .writer = &writer, .emit = event_emit, .permission_ready = event_ready};
    s.playback.allowed = 1;
    f.ready = 1;
    assert(cp_session_playback_step(&s, &p, 1) && !f.used); // no feature proposal
    s.playback.negotiated = 1;
    f.ready = 0;
    assert(cp_session_playback_step(&s, &p, 2) && !f.used); // early Park retained
    f.ready = 1;
    assert(!s.record.accepted && cp_session_playback_step(&s, &p, 3) && f.used);
    permission_value(&f, 1);
    assert(!s.playback.permission_sent);
    size_t n = f.used;
    s.playback.allowed = 0; // newest state waits behind a partial true write
    assert(cp_session_playback_step(&s, &p, 4) && f.used == n);
    cp_session_playback_written(&s);
    assert(s.playback.permission_sent && s.playback.permission_value == 1);
    f.used = 0;
    assert(cp_session_playback_step(&s, &p, 5) && f.used);
    permission_value(&f, 0);
    cp_session_playback_written(&s);
    n = f.used;
    assert(cp_session_playback_step(&s, &p, 6) && f.used == n); // unchanged state suppressed
    s.playback.allowed = 1;
    f.used = 0;
    assert(cp_session_playback_step(&s, &p, 7));
    assert(!cp_session_playback_step(&s, &p, 7 + CP_EVENT_PERMISSION_WRITE_TIMEOUT_MS));
    assert(!cp_session_event_deadlines(&s, &p, 7 + CP_EVENT_PERMISSION_WRITE_TIMEOUT_MS));
    cp_session_release(&s, CP_PHASE_DISCONNECT);
    assert(!s.playback.allowed && !s.playback.permission_sent && !s.playback.negotiated);
    s.playback.negotiated = 1;
    f.used = 0;
    assert(cp_session_playback_step(&s, &p, 10000));
    permission_value(&f, 0); // reconnect never reuses prior true
    cp_session_playback_written(&s);
    s.playback.allowed = 1;
    f.used = sizeof(f.out);
    assert(!cp_session_playback_step(&s, &p, 10001)); // bounded queue failure closes
}
static void test_event_scheduler(void) {
    static struct bp_writer event_writer;
    struct event_fake f;
    struct cp_session s;
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    const struct cp_hmi_platform hmi = {.context = &f, .take = no_take, .complete = hmi_complete};
    const struct cp_event_port p = {.context = &f,
                                    .emit = event_emit,
                                    .writer = &event_writer,
                                    .hmi = &hmi,
                                    .video_ready = event_ready,
                                    .screen_uuid = event_uuid,
                                    .screen_failed = event_failed,
                                    .command_ready = event_ready};
    /* Not ready: nothing is queued. A view change without viewAreas drops. */
    assert(cp_video_demand_note(&s.demand, CP_VIDEO_MAIN, CV_EVENT_IDR) == 1);
    assert(cp_session_video_step(&s, &p, 100) && !f.used);
    /* Ready: the screen command is queued as VIDEO with CSeq 1 and a 2 s
     * deadline; the HMI step waits while it is being written. */
    f.ready = 1;
    assert(cp_session_video_step(&s, &p, 100) && f.used &&
           !memcmp(f.out, "POST /command RTSP/1.0\r\nCSeq: 1\r\n", 33));
    assert(s.events.transaction[CP_EVENT_VIDEO].pending == 1 &&
           s.events.transaction[CP_EVENT_VIDEO].deadline == 100 + CP_EVENT_VIDEO_WRITE_TIMEOUT_MS &&
           !cp_video_demand_pending(&s.demand) && s.video_screen == CP_VIDEO_MAIN);
    assert(!cp_session_event_cseq(&s));
    unsigned calls = f.ready_calls;
    assert(cp_session_command_step(&s, &p, 200) && f.ready_calls == calls + 1);
    /* The written record completes VIDEO. */
    cp_session_video_written(&s);
    assert(!s.events.transaction[CP_EVENT_VIDEO].pending && cp_session_event_cseq(&s) == 2);
    /* A VIDEO write timeout fails its screen and ends the session. */
    assert(cp_video_demand_note(&s.demand, CP_VIDEO_MAIN, CV_EVENT_IDR) == 1);
    assert(cp_session_video_step(&s, &p, 1000) && s.events.transaction[CP_EVENT_VIDEO].pending);
    assert(cp_session_event_deadlines(&s, &p, 1000 + CP_EVENT_VIDEO_WRITE_TIMEOUT_MS - 1));
    assert(!cp_session_event_deadlines(&s, &p, 1000 + CP_EVENT_VIDEO_WRITE_TIMEOUT_MS) &&
           f.failures == 1 && f.failed_screen == CP_VIDEO_MAIN);
    /* A missing UUID fails the screen command. */
    cp_session_video_written(&s);
    assert(cp_video_demand_note(&s.demand, CP_VIDEO_CLUSTER, CV_EVENT_IDR) == 1);
    assert(!cp_session_video_step(&s, &p, 2000) && f.failures == 2 &&
           f.failed_screen == CP_VIDEO_CLUSTER);
    /* A COMMAND write timeout completes the batch with a timeout error. */
    s.events.transaction[CP_EVENT_COMMAND].pending = 9;
    s.events.transaction[CP_EVENT_COMMAND].deadline = 3000;
    s.hmi.kind = DM_COMMAND_UI;
    s.hmi.client = 4;
    s.hmi.events = 1;
    assert(cp_session_command_step(&s, &p, 2999));
    assert(!cp_session_command_step(&s, &p, 3000) && f.completes == 1 &&
           f.last_error == WD_ERR_RESPONSE_TIMEOUT &&
           !s.events.transaction[CP_EVENT_COMMAND].deadline);
    /* Full write completes COMMAND. */
    s.events.transaction[CP_EVENT_COMMAND].deadline = 4000;
    cp_session_command_written(&s, &hmi, 3500);
    assert(!s.events.transaction[CP_EVENT_COMMAND].pending &&
           !s.events.transaction[CP_EVENT_COMMAND].deadline);
    /* CSeq exhaustion is reported once and marks the session. */
    s.events.sequence = CP_EVENT_CSEQ_MAX;
    assert(!cp_session_event_cseq(&s) && s.events.exhausted);
}
/* Native requests waiting in the DSI queue, taken in order. */
static struct dm_request waiting[8];
static unsigned waiting_count, waiting_next;
static int scripted_take(void *context, struct dm_request *request) {
    (void)context;
    if (waiting_next == waiting_count) {
        return 0;
    }
    *request = waiting[waiting_next++];
    return 1;
}
static void wait_button(int button, int state) {
    struct dm_request *q = &waiting[waiting_count++];
    memset(q, 0, sizeof(*q));
    q->kind = DM_COMMAND_BUTTON;
    q->argument = button;
    q->button_state = state;
    q->client = 4;
    q->input_events = 1;
}
static unsigned records(const struct event_fake *f) {
    unsigned n = 0;
    for (size_t i = 0; i + 4 <= f->used; ++i) {
        n += !memcmp(f->out + i, "POST", 4);
    }
    return n;
}
/* A burst of knob input leaves in one pass as one transaction; any other
 * command ends the pass, a media key keeps its hold. */
static void test_input_batch(void) {
    static struct bp_writer event_writer;
    struct event_fake f;
    struct cp_session s;
    memset(&f, 0, sizeof(f));
    cp_session_init(&s);
    s.lifetime.phase = CP_PHASE_SESSION;
    f.ready = 1;
    const struct cp_hmi_platform hmi = {
        .context = &f, .take = scripted_take, .complete = hmi_complete};
    const struct cp_event_port p = {.context = &f,
                                    .emit = event_emit,
                                    .writer = &event_writer,
                                    .hmi = &hmi,
                                    .video_ready = event_ready,
                                    .screen_uuid = event_uuid,
                                    .screen_failed = event_failed,
                                    .command_ready = event_ready};
    waiting_count = waiting_next = 0;
    for (unsigned i = 0; i < 3; ++i) {
        wait_button(DM_BUTTON_RIGHT, DM_BUTTON_PRESSED);
        wait_button(DM_BUTTON_RIGHT, DM_BUTTON_RELEASED);
    }
    struct dm_request *ui = &waiting[waiting_count++];
    memset(ui, 0, sizeof(*ui));
    ui->kind = DM_COMMAND_UI;
    ui->argument = DM_UI_HOME;
    ui->client = 4;
    ui->input_events = 1;
    wait_button(DM_BUTTON_RIGHT, DM_BUTTON_PRESSED);
    assert(cp_session_command_step(&s, &p, 10));
    /* Six input reports and the UI command, CSeq 1..7; the pass ends there. */
    assert(records(&f) == 7 && waiting_next == 7 && !f.completes);
    assert(s.events.transaction[CP_EVENT_COMMAND].pending == 7 &&
           s.events.transaction[CP_EVENT_COMMAND].write_end == f.used &&
           s.events.transaction[CP_EVENT_COMMAND].deadline == 10 + DM_EVENT_WRITE_TIMEOUT_MS);
    /* Nothing else is written until the whole pass is. */
    assert(cp_session_command_step(&s, &p, 11) && waiting_next == 7);
    cp_session_command_written(&s, &hmi, 12);
    assert(f.completes == 7 && f.last_error == WD_OK &&
           !s.events.transaction[CP_EVENT_COMMAND].pending);
    assert(cp_session_command_step(&s, &p, 13) && waiting_next == 8 && records(&f) == 8);
    cp_session_command_written(&s, &hmi, 14);
    /* A media key ends the pass. */
    waiting_count = waiting_next = 0;
    f.used = 0;
    wait_button(DM_BUTTON_RIGHT, DM_BUTTON_RELEASED);
    wait_button(DM_BUTTON_SKIP_FORWARD, DM_BUTTON_PRESSED);
    wait_button(DM_BUTTON_SKIP_FORWARD, DM_BUTTON_RELEASED);
    assert(cp_session_command_step(&s, &p, 20) && waiting_next == 2 && records(&f) == 2);
    /* A failed pass fails every command in it. */
    unsigned completes = f.completes;
    s.events.transaction[CP_EVENT_COMMAND].deadline = 30;
    assert(!cp_session_command_step(&s, &p, 30) && f.completes == completes + 2 &&
           f.last_error == WD_ERR_RESPONSE_TIMEOUT);
}
int main(void) {
    struct cp_session s;
    struct fake f;
    struct cp_session_port p;
    struct ap_http_request q;
    /* Before authentication: the table refuses with 403, hooks are not run. */
    fresh(&f, &s, CP_PHASE_CONNECTED);
    p = port(&f);
    q = request("RECORD", "rtsp://receiver", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[0] == 403 && !s.record.accepted);
    q = request("SETUP", "rtsp://receiver", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[1] == 403 && !strchr(f.trace, 'S'));
    /* Auxiliary requests in any phase; unknown requests 404. */
    q = request("GET_PARAMETER", "rtsp://receiver", 6);
    strcpy(q.content_type, "text/parameters");
    assert(cp_session_handle(&s, &p, &q, (const unsigned char *)"name\r\n", 1) &&
           f.status[2] == 200 && !strcmp(f.type, "text/parameters"));
    q = request("GET", "/unknown", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[3] == 404);
    /* After authentication: RECORD 455 until the session SETUP; an
     * authenticated SETUP goes to the transport hook. */
    fresh(&f, &s, CP_PHASE_AUTHENTICATED);
    q = request("RECORD", "rtsp://receiver", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[0] == 455);
    q = request("SETUP", "rtsp://receiver", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && !strcmp(f.trace, "RS"));
    f.setup_rc = 0;
    assert(!cp_session_handle(&s, &p, &q, NULL, 1));
    /* RECORD in session: reply, queued, record diagnostic; a body is 400. */
    fresh(&f, &s, CP_PHASE_SESSION);
    q = request("RECORD", "rtsp://receiver", 0);
    /* The RECORD reply ends at queued byte 5: delivered once written. */
    queue.diagnostic.tx_bytes = 2;
    assert(cp_channel_queue(&queue, "abc", 3));
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[0] == 200 && s.record.accepted &&
           s.record.write_end == 5 && !strcmp(f.trace, "Rr"));
    queue.diagnostic.tx_bytes = 4;
    assert(!cp_session_control_written(&s, &queue, 7) && !s.record.delivered);
    q = request("RECORD", "rtsp://receiver", 1);
    assert(cp_session_handle(&s, &p, &q, (const unsigned char *)"x", 1) && f.status[1] == 400 &&
           s.record.write_end == 5);
    f.fail_reply = 1;
    q = request("RECORD", "rtsp://receiver", 0);
    assert(!cp_session_handle(&s, &p, &q, NULL, 1) && s.record.write_end == 5);
    queue.diagnostic.tx_bytes = 5;
    assert(cp_session_control_written(&s, &queue, 8) && s.record.delivered &&
           s.record.delivered_at == 8);
    assert(!cp_session_control_written(&s, &queue, 9));
    /* An authenticated SETUP always reaches the transport hook, which applies
     * the table after its own checks (WLAN order). */
    fresh(&f, &s, CP_PHASE_SESSION);
    q = request("SETUP", "rtsp://receiver", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && !strcmp(f.trace, "S"));
    /* TEARDOWN: invalid body 400 before diagnostics; selective closes lanes;
     * whole replies, enters CLOSING, withdraws and arms the drain. */
    fresh(&f, &s, CP_PHASE_SESSION);
    q = request("TEARDOWN", "rtsp://receiver", 3);
    assert(cp_session_handle(&s, &p, &q, (const unsigned char *)"bad", 1) && f.status[0] == 400 &&
           !strcmp(f.trace, "R"));
    s.screen[0].id = 1;
    s.screen[0].identity_set = 1;
    open_lane(100, 2);
    open_lane(101, 3);
    q = request("TEARDOWN", "rtsp://receiver", sizeof(select_valid));
    assert(cp_session_handle(&s, &p, &q, select_valid, 1) && f.status[1] == 200 &&
           f.lanes_closed == 1 && audio_closed() && !strcmp(f.trace, "RBtR"));
    q = request("TEARDOWN", "rtsp://receiver", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 100) && f.status[2] == 200 &&
           !strcmp(f.trace, "RBtRbtRW") && s.lifetime.phase == CP_PHASE_CLOSING &&
           s.lifetime.deadline == 100 + CP_SESSION_TEARDOWN_DRAIN_MS);
    /* A whole TEARDOWN whose reply cannot be queued keeps the session open. */
    fresh(&f, &s, CP_PHASE_SESSION);
    f.fail_reply = 1;
    q = request("TEARDOWN", "rtsp://receiver", 0);
    assert(!cp_session_handle(&s, &p, &q, NULL, 100) && s.lifetime.phase == CP_PHASE_SESSION &&
           !strchr(f.trace, 'W') && !s.lifetime.deadline);
    /* /feedback: non-POST 404; no started lane is an empty 200. */
    fresh(&f, &s, CP_PHASE_SESSION);
    q = request("GET", "/feedback", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[0] == 404);
    q = request("POST", "/feedback", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[1] == 200 && !f.type);
    /* /command: phase 403, transport authorization 403, non-POST 200
     * without dispatch, POST dispatches (an invalid body is acknowledged). */
    fresh(&f, &s, CP_PHASE_CONNECTED);
    q = request("POST", "/command", 0);
    assert(cp_session_command(&s, &p, &q, NULL) && f.status[0] == 403);
    s.lifetime.phase = CP_PHASE_SESSION;
    f.authorised = 0;
    assert(cp_session_command(&s, &p, &q, NULL) && f.status[1] == 403);
    f.authorised = 1;
    q = request("GET", "/command", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[2] == 200);
    q = request("POST", "/command", 0);
    assert(cp_session_handle(&s, &p, &q, NULL, 1) && f.status[3] == 200);
    s.lifetime.phase = CP_PHASE_ENDED;
    assert(!cp_session_command(&s, &p, &q, NULL));
    test_stream_setup();
    test_playback();
    test_anonymous_playback();
    test_settings();
    test_input_batch();
    test_event_scheduler();
    test_playback_permission();
    return 0;
}
