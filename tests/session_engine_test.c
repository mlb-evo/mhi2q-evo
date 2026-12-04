/* Shared session engine routing with a fake transport port: literal RTSP
 * statuses and hook order, independent of USB and WLAN. */
#include "../src/carplay_manager/session/engine.h"
#include <assert.h>
#include <string.h>
#include "fixtures/airplay-session.inc"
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
static int fake_reply(void *context, unsigned status, const char *type, const unsigned char *body,
                      size_t size) {
    struct fake *f = context;
    (void)body;
    (void)size;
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
    test_input_batch();
    test_event_scheduler();
    return 0;
}
