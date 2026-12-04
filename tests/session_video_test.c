/* Host-only engine contract; wire CVR2 fixtures live in wired_session and
 * wireless_event_sequence tests. Literal values keep this fixture independent
 * of the implementation's state transitions. */
#include "../src/carplay_manager/session/video.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static int reply_owner;
static uint16_t reply_port;
static unsigned closes, opens, completions;
static enum cp_video_close_result completed_result;
static int completed_error;
int cv_client_open_progress(const struct cv_request *request, uint16_t *port, int main_lane,
                            cv_progress_fn progress, void *context) {
    (void)progress;
    (void)context;
    assert(request->connection_id == UINT64_MAX);
    assert(request->key[0] == 0x7b && request->key[31] == 0xa1);
    assert(main_lane == 1);
    ++opens;
    *port = reply_port;
    if (reply_owner < 0) {
        errno = EBUSY;
    }
    return reply_owner;
}
void cv_wipe(void *data, unsigned long size) {
    volatile unsigned char *p = data;
    while (size--) {
        *p++ = 0;
    }
}
static int admit(int fd, unsigned port) {
    return fd >= 0 && port;
}
static void close_owner(void *context, int fd) {
    (void)context;
    ++closes;
    close(fd);
}
static void closed(void *context, struct cp_video_lane_state *state) {
    (void)context;
    state->port = 0;
}
static const struct cp_video_policy policy = {
    .admit = admit, .close_owner = close_owner, .closed = closed};
static void done(void *context, uint64_t now, enum cp_video_close_result result, int error) {
    struct cp_video_close_job *job = context;
    assert(now >= job->started_ms);
    ++completions;
    completed_result = result;
    completed_error = error;
    cp_video_close_finish(job);
}
static unsigned detaches;
static const char *last_result;
static struct cp_video_close_info last_info;
static uint64_t last_duration;
static void detached(void *context, const struct cp_video_close_info *info, uint64_t now,
                     uint64_t duration, const char *result, int error) {
    (void)context;
    (void)now;
    (void)error;
    ++detaches;
    last_info = *info;
    last_duration = duration;
    last_result = result;
}
static void configure(struct cv_request *request) {
    memset(request, 0, sizeof(*request));
    request->connection_id = UINT64_MAX;
    request->key[0] = 0x7b;
    request->key[31] = 0xa1;
}
static unsigned ended_count, ended_screen[4];
static enum cp_video_owner_end ended_why[4];
static unsigned char ended_event[4];
static void owner_ended(void *context, unsigned screen, enum cp_video_owner_end why,
                        unsigned char event, int error) {
    assert(context == &ended_count && ended_count < 4 && !error);
    ended_screen[ended_count] = screen;
    ended_why[ended_count] = why;
    ended_event[ended_count++] = event;
}
static void test_owner_poll(void) {
    int main_pair[2], cluster_pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, main_pair) &&
           !socketpair(AF_UNIX, SOCK_STREAM, 0, cluster_pair));
    assert(fcntl(main_pair[0], F_SETFL, O_NONBLOCK) >= 0 &&
           fcntl(cluster_pair[0], F_SETFL, O_NONBLOCK) >= 0);
    struct cp_video_lane_state main_lane = {.owner = main_pair[0]},
                               cluster = {.owner = cluster_pair[0]};
    struct cp_video_lane_state *const lanes[CP_VIDEO_SCREENS] = {&main_lane, &cluster};
    struct cp_video_demand d;
    memset(&d, 0, sizeof(d));
    /* No pending bytes: EAGAIN is retried, nothing ends. */
    cp_video_demand_poll(&d, lanes, owner_ended, &ended_count);
    assert(!ended_count);
    /* Demand events are recorded; a pending zoom pauses cluster reads. */
    assert(write(main_pair[1], "I", 1) == 1 && write(cluster_pair[1], "+X", 2) == 2);
    cp_video_demand_poll(&d, lanes, owner_ended, &ended_count);
    assert(!ended_count && d.idr == CP_VIDEO_IDR_MAIN && d.zoom == '+');
    cp_video_demand_poll(&d, lanes, owner_ended, &ended_count);
    assert(!ended_count);
    /* Failure event and EOF are reported once each, in screen order. */
    d.zoom = 0;
    assert(write(main_pair[1], "E", 1) == 1);
    cp_video_demand_poll(&d, lanes, owner_ended, &ended_count);
    assert(ended_count == 2 && ended_screen[0] == CP_VIDEO_MAIN &&
           ended_why[0] == CP_VIDEO_OWNER_ENDED && ended_event[0] == 'E' &&
           ended_screen[1] == CP_VIDEO_CLUSTER && ended_why[1] == CP_VIDEO_OWNER_FAILED &&
           ended_event[1] == 'X');
    close(cluster_pair[1]);
    main_lane.owner = -1;
    ended_count = 0;
    cp_video_demand_poll(&d, lanes, owner_ended, &ended_count);
    assert(ended_count == 1 && ended_screen[0] == CP_VIDEO_CLUSTER &&
           ended_why[0] == CP_VIDEO_OWNER_EOF && !ended_event[0]);
    assert(!strcmp(cp_video_owner_end_name(CP_VIDEO_OWNER_EOF), "owner_eof") &&
           !strcmp(cp_video_owner_end_name(CP_VIDEO_OWNER_READ_ERROR), "owner_read_error") &&
           !strcmp(cp_video_owner_end_name(CP_VIDEO_OWNER_ENDED), "owner_ended") &&
           !strcmp(cp_video_owner_end_name(CP_VIDEO_OWNER_FAILED), "owner_failed"));
    close(main_pair[0]);
    close(main_pair[1]);
    close(cluster_pair[0]);
}
int main(void) {
    struct cp_video_lane_state state = {.owner = -1};
    const struct cp_video_lane lane = {&state, &policy, NULL};
    struct cv_request request;
    unsigned char empty[sizeof(request)] = {0};
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    reply_owner = pair[0];
    reply_port = 42104;
    configure(&request);
    assert(cp_video_open(&lane, &request, 1, NULL, NULL));
    assert(opens == 1 && state.owner == pair[0] && state.port == 42104);
    assert(state.opened && state.identity_set && state.id == UINT64_MAX);
    assert(!memcmp(&request, empty, sizeof(request)));
    cp_video_close(&lane);
    assert(closes == 1 && state.owner == -1 && !state.opened && !state.port);
    assert(state.identity_set && state.id == UINT64_MAX);
    close(pair[1]);
    cp_video_close(&lane);
    assert(closes == 1);
    /* A backend owner with no actual port is rolled back by wired admission. */
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    reply_owner = pair[0];
    reply_port = 0;
    configure(&request);
    assert(!cp_video_open(&lane, &request, 1, NULL, NULL));
    assert(closes == 2 && state.owner == -1 && !state.opened);
    assert(!memcmp(&request, empty, sizeof(request)));
    close(pair[1]);
    reply_owner = -1;
    configure(&request);
    assert(!cp_video_open(&lane, &request, 1, NULL, NULL));
    assert(closes == 2 && !memcmp(&request, empty, sizeof(request)));
    /* An old job's EOF cannot close a replacement lane or alter its identity. */
    struct cp_video_close_job job;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(fcntl(pair[0], F_SETFL, O_NONBLOCK) >= 0);
    cp_video_close_begin(&job, pair[0], 1000, 3000);
    assert(write(pair[1], "IEFS", 4) == 4);
    state.owner = 123;
    state.id = 7;
    state.opened = 1;
    cp_video_close_tick(&job, 1001, 4, done, &job);
    assert(job.active && !completions);
    close(pair[1]);
    cp_video_close_tick(&job, 1002, 4, done, &job);
    assert(!job.active && job.fd == -1 && completions == 1 &&
           completed_result == CP_VIDEO_CLOSE_EOF);
    assert(state.owner == 123 && state.id == 7 && state.opened);
    cp_video_close_tick(&job, 3000, 4, done, &job);
    assert(completions == 1);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    cp_video_close_begin(&job, pair[0], 2000, 4000);
    cp_video_close_tick(&job, 4000, 4, done, &job);
    assert(completions == 2 && completed_result == CP_VIDEO_CLOSE_DEADLINE && !completed_error);
    close(pair[1]);
    /* Preserve a real recv failure and close exactly the detached descriptor. */
    int pipefd[2];
    assert(!pipe(pipefd));
    cp_video_close_begin(&job, pipefd[0], 4000, 6000);
    cp_video_close_tick(&job, 4001, 4, done, &job);
    assert(completions == 3 && completed_result == CP_VIDEO_CLOSE_READ_ERROR);
    assert(completed_error == ENOTSOCK && job.fd == -1);
    close(pipefd[1]);
    /* Both transports detach through the same pool: drain to EOF, keep the
     * record, then flush closes what is left without waiting. */
    struct cp_video_closer closer;
    cp_video_closer_init(&closer);
    const struct cp_video_close_info info = {1, 9, 80, "teardown"};
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    cp_video_detach(&closer, pair[0], &info, 5000, detached, NULL);
    assert(cp_video_closer_pending(&closer) && !detaches);
    char probe;
    assert(read(pair[1], &probe, 1) == 0); /* SHUT_WR reached the backend. */
    cp_video_closer_tick(&closer, 5001, detached, NULL);
    assert(cp_video_closer_pending(&closer) && !detaches);
    close(pair[1]);
    cp_video_closer_tick(&closer, 5002, detached, NULL);
    assert(!cp_video_closer_pending(&closer) && detaches == 1 && !strcmp(last_result, "eof"));
    assert(last_info.stream_id == 80 && last_info.screen == 1 && last_duration == 2);
    int held[CP_VIDEO_CLOSE_JOBS + 1][2];
    for (unsigned i = 0; i <= CP_VIDEO_CLOSE_JOBS; ++i) {
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, held[i]));
        cp_video_detach(&closer, held[i][0], &info, 6000, detached, NULL);
    }
    assert(detaches == 2 && !strcmp(last_result, "capacity"));
    cp_video_closer_flush(&closer, 6001, "session_end", detached, NULL);
    assert(!cp_video_closer_pending(&closer) && detaches == 2 + CP_VIDEO_CLOSE_JOBS &&
           !strcmp(last_result, "session_end"));
    for (unsigned i = 0; i <= CP_VIDEO_CLOSE_JOBS; ++i) {
        assert(fcntl(held[i][0], F_GETFD) < 0 && errno == EBADF);
        close(held[i][1]);
    }
    /* Demand arbitration: main IDR first, then cluster view, IDR, zoom. */
    struct cp_video_demand d = {0};
    unsigned screen;
    unsigned char event;
    assert(cp_video_demand_note(&d, CP_VIDEO_MAIN, CV_EVENT_SMALL) == 0 && !d.view);
    assert(cp_video_demand_note(&d, CP_VIDEO_MAIN, 0x7f) == 0);
    assert(cp_video_demand_note(&d, CP_VIDEO_CLUSTER, CV_EVENT_ENDED) == -1);
    assert(cp_video_demand_note(&d, CP_VIDEO_CLUSTER, CV_EVENT_ZOOM_IN) == 1);
    assert(!cp_video_demand_reads(&d, CP_VIDEO_CLUSTER) &&
           cp_video_demand_reads(&d, CP_VIDEO_MAIN));
    assert(cp_video_demand_note(&d, CP_VIDEO_CLUSTER, CV_EVENT_IDR) == 1);
    assert(cp_video_demand_note(&d, CP_VIDEO_CLUSTER, CV_EVENT_SMALL) == 1);
    assert(cp_video_demand_note(&d, CP_VIDEO_MAIN, CV_EVENT_IDR) == 1);
    static const unsigned screens[] = {CP_VIDEO_MAIN, CP_VIDEO_CLUSTER, CP_VIDEO_CLUSTER,
                                       CP_VIDEO_CLUSTER};
    static const unsigned char events[] = {CV_EVENT_IDR, CV_EVENT_SMALL, CV_EVENT_IDR,
                                           CV_EVENT_ZOOM_IN};
    for (unsigned i = 0; i < 4; ++i) {
        assert(cp_video_demand_pending(&d));
        cp_video_demand_next(&d, &screen, &event);
        assert(screen == screens[i] && event == events[i]);
        cp_video_demand_sent(&d, screen, event);
    }
    assert(!cp_video_demand_pending(&d));
    d.view = CV_EVENT_FULL;
    assert(!cp_video_demand_drop_view(&d, 1) && cp_video_demand_drop_view(&d, 0) && !d.view);
    d.idr = CP_VIDEO_IDR_MAIN | CP_VIDEO_IDR_CLUSTER;
    d.zoom = CV_EVENT_ZOOM_OUT;
    cp_video_demand_closed(&d, CP_VIDEO_CLUSTER);
    assert(d.idr == CP_VIDEO_IDR_MAIN && !d.zoom);
    test_owner_poll();
    return 0;
}
