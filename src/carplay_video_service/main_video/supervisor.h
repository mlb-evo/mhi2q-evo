#ifndef WIRELESS_VIDEO_SUPERVISOR_H
#define WIRELESS_VIDEO_SUPERVISOR_H
#include "session.h"
#include "decoder_child.h"
enum wvs_state { WVS_RUNNING, WVS_WAIT_EXIT, WVS_STOPPING, WVS_DONE, WVS_FAILED };
enum wvs_error {
    WVS_OK,
    WVS_ARGUMENT,
    WVS_LAUNCH,
    WVS_SESSION,
    WVS_CHILD,
    WVS_EXIT_TIMEOUT,
    WVS_CLOCK,
    WVS_CANCELLED
};
enum { WVS_TICK_MS = 10 };
struct wvs_supervisor {
    struct wss_session session;
    struct wdc_child child;
    enum wvs_state state;
    enum wvs_error error;
    /* Startup diagnostics only. errno=0 for local validation, never stale errno. */
    const char *start_operation;
    int start_errno, socket_type;
    unsigned socket_type_bytes;
    uint64_t now, exit_since;
    uint64_t connection_id, refresh_at, logged_frames, logged_idrs;
    unsigned active, refresh_count, idle_requested;
    void (*request_idr)(void *);
    void *command_context;
};
/* Fresh/terminal object only. Consumes network_fd on every path. Logfd stays
 * caller-owned. Tick even after start returns STOPPING: no terminal state is
 * reported while this owner still has a child PID to reap.
 * The main session owns its fixed MMI geometry, static-video policy and IDR
 * schedule. Commands run on the caller's event-loop thread through request_idr. */
enum wvs_state wvs_start(struct wvs_supervisor *, int network_fd, const char *decoder_path,
                         int logfd, unsigned seconds, const unsigned char shared[32],
                         uint64_t connection_id, size_t capacity, uint64_t now_ms);
enum wvs_state wvs_start_crypto(struct wvs_supervisor *, int network_fd, const char *decoder_path,
                                int logfd, unsigned seconds, const struct cv_request *,
                                size_t capacity, uint64_t now_ms, void (*request_idr)(void *),
                                void *command_context);
enum wvs_state wvs_tick(struct wvs_supervisor *, uint64_t now_ms);
void wvs_cancel(struct wvs_supervisor *, uint64_t now_ms);
/* Cancels and reaps the decoder before returning. Repeated close is harmless. */
void wvs_close(struct wvs_supervisor *);
#endif
