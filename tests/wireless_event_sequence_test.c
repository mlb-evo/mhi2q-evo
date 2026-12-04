/* Exercise the real senders and dispatcher with local encrypted event records.
 * No head-unit or phone connection. */
#include <sys/socket.h>
#include "../src/carplay_manager/session/io.h"
static size_t fixture_send_limit;
/* Limits each channel write to exercise partial sends. */
static enum cp_io fixture_send(int fd, const void *bytes, size_t size, int flags, size_t *moved,
                         int *error) {
    if (fixture_send_limit && size > fixture_send_limit)
        size = fixture_send_limit;
    return cp_io_send(fd, bytes, size, flags, moved, error);
}
#define cp_io_send fixture_send
#include "../src/carplay_manager/session/channel.c"
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#undef cp_io_send
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include <pthread.h>
#include <sys/un.h>

static struct ap_record_cipher peer;
static int event_peer = -1;
static unsigned char plain[8192];
static const unsigned char identity[] = {0x40, 0x40, 0, 6, 0x1d, 1};

static void open_event(struct receiver *r, int sink) {
    const unsigned char key[32] = {0};
    int sockets[2];
    if (event_peer >= 0)
        close(event_peer);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    r->event.fd = sockets[0];
    event_peer = sockets[1];
    r->event.encrypted = 1;
    r->data_fd = dup(sink);
    ap_record_init(&r->event.cipher, key, key);
    ap_record_init(&peer, key, key);
    assert(r->event.fd >= 0 && r->data_fd >= 0);
}
static void command(struct receiver *r, unsigned seq, const char *type) {
    size_t at = 0, total = 0, consumed, n;
    struct ap_http_request q;
    struct bp_view v;
    const unsigned char *bytes;
    unsigned obj;
    while (at < r->event.tx_n) {
        assert(ap_record_open(&peer, r->event.tx + at, r->event.tx_n - at, plain + total,
                              sizeof(plain) - total, &consumed, &n) == 1);
        at += consumed;
        total += n;
    }
    assert(ap_http_parse(plain, total, &q) == 1 && q.total == total);
    char expected[24];
    snprintf(expected, sizeof(expected), "%u", seq);
    assert(!strcmp(q.cseq, expected));
    assert(!strcmp(q.method, "POST") && !strcmp(q.path, "/command"));
    assert(bp_open(&v, plain + q.head, q.body));
    assert(bp_dict(&v, v.root, "type", &obj));
    assert(bp_bytes(&v, obj, BP_ASCII_STRING, &bytes, &n));
    assert(n == strlen(type) && !memcmp(bytes, type, n));
}
static struct ap_http_request reply(const char *seq) {
    struct ap_http_request q;
    memset(&q, 0, sizeof(q));
    strcpy(q.method, "RTSP/1.0");
    q.response = 1;
    strcpy(q.path, "200");
    strcpy(q.cseq, seq);
    return q;
}
static void complete(struct receiver *r, unsigned seq) {
    char text[24];
    snprintf(text, sizeof(text), "%u", seq);
    struct ap_http_request q = reply(text);
    {
        unsigned net = r->core.events.transaction[CP_EVENT_TUNNEL].pending,
                 mode = r->core.events.transaction[CP_EVENT_COMMAND].pending,
                 media = r->core.events.transaction[CP_EVENT_VIDEO].pending;
        q.cseq[0] = 0;
        assert(handle_peer_response(r, &r->event, &q));
        assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending == net &&
               r->core.events.transaction[CP_EVENT_COMMAND].pending == mode &&
               r->core.events.transaction[CP_EVENT_VIDEO].pending == media);
        size_t bytes = r->event.tx_n - r->event.tx_at;
        static int partial_write_checked;
        assert(bytes);
        if (!partial_write_checked) {
            fixture_send_limit = 1;
            assert(flush_channel(r, &r->event));
            assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending == net &&
                   r->core.events.transaction[CP_EVENT_COMMAND].pending == mode &&
                   r->core.events.transaction[CP_EVENT_VIDEO].pending == media);
            fixture_send_limit = 0;
            partial_write_checked = 1;
        }
        assert(flush_channel(r, &r->event));
        assert(!r->core.events.transaction[CP_EVENT_TUNNEL].pending &&
               !r->core.events.transaction[CP_EVENT_COMMAND].pending &&
               !r->core.events.transaction[CP_EVENT_VIDEO].pending);
        unsigned char wire[CP_CHANNEL_TX_BYTES];
        size_t received = 0;
        while (received < bytes) {
            ssize_t n = recv(event_peer, wire, bytes - received, 0);
            assert(n > 0);
            received += (size_t)n;
        }
        strcpy(q.cseq, text);
    }
    assert(handle_peer_response(r, &r->event, &q));
    assert(!r->core.events.transaction[CP_EVENT_TUNNEL].pending &&
           !r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           !r->core.events.transaction[CP_EVENT_VIDEO].pending);
}
static void prepare_app(struct receiver *r) {
    r->iap_helper = "unused-test-helper";
    assert(wlan_iap2_tunnel_init(&r->app, identity, sizeof(identity), airplay_clock_now_ms()));
    r->app.marker_sent = 1;
    r->app.core.identify_accepted = r->app.core.auth_success = 1;
    r->app.scheduler.subscriptions = IAP2_CARPLAY_SUBSCRIPTION_COUNT;
}
static void send_iap(struct receiver *r, unsigned seq) {
    r->app.ack_due = 1;
    assert(application_tick(r) && r->core.events.transaction[CP_EVENT_TUNNEL].pending == seq);
    command(r, seq, "iAPSendMessage");
}
/* One synthetic receiver is reused across sessions; a managed close would
 * otherwise end the whole run. */
static void fixture_session_close(struct receiver *r) {
    session_close(r);
    r->terminate = 0;
}
static void send_media(struct receiver *r, unsigned seq) {
    r->core.demand.idr = 1;
    wireless_video_tick(r, airplay_clock_now_ms());
    assert(r->core.events.transaction[CP_EVENT_VIDEO].pending == seq);
    command(r, seq, "forceKeyFrame");
}
static void queue_ui(struct receiver *r) {
    if (!receiver_fixture_dsi(r)) {
        receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    }
    assert(receiver_fixture_dsi(r));
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    r->core.record.accepted = 1;
    cm_native_session_publish(&r->native, 1);
    struct dm_request request = {0};
    request.kind = DM_COMMAND_UI;
    request.argument = DM_UI_HOME;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &request) == WD_OK);
}
static void send_input(struct receiver *r, unsigned seq) {
    queue_ui(r);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    assert(r->core.events.transaction[CP_EVENT_COMMAND].pending == seq && !r->terminate);
    command(r, seq, "requestUI");
}
/* Exit and return with no command replies: writes release the queue while
 * actual phone ownership remains unchanged until modesChanged arrives. */
static void menu_cycle(struct receiver *r) {
    queue_ui(r);
    assert(wlan_hmi_tick(r, 10));
    command(r, r->core.events.transaction[CP_EVENT_COMMAND].pending, "requestUI");
    complete(r, r->core.events.transaction[CP_EVENT_COMMAND].pending);
    struct dm_state hu = {0};
    hu.screen = AM_ACCESSORY;
    dsicarplay_state(receiver_fixture_dsi(r), &hu);
    struct dm_request modes = {0};
    modes.kind = DM_COMMAND_MODES;
    modes.resources = 1;
    modes.resource[0] = (struct dm_resource_request){DM_SCREEN, DM_TAKE, 0, 0, 0, 0};
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &modes) == WD_OK);
    assert(wlan_hmi_tick(r, 20) && r->core.events.transaction[CP_EVENT_COMMAND].write_end);
    unsigned seq = r->core.events.transaction[CP_EVENT_COMMAND].pending;
    command(r, seq, "changeModes");
    struct ap_http_request q = reply("");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == seq);
    fixture_send_limit = 1;
    assert(flush_channel(r, &r->event) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == seq);
    fixture_send_limit = 0;
    complete(r, seq);
    assert(wlan_hmi_tick(r, 20 + DM_EVENT_WRITE_TIMEOUT_MS + 1));
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           !r->core.events.transaction[CP_EVENT_COMMAND].deadline);
    assert(receiver_fixture_dsi(r)->state.screen == AM_ACCESSORY);
    send_input(r, r->core.events.sequence + 1);
    seq = r->core.events.transaction[CP_EVENT_COMMAND].pending;
    complete(r, seq);
    assert(receiver_fixture_dsi(r)->state.screen == AM_ACCESSORY);
    q = reply("1");
    strcpy(q.path, "500");
    assert(handle_peer_response(r, &r->event, &q) &&
           !r->core.events.transaction[CP_EVENT_COMMAND].pending);
}
static void setup_info(struct receiver *r) {
    unsigned keys[2], values[2], display, list, root;
    bp_init(&r->writer);
    keys[0] = bp_text(&r->writer, "type");
    keys[1] = bp_text(&r->writer, "uuid");
    values[0] = bp_int(&r->writer, RX_STREAM_SCREEN_CLUSTER);
    values[1] = bp_text(&r->writer, "5d91c446-7028-4ab8-a12b-9d9b771c0111");
    display = bp_object(&r->writer, keys, values, 2);
    unsigned displays[2] = {display, 0};
    values[0] = bp_int(&r->writer, RX_STREAM_SCREEN_MAIN);
    values[1] = bp_text(&r->writer, "11111111-2222-3333-4444-555555555555");
    displays[1] = bp_object(&r->writer, keys, values, 2);
    list = bp_array(&r->writer, displays, 2);
    keys[0] = bp_text(&r->writer, "displays");
    root = bp_object(&r->writer, keys, &list, 1);
    assert(bp_finish(&r->writer, root, &r->info_n));
    memcpy(r->info, r->writer.bytes, r->info_n);
}
/* Service fixture uses a private local Unix socket and the real CVR2 handshake. */
static void *video_service_fixture(void *context) {
    int listener = *(int *)context;
    int fd = accept(listener, NULL, NULL);
    unsigned char request[CV_REQUEST_BYTES], response[CV_REPLY_BYTES] = {0}, byte;
    size_t n = 0;
    struct cv_request decoded;
    assert(fd >= 0);
    while (n < sizeof(request)) {
        ssize_t got = read(fd, request + n, sizeof(request) - n);
        assert(got > 0);
        n += (size_t)got;
    }
    assert(cv_decode_request(&decoded, request) && decoded.mode == CV_CHACHA);
    memcpy(response, CV_MAGIC, CV_MAGIC_BYTES);
    response[CV_STATUS_OFFSET] = CV_OK;
    response[CV_REPLY_PORT_OFFSET] = (unsigned char)(CV_WIRELESS_PORT >> 8);
    response[CV_REPLY_PORT_OFFSET + 1] = (unsigned char)CV_WIRELESS_PORT;
    assert(send(fd, response, sizeof(response), 0) == sizeof(response));
    assert(read(fd, &byte, 1) == 0);
    close(fd);
    return NULL;
}
static int setup_video_id(struct receiver *r, unsigned slot, uint64_t id) {
    struct bp_writer writer;
    struct bp_view view;
    struct setup_stream stream = {0};
    unsigned key, value;
    int root;
    size_t n;
    bp_init(&writer);
    key = bp_text(&writer, "streamConnectionID");
    value = bp_int(&writer, id);
    root = bp_object(&writer, &key, &value, 1);
    assert(root >= 0 && bp_finish(&writer, (unsigned)root, &n));
    assert(bp_open(&view, writer.bytes, n));
    stream.type = slot == RX_SCREEN_CLUSTER ? RX_STREAM_SCREEN_CLUSTER : RX_STREAM_SCREEN_MAIN;
    struct ap_setup_descriptor descriptor;
    ap_setup_describe(&view, view.root, wlan_setup_policy(), &descriptor);
    return wireless_video_setup(r, &descriptor, &stream);
}
static void assert_video_closed(const struct receiver *r, unsigned slot) {
    const struct cp_video_lane_state *lane = &r->core.screen[slot];
    assert(lane->owner == -1 && !lane->opened && !lane->port && r->screens[slot].video_enabled);
    if (lane->identity_set) {
        unsigned i;
        for (i = 0; i < r->core.ids.count; i++) {
            if (r->core.ids.id[i] == lane->id) {
                break;
            }
        }
        assert(i < r->core.ids.count); /* selective close retains identity and reservation */
    } else {
        assert(!lane->id); /* full key-epoch cleanup clears both */
    }
}
static void reopen_video(struct receiver *r, unsigned slot, uint64_t old_id, uint64_t fresh_id) {
    struct sockaddr_un address;
    pthread_t thread;
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    struct setup_stream stream = {0};
    assert(setup_video_id(r, slot, old_id) == AP_HTTP_RESPONSE_BAD_REQUEST);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    const char *path = slot == RX_SCREEN_CLUSTER ? CV_CONTROL_PATH : CV_MAIN_CONTROL_PATH;
    assert(strlen(path) < sizeof(address.sun_path));
    strcpy(address.sun_path, path);
    /* Never unlink somebody else's socket before bind. */
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)));
    assert(!listen(listener, 1));
    assert(!pthread_create(&thread, NULL, video_service_fixture, &listener));
    assert(setup_video_id(r, slot, fresh_id) == AP_HTTP_RESPONSE_OK);
    assert(r->core.screen[slot].opened && r->core.screen[slot].port == CV_WIRELESS_PORT &&
           r->core.screen[slot].id == fresh_id && r->core.screen[slot].owner >= 0);
    stream.type = slot == RX_SCREEN_CLUSTER ? RX_STREAM_SCREEN_CLUSTER : RX_STREAM_SCREEN_MAIN;
    wireless_video_lane_close(r, slot, "setup_rollback");
    assert(!pthread_join(thread, NULL));
    close(listener);
    assert(!unlink(path));
    assert_video_closed(r, slot);
    wireless_video_lane_close(r, slot, "setup_rollback");
    assert_video_closed(r, slot);
    assert(setup_video_id(r, slot, fresh_id) == AP_HTTP_RESPONSE_BAD_REQUEST);
}
static int open_video_lane(struct receiver *r, unsigned slot, uint64_t id) {
    int sockets[2];
    struct setup_stream stream = {0};
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) && nonblock(sockets[0]));
    stream.id = id;
    assert(receiver_reserve_setup_id(r, &stream) == AP_HTTP_RESPONSE_OK);
    r->core.screen[slot].owner = sockets[0];
    r->screens[slot].video_enabled = r->core.screen[slot].opened = 1;
    r->core.screen[slot].identity_set = 1;
    r->core.screen[slot].port = CV_WIRELESS_PORT;
    r->core.screen[slot].id = id;
    return sockets[1];
}
/* A silent retired owner must never consume a whole SI lease. New lanes and
 * event transactions continue while old EOF/FAILED bytes are drained. */
static void cluster_zoom_regression(struct receiver *r) {
    int owner = open_video_lane(r, RX_SCREEN_CLUSTER, 69);
    const unsigned char detents[] = {'+', '+', '-', '-'};
    assert(send(owner, detents, sizeof(detents), 0) == sizeof(detents));
    for (unsigned i = 0; i < sizeof(detents); ++i) {
        assert(wireless_video_tick(r, airplay_clock_now_ms()));
        if (!r->core.events.transaction[CP_EVENT_VIDEO].pending) {
            assert(wireless_video_tick(r, airplay_clock_now_ms()));
        }
        assert(r->core.events.transaction[CP_EVENT_VIDEO].pending &&
               r->core.video_screen == RX_SCREEN_CLUSTER);
        command(r, r->core.events.transaction[CP_EVENT_VIDEO].pending, "changeMapZoomLevel");
        struct ap_http_request q;
        struct bp_view v;
        unsigned params, field, count;
        uint64_t direction;
        const unsigned char *uuid;
        size_t length;
        assert(ap_http_parse(plain, sizeof(plain), &q) == 1);
        assert(bp_open(&v, plain + q.head, q.body));
        assert(bp_dict(&v, v.root, "params", &params));
        assert(bp_dict_count(&v, params, &count) && count == 2);
        assert(bp_dict(&v, params, "zoomDirection", &field));
        assert(bp_uint(&v, field, &direction) && direction == (i < 2 ? 0 : 1));
        assert(bp_dict(&v, params, "uuid", &field));
        assert(bp_bytes(&v, field, BP_ASCII_STRING, &uuid, &length));
        assert(length == 36 && !memcmp(uuid, r->cluster_uuid, length));
        complete(r, r->core.events.transaction[CP_EVENT_VIDEO].pending);
    }
    r->core.demand.zoom = CV_EVENT_ZOOM_IN;
    wireless_video_lane_close(r, RX_SCREEN_CLUSTER, "zoom_retire");
    assert(!r->core.demand.zoom);
    close(owner);
    wireless_video_close(r);
}
static void main_refresh_regression(struct receiver *r) {
    int owner = open_video_lane(r, RX_SCREEN_MAIN, 70);
    unsigned char idr = CV_EVENT_IDR;
    assert(send(owner, &idr, 1, 0) == 1);
    assert(wireless_video_tick(r, airplay_clock_now_ms()));
    assert(r->core.demand.idr == CP_VIDEO_IDR_MAIN);
    assert(wireless_video_tick(r, airplay_clock_now_ms()) &&
           r->core.events.transaction[CP_EVENT_VIDEO].pending);
    assert(r->core.video_screen == RX_SCREEN_MAIN);
    command(r, r->core.events.transaction[CP_EVENT_VIDEO].pending, "forceKeyFrame");
    struct ap_http_request q;
    struct bp_view v;
    unsigned params, uuid;
    const unsigned char *bytes;
    size_t n;
    assert(ap_http_parse(plain, sizeof(plain), &q) == 1);
    assert(bp_open(&v, plain + q.head, q.body));
    assert(bp_dict(&v, v.root, "params", &params) && bp_dict(&v, params, "uuid", &uuid));
    assert(bp_bytes(&v, uuid, BP_ASCII_STRING, &bytes, &n));
    assert(n == 36 && !memcmp(bytes, "11111111-2222-3333-4444-555555555555", n));
    complete(r, r->core.events.transaction[CP_EVENT_VIDEO].pending);
    assert(!r->core.demand.idr);
    wireless_video_lane_close(r, RX_SCREEN_MAIN, "test_old_main");
    assert(send(owner, &idr, 1, 0) == 1);
    int fresh = open_video_lane(r, RX_SCREEN_MAIN, 71);
    assert(wireless_video_tick(r, airplay_clock_now_ms()) && !r->core.demand.idr &&
           !r->core.events.transaction[CP_EVENT_VIDEO].pending);
    close(owner);
    close(fresh);
    wireless_video_close(r);
}
static void video_close_liveness_regressions(struct receiver *r) {
    int peer_fd = open_video_lane(r, RX_SCREEN_MAIN, 80);
    uint64_t begin = airplay_clock_now_ms();
    struct wlan_receiver_session *session = (struct wlan_receiver_session *)r->host->session;
    session->generation = 7;
    wireless_video_lane_close(r, RX_SCREEN_MAIN, "test_silent_owner");
    assert(airplay_clock_now_ms() - begin < RX_NATIVE_TICK_MS);
    assert_video_closed(r, RX_SCREEN_MAIN);
    assert(wireless_video_has_pending_close(r));
    assert(r->core.closer.slot[0].info.generation == 7 &&
           r->core.closer.slot[0].info.stream_id == 80);
    int new_peer = open_video_lane(r, RX_SCREEN_MAIN, 81);
    const struct cp_video_lane_state current = r->core.screen[RX_SCREEN_MAIN];
    session->generation = 8;
    unsigned char late[] = {CV_EVENT_FAILED, CV_EVENT_ENDED};
    assert(send(peer_fd, late, sizeof(late), 0) == sizeof(late));
    assert(wireless_video_tick(r, begin + CP_VIDEO_OWNER_CLOSE_TIMEOUT_MS - 1));
    assert(wireless_video_has_pending_close(r));
    assert(!memcmp(&current, &r->core.screen[RX_SCREEN_MAIN], sizeof(current)));
    send_iap(r, r->core.events.sequence + 1);
    complete(r, r->core.events.transaction[CP_EVENT_TUNNEL].pending);
    assert(wireless_video_tick(r, begin + CP_VIDEO_OWNER_CLOSE_TIMEOUT_MS + 1));
    assert(!wireless_video_has_pending_close(r));
    assert(!memcmp(&current, &r->core.screen[RX_SCREEN_MAIN], sizeof(current)));
    close(peer_fd);
    close(new_peer);
    wireless_video_close(r);
    /* Bounded overflow closes only the newly detached descriptor. */
    int peers[CP_VIDEO_CLOSE_JOBS + 1];
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS + 1; i++) {
        peers[i] = open_video_lane(r, RX_SCREEN_MAIN, 82 + i);
        wireless_video_lane_close(r, RX_SCREEN_MAIN, "test_capacity");
    }
    unsigned jobs = 0;
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS; i++)
        jobs += r->core.closer.slot[i].drain.active;
    assert(jobs == CP_VIDEO_CLOSE_JOBS);
    begin = airplay_clock_now_ms();
    wireless_video_close(r);
    assert(airplay_clock_now_ms() - begin < RX_NATIVE_TICK_MS);
    assert(!wireless_video_has_pending_close(r));
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS + 1; i++)
        close(peers[i]);
}
/* Local test bound on the gap between progress callbacks during a blocking
 * owner open (the former SI lease timeout). */
#define PROGRESS_GAP_LIMIT_MS 2000u
struct progress_fixture {
    struct receiver *r;
    unsigned calls, cancel;
    uint64_t started, last, largest_gap;
};
static int open_progress(void *context) {
    struct progress_fixture *f = context;
    uint64_t now = airplay_clock_now_ms();
    if (f->cancel && now - f->started >= RX_NATIVE_TICK_MS) {
        f->r->terminate = 1; /* The owner retires the session mid-open. */
        f->cancel = 0;
    }
    uint64_t gap = now - f->last;
    if (gap > f->largest_gap) {
        f->largest_gap = gap;
    }
    f->last = now;
    f->calls++;
    return receiver_video_ipc_progress(f->r);
}
static void *silent_video_service(void *context) {
    int fd = accept(*(int *)context, NULL, NULL);
    unsigned char bytes[CV_REQUEST_BYTES];
    size_t n = 0;
    assert(fd >= 0);
    while (n < sizeof(bytes)) {
        ssize_t got = read(fd, bytes + n, sizeof(bytes) - n);
        assert(got > 0);
        n += (size_t)got;
    }
    /* Never acknowledge open; finish only after the client cancels/times out. */
    assert(read(fd, bytes, 1) == 0);
    close(fd);
    return NULL;
}
static void video_open_progress_regressions(struct receiver *r) {
    for (unsigned cancel = 0; cancel < 2; cancel++) {
        struct progress_fixture f = {0};
        f.r = r;
        f.cancel = cancel;
        f.started = f.last = airplay_clock_now_ms();
        int silent_owner = open_video_lane(r, RX_SCREEN_MAIN, 90 + cancel);
        wireless_video_lane_close(r, RX_SCREEN_MAIN, "test_open_while_closing");
        struct sockaddr_un address = {0};
        address.sun_family = AF_UNIX;
        strcpy(address.sun_path, CV_CONTROL_PATH);
        int listener = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)));
        assert(!listen(listener, 1));
        pthread_t thread;
        assert(!pthread_create(&thread, NULL, silent_video_service, &listener));
        struct cv_request request = {0};
        uint16_t port = 0;
        request.mode = CV_CHACHA;
        assert(cv_client_open_progress(&request, &port, 0, open_progress, &f) < 0);
        int error = errno;
        uint64_t elapsed = airplay_clock_now_ms() - f.started;
        assert(error == (cancel ? ECANCELED : ETIMEDOUT));
        assert(f.calls >= 1 && f.largest_gap < PROGRESS_GAP_LIMIT_MS);
        if (cancel) {
            assert(elapsed < PROGRESS_GAP_LIMIT_MS);
        } else
            assert(elapsed >= CV_IPC_TIMEOUT_MS && !wireless_video_has_pending_close(r));
        r->terminate = 0;
        wireless_video_close(r);
        close(silent_owner);
        assert(!pthread_join(thread, NULL));
        close(listener);
        assert(!unlink(CV_CONTROL_PATH));
    }
}

static void video_failure_regressions(struct receiver *r, int sink) {
    uint64_t id = 100;
    /* Control/video policy consumes a service-owned lane snapshot only. */
    r->audio[RX_AUDIO_MAIN].type = RX_STREAM_MAIN_AUDIO;
    r->audio[RX_AUDIO_MAIN].state.configured = 1;
    r->audio[RX_AUDIO_MAIN].state.ready = 1;
    r->audio[RX_AUDIO_MAIN].state.started = 1;
    r->audio[RX_AUDIO_MAIN].state.stats.sample_rate = WAC_VOICE_RATE;
    r->audio[RX_AUDIO_MAIN].state.active = 1;
    r->control.fd = dup(sink);
    r->data_opened = 1;
    const int control_fd = r->control.fd, data_fd = r->data_fd, event_fd = r->event.fd;
    const unsigned char events[] = {0, CV_EVENT_FAILED, CV_EVENT_ENDED, 0};
    for (unsigned slot = 0; slot < RX_SCREEN_COUNT; slot++) {
        for (unsigned fault = 0; fault < sizeof(events); fault++) {
            unsigned other = slot == RX_SCREEN_MAIN ? RX_SCREEN_CLUSTER : RX_SCREEN_MAIN;
            int other_peer = open_video_lane(r, other, id++);
            uint64_t failed_id = id++;
            int failed_peer = open_video_lane(r, slot, failed_id);
            const struct cp_video_lane_state healthy = r->core.screen[other];
            if (slot == RX_SCREEN_CLUSTER) {
                r->core.demand.idr = 1;
                r->core.demand.view = CV_EVENT_SMALL;
                /* Deferred work cannot send while another transaction owns event. */
                r->core.events.transaction[CP_EVENT_COMMAND].pending = r->core.events.sequence + 1;
            }
            if (events[fault])
                assert(send(failed_peer, &events[fault], 1, 0) == 1);
            close(failed_peer);
            if (fault == sizeof(events) - 1) {
                close(r->core.screen[slot].owner);
                r->core.screen[slot].owner = dup(sink); /* recv -> ENOTSOCK */
            }
            wireless_video_tick(r, airplay_clock_now_ms());
            assert_video_closed(r, slot);
            assert(!memcmp(&healthy, &r->core.screen[other], sizeof(healthy)));
            assert(r->control.fd == control_fd && r->data_fd == data_fd &&
                   r->event.fd == event_fd && !r->terminate && r->data_opened);
            assert(r->audio[RX_AUDIO_MAIN].state.active && r->audio[RX_AUDIO_MAIN].state.started);
            wireless_audio_tick(r);
            assert(r->audio[RX_AUDIO_MAIN].state.active);
            if (slot == RX_SCREEN_CLUSTER) {
                assert(!r->core.demand.idr && !r->core.demand.view &&
                       r->core.events.transaction[CP_EVENT_COMMAND].pending);
                r->core.events.transaction[CP_EVENT_COMMAND].pending = 0;
            }
            unsigned count = r->core.ids.count;
            reopen_video(r, slot, failed_id, id++);
            assert(r->core.ids.count == count + 1 && cp_stream_ids_used(&r->core.ids, failed_id));
            assert(!memcmp(&healthy, &r->core.screen[other], sizeof(healthy)));
            close(other_peer);
            wireless_video_close(r);
            assert_video_closed(r, other);
            /* iAP can still send and receive acknowledgements after each failure. */
            send_iap(r, r->core.events.sequence + 1);
            complete(r, r->core.events.transaction[CP_EVENT_TUNNEL].pending);
        }
    }
    assert_video_closed(r, RX_SCREEN_MAIN);
    assert_video_closed(r, RX_SCREEN_CLUSTER);
    wireless_video_close(r);
}
static void media_timeout_regression(struct receiver *r, int sink) {
    /* An unflushed request times out even if the peer supplies a reply.
     * Full socket delivery releases it and tolerates an absent peer reply. */
    for (unsigned test = 0; test < 2; test++) {
        int cluster_peer = open_video_lane(r, RX_SCREEN_CLUSTER, 1000 + test);
        uint64_t now_ms = airplay_clock_now_ms();
        r->core.view_areas = 1;
        r->core.demand.idr = !test;
        r->core.demand.view = test ? CV_EVENT_SMALL : 0;
        assert(wireless_video_tick(r, now_ms));
        unsigned seq = r->core.events.transaction[CP_EVENT_VIDEO].pending;
        command(r, seq, test ? "updateViewArea" : "forceKeyFrame");
        uint64_t deadline = r->core.events.transaction[CP_EVENT_VIDEO].deadline;
        assert(deadline && wireless_video_tick(r, deadline - 1));
        struct ap_http_request late = reply("");
        assert(handle_peer_response(r, &r->event, &late) &&
               r->core.events.transaction[CP_EVENT_VIDEO].pending == seq);
        assert(!wireless_video_tick(r, deadline));
        assert_video_closed(r, RX_SCREEN_CLUSTER);
        close(cluster_peer);
        fixture_session_close(r);
        open_event(r, sink);
        setup_info(r);
        prepare_app(r);
    }
    int cluster_peer = open_video_lane(r, RX_SCREEN_CLUSTER, 1002);
    uint64_t now_ms = airplay_clock_now_ms();
    send_media(r, r->core.events.sequence + 1);
    complete(r, r->core.events.transaction[CP_EVENT_VIDEO].pending);
    assert(wireless_video_tick(r, now_ms + RX_MEDIA_WRITE_TIMEOUT_MS + 1));
    assert(r->core.screen[RX_SCREEN_CLUSTER].opened &&
           !r->core.events.transaction[CP_EVENT_VIDEO].pending);
    close(cluster_peer);
    wireless_video_close(r);
}
static void media_command_error_regressions(struct receiver *r) {
    int cluster_peer = open_video_lane(r, RX_SCREEN_CLUSTER, 1100);
    size_t info_n = r->info_n;
    r->info_n = 0; /* Cannot form the command without the negotiated UUID. */
    r->core.demand.idr = 1;
    assert(!wireless_video_tick(r, 10000));
    assert_video_closed(r, RX_SCREEN_CLUSTER);
    assert(!r->core.events.transaction[CP_EVENT_VIDEO].pending && !r->event.tx_n);
    r->info_n = info_n;
    close(cluster_peer);
    cluster_peer = open_video_lane(r, RX_SCREEN_CLUSTER, 1101);
    /* Header fits but body does not: partially queued records are fatal. */
    r->event.tx_n = sizeof(r->event.tx) - 256;
    r->core.demand.idr = 1;
    assert(!wireless_video_tick(r, 10000));
    assert_video_closed(r, RX_SCREEN_CLUSTER);
    assert(!r->core.events.transaction[CP_EVENT_VIDEO].pending && !r->core.demand.idr &&
           !r->core.demand.view);
    assert(r->event.tx_n > sizeof(r->event.tx) - 256);
    close(cluster_peer);
    fixture_session_close(r); /* The production caller performs exactly this cleanup. */
    assert(r->event.fd < 0 && !r->event.tx_n);
}
int main(void) {
    int sink = open("/dev/null", O_WRONLY);
    char log_path[] = "/tmp/wr-event-log.XXXXXX";
    int log_fd = mkstemp(log_path);
    assert(log_fd >= 0 && !unlink(log_path));
    assert(sink >= 0 && !cp_log_start(log_fd, "WR"));
    struct receiver *r = calloc(1, sizeof(*r));
    assert(r);
    r->control.fd = r->event_listener = r->data_listener = r->timing_fd = -1;
    r->core.screen[0].owner = r->core.screen[1].owner = -1;
    r->audio_service.fd = -1;
    bt_handoff_child_init(&r->handoff_child);
    receiver_fixture_host(r, 1);
    open_event(r, sink);
    setup_info(r);
    prepare_app(r);
    r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
    menu_cycle(r);
    cluster_zoom_regression(r);
    main_refresh_regression(r);
    video_close_liveness_regressions(r);
    video_open_progress_regressions(r);
    fixture_session_close(r);
    open_event(r, sink);
    setup_info(r);
    prepare_app(r);
    r->peer_address.s_addr = htonl(INADDR_LOOPBACK);
    video_failure_regressions(r, sink);
    media_timeout_regression(r, sink);
    wireless_audio_close(r, RX_AUDIO_MAIN, CP_AUDIO_CLOSE_OTHER, "test_complete");
    close_fd(&r->control.fd);
    r->data_opened = 0;
    r->core.events.sequence = 0;
    r->net_sent = 0;
    /* Real ACK send/completion traffic crosses the old lifetime cap. */
    for (unsigned i = 1; i <= 100005; i++) {
        send_iap(r, i);
        assert(!receiver_event_next_cseq(r) && r->core.events.sequence == i);
        complete(r, i);
        assert(!wlan_iap2_tunnel_error_code(&r->app));
    }
    assert(r->net_sent == 100005);
    /* All senders cross both old namespace boundaries, in alternating order. */
    const unsigned boundaries[] = {999999, 1999999, 3999998};
    for (unsigned i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i++) {
        r->core.events.sequence = boundaries[i];
        unsigned seq = boundaries[i] + 1;
        send_media(r, seq);
        complete(r, seq);
        send_input(r, ++seq);
        complete(r, seq);
        send_iap(r, ++seq);
        struct ap_http_request old = reply("1");
        assert(handle_peer_response(r, &r->event, &old));
        assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending == seq && r->app.tx_n);
        complete(r, seq);
        assert(handle_peer_response(r, &r->event, &old));
    }
    send_input(r, r->core.events.sequence + 1);
    unsigned pending = r->core.events.transaction[CP_EVENT_COMMAND].pending;
    struct ap_http_request q = reply("1");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == pending);
    q = reply("4294967296");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == pending);
    q = reply("0");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == pending);
    q = reply("");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == pending);
    complete(r, pending);
    send_media(r, r->core.events.sequence + 1);
    pending = r->core.events.transaction[CP_EVENT_VIDEO].pending;
    q = reply("1");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_VIDEO].pending == pending);
    q = reply("");
    assert(handle_peer_response(r, &r->event, &q) &&
           r->core.events.transaction[CP_EVENT_VIDEO].pending == pending);
    complete(r, pending);
    assert(!receiver_event_parse_cseq("1junk"));
    assert(!receiver_event_parse_cseq("-1"));
    assert(!receiver_event_parse_cseq("+1"));
    assert(!receiver_event_parse_cseq(" 1"));
    assert(!receiver_event_parse_cseq("18446744073709551616"));
    assert(receiver_event_parse_cseq("4294967295") == UINT32_MAX);
    /* Last number is usable, then no sender wraps or queues CSeq zero. */
    r->core.events.sequence = UINT32_MAX - 1;
    send_iap(r, UINT32_MAX);
    complete(r, UINT32_MAX);
    r->app.ack_due = 1;
    assert(!application_tick(r) && r->core.events.exhausted && !r->event.tx_n);
    queue_ui(r);
    assert(wlan_hmi_tick(r, airplay_clock_now_ms()));
    assert(!r->terminate && !r->core.events.transaction[CP_EVENT_COMMAND].pending &&
           !r->event.tx_n);
    r->core.demand.idr = 1;
    wireless_video_tick(r, airplay_clock_now_ms());
    assert(!r->core.events.transaction[CP_EVENT_VIDEO].pending && !r->event.tx_n);
    fixture_session_close(r);
    assert(!r->core.events.sequence && !r->core.events.exhausted && !r->net_sent &&
           !r->core.ids.count);
    assert_video_closed(r, RX_SCREEN_MAIN);
    assert_video_closed(r, RX_SCREEN_CLUSTER);
    open_event(r, sink);
    prepare_app(r);
    send_iap(r, 1);
    complete(r, 1);
    int main_peer = open_video_lane(r, RX_SCREEN_MAIN, 2000);
    int cluster_peer = open_video_lane(r, RX_SCREEN_CLUSTER, 2001);
    send_media(r, r->core.events.sequence + 1);
    r->core.demand.idr = 1;
    r->core.demand.view = CV_EVENT_SMALL;
    close(main_peer);
    close(cluster_peer);
    fixture_session_close(r);
    assert_video_closed(r, RX_SCREEN_MAIN);
    assert_video_closed(r, RX_SCREEN_CLUSTER);
    assert(!r->core.events.transaction[CP_EVENT_VIDEO].pending &&
           !r->core.events.transaction[CP_EVENT_VIDEO].deadline && !r->core.demand.idr &&
           !r->core.demand.view && !r->core.ids.count);
    fixture_session_close(r);
    open_event(r, sink);
    setup_info(r);
    media_command_error_regressions(r);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_stop();
    assert(lseek(log_fd, 0, SEEK_SET) == 0);
    FILE *log = fdopen(log_fd, "r");
    char line[1024];
    unsigned stalls = 0;
    assert(log);
    while (fgets(line, sizeof(line), log))
        if (strstr(line, "video_command_write_timeout=1")) {
            assert(strstr(line, "action=close_session"));
            stalls++;
        }
    assert(stalls == 2);
    fclose(log);
    close(sink);
    close(event_peer);
    puts("Video liveness: silent close, late old owner, new generation, capacity, immediate full "
         "cleanup, stalled open progress and session-end cancellation PASS");
    puts("Video cleanup: both lanes, EOF/FAILED/ENDED/IPC, fresh/used IDs, rollback, "
         "media write timeout, ignored replies and independent audio/iAP/control PASS");
    puts("Event CSeq: >100000 ACKs, mixed commands, stale/malformed replies, exhaustion, "
         "new session PASS");
    return 0;
}
