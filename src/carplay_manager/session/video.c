#include "video.h"
#include "../airplay/clock.h"
#include "../../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
enum { CP_VIDEO_CLOSE_READ_BYTES = 32 };
void cp_video_close(const struct cp_video_lane *lane) {
    int fd = lane->state->owner;
    lane->state->owner = -1;
    lane->state->opened = lane->state->port = 0;
    if (fd >= 0) {
        lane->policy->close_owner(lane->context, fd);
    }
    lane->policy->closed(lane->context, lane->state);
}
int cp_video_open(const struct cp_video_lane *lane, struct cv_request *request, int main_lane,
                  cv_progress_fn progress, void *context) {
    uint16_t port = 0;
    uint64_t id = request->connection_id;
    uint64_t started = airplay_clock_now_ms();
    lane->state->owner = cv_client_open_progress(request, &port, main_lane, progress, context);
    int error = lane->state->owner < 0 ? errno : 0;
    uint64_t ended = airplay_clock_now_ms();
    if (lane->policy->opened) {
        lane->policy->opened(lane->context, lane->state->owner, started, ended, error);
    }
    cv_wipe(request, sizeof(*request));
    if (!lane->policy->admit(lane->state->owner, port)) {
        cp_video_close(lane);
        return 0;
    }
    lane->state->port = port;
    lane->state->id = id;
    lane->state->identity_set = lane->state->opened = 1;
    return 1;
}
void cp_video_close_begin(struct cp_video_close_job *job, int fd, uint64_t now, uint64_t deadline) {
    job->active = 1;
    job->fd = fd;
    job->started_ms = now;
    job->deadline_ms = deadline;
}
void cp_video_close_finish(struct cp_video_close_job *job) {
    int fd = job->fd;
    job->active = 0;
    job->fd = -1;
    close(fd);
}
void cp_video_close_tick(struct cp_video_close_job *job, uint64_t now, unsigned read_budget,
                         cp_video_close_done_fn done, void *context) {
    if (!job->active) {
        return;
    }
    if (now >= job->deadline_ms) {
        done(context, now, CP_VIDEO_CLOSE_DEADLINE, 0);
        return;
    }
    for (unsigned i = 0; i < read_budget; ++i) {
        unsigned char bytes[CP_VIDEO_CLOSE_READ_BYTES];
        ssize_t n = recv(job->fd, bytes, sizeof(bytes), 0);
        if (n > 0 || (n < 0 && errno == EINTR)) {
            continue;
        }
        if (!n) {
            done(context, now, CP_VIDEO_CLOSE_EOF, 0);
        } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
            done(context, now, CP_VIDEO_CLOSE_READ_ERROR, errno);
        }
        break;
    }
}
void cp_video_closer_init(struct cp_video_closer *closer) {
    memset(closer, 0, sizeof(*closer));
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS; ++i) {
        closer->slot[i].drain.fd = -1;
    }
}
struct closer_done {
    struct cp_video_close_slot *slot;
    cp_video_detached_fn report;
    void *context;
};
static void closer_finish(struct cp_video_close_slot *slot, uint64_t now, const char *result,
                          int error, cp_video_detached_fn report, void *context) {
    uint64_t started = slot->drain.started_ms;
    cp_video_close_finish(&slot->drain);
    if (report) {
        report(context, &slot->info, now, now >= started ? now - started : 0, result, error);
    }
}
static void closer_done(void *context, uint64_t now, enum cp_video_close_result result, int error) {
    static const char *const names[] = {[CP_VIDEO_CLOSE_EOF] = "eof",
                                        [CP_VIDEO_CLOSE_READ_ERROR] = "read_error",
                                        [CP_VIDEO_CLOSE_DEADLINE] = "deadline"};
    struct closer_done *d = context;
    closer_finish(d->slot, now, names[result], error, d->report, d->context);
}
void cp_video_detach(struct cp_video_closer *closer, int fd, const struct cp_video_close_info *info,
                     uint64_t now, cp_video_detached_fn report, void *context) {
    struct cp_video_close_slot detached;
    memset(&detached, 0, sizeof(detached));
    cp_video_close_begin(&detached.drain, fd, now, now + CP_VIDEO_OWNER_CLOSE_TIMEOUT_MS);
    detached.info = *info;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        closer_finish(&detached, now, "socket_setup", errno, report, context);
        return;
    }
    if (shutdown(fd, SHUT_WR)) {
        closer_finish(&detached, now, "shutdown_error", errno, report, context);
        return;
    }
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS; ++i) {
        if (!closer->slot[i].drain.active) {
            closer->slot[i] = detached;
            return;
        }
    }
    closer_finish(&detached, now, "capacity", 0, report, context);
}
void cp_video_closer_tick(struct cp_video_closer *closer, uint64_t now, cp_video_detached_fn report,
                          void *context) {
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS; ++i) {
        struct closer_done done = {&closer->slot[i], report, context};
        cp_video_close_tick(&closer->slot[i].drain, now, CP_VIDEO_CLOSE_READS_PER_TICK, closer_done,
                            &done);
    }
}
void cp_video_closer_flush(struct cp_video_closer *closer, uint64_t now, const char *reason,
                           cp_video_detached_fn report, void *context) {
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS; ++i) {
        if (closer->slot[i].drain.active) {
            closer_finish(&closer->slot[i], now, reason, 0, report, context);
        }
    }
}
int cp_video_closer_pending(const struct cp_video_closer *closer) {
    for (unsigned i = 0; i < CP_VIDEO_CLOSE_JOBS; ++i) {
        if (closer->slot[i].drain.active) {
            return 1;
        }
    }
    return 0;
}
static unsigned char idr_bit(unsigned screen) {
    return screen == CP_VIDEO_MAIN ? CP_VIDEO_IDR_MAIN : CP_VIDEO_IDR_CLUSTER;
}
int cp_video_demand_note(struct cp_video_demand *d, unsigned screen, unsigned char event) {
    if (event == CV_EVENT_ENDED || event == CV_EVENT_FAILED) {
        return -1;
    }
    if (event == CV_EVENT_IDR) {
        d->idr |= idr_bit(screen);
        return 1;
    }
    if (screen != CP_VIDEO_CLUSTER) {
        return 0;
    }
    if (event == CV_EVENT_FULL || event == CV_EVENT_SMALL || event == CV_EVENT_CLASSIC) {
        d->view = event;
        return 1;
    }
    if (event == CV_EVENT_ZOOM_IN || event == CV_EVENT_ZOOM_OUT) {
        d->zoom = event;
        return 1;
    }
    return 0;
}
int cp_video_demand_reads(const struct cp_video_demand *d, unsigned screen) {
    return !(screen == CP_VIDEO_CLUSTER && d->zoom);
}
int cp_video_demand_pending(const struct cp_video_demand *d) {
    return d->idr || d->view || d->zoom;
}
int cp_video_demand_drop_view(struct cp_video_demand *d, int view_areas) {
    if (!d->view || view_areas) {
        return 0;
    }
    d->view = 0;
    return 1;
}
void cp_video_demand_next(const struct cp_video_demand *d, unsigned *screen, unsigned char *event) {
    *screen = (d->idr & CP_VIDEO_IDR_MAIN) ? CP_VIDEO_MAIN : CP_VIDEO_CLUSTER;
    *event = *screen == CP_VIDEO_CLUSTER && d->view ? d->view
             : !d->idr                              ? (unsigned char)d->zoom
                                                    : CV_EVENT_IDR;
}
void cp_video_demand_sent(struct cp_video_demand *d, unsigned screen, unsigned char event) {
    if (event == CV_EVENT_IDR) {
        d->idr &= (unsigned char)~idr_bit(screen);
    } else if (event == CV_EVENT_ZOOM_IN || event == CV_EVENT_ZOOM_OUT) {
        d->zoom = 0;
    } else {
        d->view = 0;
    }
}
void cp_video_demand_closed(struct cp_video_demand *d, unsigned screen) {
    d->idr &= (unsigned char)~idr_bit(screen);
    if (screen == CP_VIDEO_CLUSTER) {
        d->view = 0;
        d->zoom = 0;
    }
}
void cp_video_demand_poll(struct cp_video_demand *d,
                          struct cp_video_lane_state *const lanes[CP_VIDEO_SCREENS],
                          cp_video_owner_end_fn ended, void *context) {
    for (unsigned screen = 0; screen < CP_VIDEO_SCREENS; ++screen) {
        if (lanes[screen]->owner < 0 || !cp_video_demand_reads(d, screen)) {
            continue;
        }
        unsigned char event = 0;
        ssize_t got = recv(lanes[screen]->owner, &event, 1, 0);
        int error = got < 0 ? errno : 0;
        int noted = got == 1 ? cp_video_demand_note(d, screen, event) : 0;
        if (got == 0 || (got < 0 && error != EINTR && error != EAGAIN && error != EWOULDBLOCK) ||
            noted < 0) {
            ended(context, screen,
                  got == 0                   ? CP_VIDEO_OWNER_EOF
                  : got < 0                  ? CP_VIDEO_OWNER_READ_ERROR
                  : event == CV_EVENT_FAILED ? CP_VIDEO_OWNER_FAILED
                                             : CP_VIDEO_OWNER_ENDED,
                  event, error);
        }
    }
}
const char *cp_video_owner_end_name(enum cp_video_owner_end why) {
    static const char *const names[] = {[CP_VIDEO_OWNER_EOF] = "owner_eof",
                                        [CP_VIDEO_OWNER_READ_ERROR] = "owner_read_error",
                                        [CP_VIDEO_OWNER_ENDED] = "owner_ended",
                                        [CP_VIDEO_OWNER_FAILED] = "owner_failed"};
    return names[why];
}
void cp_video_owner_detached(void *context, const struct cp_video_close_info *job, uint64_t now,
                             uint64_t duration_ms, const char *result, int error) {
    (void)context;
    cp_log_printf("video_owner_close stage=complete mono_ms=%llu si_generation=%llu "
                  "screen=%u stream_id=%llu reason=%s result=%s duration_ms=%llu errno=%d\n",
                  (unsigned long long)now, (unsigned long long)job->generation, job->screen,
                  (unsigned long long)job->stream_id, job->reason, result,
                  (unsigned long long)duration_ms, error);
}
void cp_video_owner_close(struct cp_video_closer *closer, int fd,
                          const struct cp_video_close_info *info, uint64_t now) {
    cp_log_printf("video_owner_close stage=begin mono_ms=%llu si_generation=%llu "
                  "screen=%u stream_id=%llu reason=%s deadline_ms=%llu\n",
                  (unsigned long long)now, (unsigned long long)info->generation, info->screen,
                  (unsigned long long)info->stream_id, info->reason,
                  (unsigned long long)(now + CP_VIDEO_OWNER_CLOSE_TIMEOUT_MS));
    cp_video_detach(closer, fd, info, now, cp_video_owner_detached, NULL);
}
