#ifndef CARPLAY_SESSION_VIDEO_H
#define CARPLAY_SESSION_VIDEO_H
#include "../../common/carplay_video/receiver_ipc.h"
#include <stdint.h>
struct cp_video_lane_state {
    int owner;
    unsigned port, opened, identity_set;
    uint64_t id;
};
/* The engine owns lifecycle; adapters supply keys/addresses and fixed close
 * driving policy. Diagnostics run before request secrets are wiped, as before. */
struct cp_video_policy {
    int (*admit)(int owner, unsigned port);
    void (*opened)(void *, int owner, uint64_t started, uint64_t ended, int error);
    void (*close_owner)(void *, int owner);
    void (*closed)(void *, struct cp_video_lane_state *);
};
struct cp_video_lane {
    struct cp_video_lane_state *state;
    const struct cp_video_policy *policy;
    void *context;
};
int cp_video_open(const struct cp_video_lane *, struct cv_request *, int main_lane, cv_progress_fn,
                  void *);
void cp_video_close(const struct cp_video_lane *);
/* Detached close jobs own only their old descriptor; completion never touches
 * the current lane. Synchronous and cooperative callers use the same drain. */
struct cp_video_close_job {
    unsigned active;
    int fd;
    uint64_t started_ms, deadline_ms;
};
enum cp_video_close_result {
    CP_VIDEO_CLOSE_EOF,
    CP_VIDEO_CLOSE_READ_ERROR,
    CP_VIDEO_CLOSE_DEADLINE
};
typedef void (*cp_video_close_done_fn)(void *, uint64_t now, enum cp_video_close_result, int error);
void cp_video_close_begin(struct cp_video_close_job *, int fd, uint64_t now, uint64_t deadline);
void cp_video_close_finish(struct cp_video_close_job *);
void cp_video_close_tick(struct cp_video_close_job *, uint64_t now, unsigned read_budget,
                         cp_video_close_done_fn, void *);

/* One owner-close contract for both transports (user-approved alignment to
 * WLAN, 2026-11-08): a closed lane is detached at once; its descriptor is made
 * nonblocking, half-closed and drained by bounded per-tick reads until EOF,
 * error or deadline. Local policy values, not protocol limits. */
enum { CP_VIDEO_CLOSE_JOBS = 4, CP_VIDEO_CLOSE_READS_PER_TICK = 4 };
#define CP_VIDEO_OWNER_CLOSE_TIMEOUT_MS 2000u
struct cp_video_close_info {
    unsigned screen;
    uint64_t generation, stream_id;
    const char *reason;
};
struct cp_video_closer {
    struct cp_video_close_slot {
        struct cp_video_close_job drain;
        struct cp_video_close_info info;
    } slot[CP_VIDEO_CLOSE_JOBS];
};
/* result is eof, read_error, deadline, socket_setup, shutdown_error, capacity
 * or the flush reason; duration counts from detach. */
typedef void (*cp_video_detached_fn)(void *, const struct cp_video_close_info *, uint64_t now,
                                     uint64_t duration_ms, const char *result, int error);
void cp_video_closer_init(struct cp_video_closer *);
void cp_video_detach(struct cp_video_closer *, int fd, const struct cp_video_close_info *,
                     uint64_t now, cp_video_detached_fn, void *);
void cp_video_closer_tick(struct cp_video_closer *, uint64_t now, cp_video_detached_fn, void *);
/* Session end: close every pending descriptor without waiting. */
void cp_video_closer_flush(struct cp_video_closer *, uint64_t now, const char *reason,
                           cp_video_detached_fn, void *);
int cp_video_closer_pending(const struct cp_video_closer *);
/* Shared owner-close diagnostics for USB and WLAN: "video_owner_close
 * stage=begin|complete". generation is the SI generation (0 on USB). */
void cp_video_owner_detached(void *, const struct cp_video_close_info *, uint64_t now,
                             uint64_t duration_ms, const char *result, int error);
void cp_video_owner_close(struct cp_video_closer *, int fd, const struct cp_video_close_info *,
                          uint64_t now);

/* Phone-bound screen command demand, shared arbitration: a main IDR goes
 * first; the cluster sends its latest view, then IDR, then zoom. Main owner
 * view/zoom events and unknown events are ignored. Cluster owner reads pause
 * while a zoom is pending. Local state, not wire values. */
enum { CP_VIDEO_MAIN, CP_VIDEO_CLUSTER, CP_VIDEO_SCREENS };
enum { CP_VIDEO_IDR_CLUSTER = 1u, CP_VIDEO_IDR_MAIN = 2u };
struct cp_video_demand {
    unsigned char idr, view;
    unsigned zoom;
};
/* Owner event: 1 records demand, 0 ignores, -1 means the owner ended/failed. */
int cp_video_demand_note(struct cp_video_demand *, unsigned screen, unsigned char event);
int cp_video_demand_reads(const struct cp_video_demand *, unsigned screen);
int cp_video_demand_pending(const struct cp_video_demand *);
/* Returns 1 when a view was dropped because viewAreas was not negotiated. */
int cp_video_demand_drop_view(struct cp_video_demand *, int view_areas);
void cp_video_demand_next(const struct cp_video_demand *, unsigned *screen, unsigned char *event);
void cp_video_demand_sent(struct cp_video_demand *, unsigned screen, unsigned char event);
void cp_video_demand_closed(struct cp_video_demand *, unsigned screen);
/* One owner-event read per screen whose demand admits reads. An owner that
 * reached EOF, failed to read (EAGAIN/EWOULDBLOCK/EINTR are retried later) or
 * sent an ending event is reported once; the callback closes the lane. */
enum cp_video_owner_end {
    CP_VIDEO_OWNER_EOF,
    CP_VIDEO_OWNER_READ_ERROR,
    CP_VIDEO_OWNER_ENDED,
    CP_VIDEO_OWNER_FAILED
};
typedef void (*cp_video_owner_end_fn)(void *, unsigned screen, enum cp_video_owner_end,
                                      unsigned char event, int error);
void cp_video_demand_poll(struct cp_video_demand *,
                          struct cp_video_lane_state *const[CP_VIDEO_SCREENS],
                          cp_video_owner_end_fn, void *);
/* owner_eof, owner_read_error, owner_ended or owner_failed. */
const char *cp_video_owner_end_name(enum cp_video_owner_end);
#endif
