#include "supervisor.h"
#include "../../common/carplay_video_config.h"
#include "../../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <unistd.h>
#include <time.h>
enum { WVS_REFRESH_INTERVAL_MS = 1000, WVS_START_REFRESH_LIMIT = 4, WVS_DIAGNOSTIC_FRAMES = 8 };
static void stop(struct wvs_supervisor *s, enum wvs_error error, uint64_t now) {
    if (s->error == WVS_OK)
        s->error = error;
    wss_cancel(&s->session);
    wdc_stop(&s->child, now);
    s->state = s->child.pid > 0 ? WVS_STOPPING : WVS_FAILED;
}
static enum wvs_state start_argument_failure(struct wvs_supervisor *s, int network,
                                             const char *operation, int error) {
    s->start_operation = operation;
    s->start_errno = error;
    if (network >= 0)
        close(network);
    s->error = WVS_ARGUMENT;
    s->state = WVS_FAILED;
    return s->state;
}
static enum wvs_state start_crypto(struct wvs_supervisor *s, int network, const char *path,
                                   int logfd, unsigned seconds, const struct cv_request *request,
                                   size_t capacity, uint64_t now, void (*request_idr)(void *),
                                   void *command_context) {
    int stream = -1, flags, type = 0;
    struct sockaddr_storage peer;
    socklen_t peer_n = sizeof(peer), type_n = sizeof(type);
    if (!s) {
        if (network >= 0)
            close(network);
        return WVS_FAILED;
    }
    memset(s, 0, sizeof(*s));
    s->active = 1;
    s->now = now;
    s->request_idr = request_idr;
    s->command_context = command_context;
    s->session.network = -1;
    s->session.live.fd = -1;
    s->session.state = WSS_FAILED;
    /* Keep the phone connection out of the child process, before spawn. */
    if (network < 0)
        return start_argument_failure(s, network, "network_fd", 0);
    flags = fcntl(network, F_GETFD, 0);
    if (flags < 0)
        return start_argument_failure(s, network, "fcntl_getfd", errno);
    if (network == logfd)
        return start_argument_failure(s, network, "network_log_alias", 0);
    if (!request) {
        return start_argument_failure(s, network, "shared_key_missing", 0);
    }
    s->connection_id = request->connection_id;
    if (getsockopt(network, SOL_SOCKET, SO_TYPE, &type, &type_n))
        return start_argument_failure(s, network, "getsockopt_so_type", errno);
    s->socket_type = type;
    s->socket_type_bytes = type_n;
    if (type != SOCK_STREAM)
        return start_argument_failure(s, network, "socket_type", 0);
    if (getpeername(network, (struct sockaddr *)&peer, &peer_n))
        return start_argument_failure(s, network, "getpeername", errno);
    if (!capacity || capacity > WSL_LIMIT)
        return start_argument_failure(s, network, "queue_capacity", 0);
    /* Accepted sockets are already protected by the receiver. Avoid a redundant
     * F_SETFD on QNX, while still protecting callers that supply an unmarked fd. */
    if (!(flags & FD_CLOEXEC) && fcntl(network, F_SETFD, FD_CLOEXEC) < 0) {
        return start_argument_failure(s, network, "fcntl_setfd_cloexec", errno);
    }
    if (!wdc_launch(&s->child, path, logfd, seconds, now, &stream)) {
        s->start_operation = "decoder_launch";
        s->start_errno = s->child.error;
        close(network);
        s->error = WVS_LAUNCH;
        s->state = WVS_FAILED;
        return s->state;
    }
    if (!wss_init_crypto(&s->session, network, stream, request, capacity, now)) {
        s->start_operation = "session_init";
        s->start_errno = 0;
        stop(s, WVS_SESSION, now);
        return s->state;
    }
    s->session.rx.expected_width = CP_MAIN_VIDEO_W;
    s->session.rx.expected_height = CP_MAIN_VIDEO_H;
    s->session.allow_static_video = 1;
    s->state = WVS_RUNNING;
    return s->state;
}
enum wvs_state wvs_start_crypto(struct wvs_supervisor *s, int network, const char *path, int logfd,
                                unsigned seconds, const struct cv_request *request, size_t capacity,
                                uint64_t now, void (*request_idr)(void *), void *command_context) {
    enum wvs_state state = start_crypto(s, network, path, logfd, seconds, request, capacity, now,
                                        request_idr, command_context);
    if (s && s->error != WVS_OK) {
        cp_log_printf("video_start_failed type=110 operation=%s errno=%d "
                      "socket_type=%d socket_type_bytes=%u capacity=%u "
                      "supervisor_error=%u session_error=%u decoder_error=%u\n",
                      s->start_operation ? s->start_operation : "unknown", s->start_errno,
                      s->socket_type, s->socket_type_bytes, (unsigned)capacity, (unsigned)s->error,
                      (unsigned)s->session.error, (unsigned)s->session.decoder_error);
    }
    return state;
}
enum wvs_state wvs_start(struct wvs_supervisor *s, int network, const char *path, int logfd,
                         unsigned seconds, const unsigned char shared[32], uint64_t id,
                         size_t capacity, uint64_t now) {
    struct cv_request request = {0};
    request.mode = CV_CHACHA;
    request.connection_id = id;
    if (shared) {
        memcpy(request.key, shared, sizeof(request.key));
    }
    enum wvs_state rc = wvs_start_crypto(s, network, path, logfd, seconds, shared ? &request : NULL,
                                         capacity, now, NULL, NULL);
    volatile unsigned char *p = request.key;
    for (unsigned i = 0; i < sizeof(request.key); i++) {
        p[i] = 0;
    }
    return rc;
}
static void update_presentation(struct wvs_supervisor *s, uint64_t now) {
    struct wss_session *session = &s->session;
    if (session->rx.frames != s->logged_frames &&
        (session->rx.frames <= WVS_DIAGNOSTIC_FRAMES ||
         (session->rx.idr_frames != s->logged_idrs &&
          session->rx.idr_frames <= WVS_DIAGNOSTIC_FRAMES))) {
        cp_log_printf("video_main_input mono_ms=%llu stream_id=%llu frames=%llu idrs=%llu "
                      "nal_mask=0x%x skipped=%u decoder_ready=%u\n",
                      (unsigned long long)now, (unsigned long long)s->connection_id,
                      (unsigned long long)session->rx.frames,
                      (unsigned long long)session->rx.idr_frames, session->rx.last_nal_mask,
                      session->rx.skipped, session->live.ready);
    }
    s->logged_frames = session->rx.frames;
    s->logged_idrs = session->rx.idr_frames;
    if (s->state == WVS_RUNNING && session->live.ready) {
        unsigned idle = now - session->last_data >= WSS_IDLE_MS;
        if (!idle) {
            s->idle_requested = 0;
        }
        if ((s->refresh_count < WVS_START_REFRESH_LIMIT && now >= s->refresh_at) ||
            (idle && !s->idle_requested)) {
            unsigned startup_resync = !s->refresh_count && session->startup_discarded_bytes != 0;
            if (s->request_idr) {
                s->request_idr(s->command_context);
            }
            s->refresh_count++;
            s->refresh_at = now + WVS_REFRESH_INTERVAL_MS;
            s->idle_requested = idle;
            cp_log_printf("video_main_refresh mono_ms=%llu stream_id=%llu reason=%s count=%u "
                          "startup_discarded_bytes=%zu\n",
                          (unsigned long long)now, (unsigned long long)s->connection_id,
                          startup_resync ? "startup_backlog"
                          : idle         ? "static_video"
                                         : "startup",
                          s->refresh_count, session->startup_discarded_bytes);
        }
    }
}
enum wvs_state wvs_tick(struct wvs_supervisor *s, uint64_t now) {
    int child;
    if (!s)
        return WVS_FAILED;
    if (s->state == WVS_DONE || s->state == WVS_FAILED)
        return s->state;
    if (now < s->now) {
        stop(s, WVS_CLOCK, s->now);
        now = s->now;
    }
    s->now = now;
    if (s->state == WVS_RUNNING) {
        enum wss_state result = wss_tick(&s->session, now);
        if (result == WSS_FAILED)
            stop(s, WVS_SESSION, now);
        else if (result == WSS_DONE) {
            s->state = WVS_WAIT_EXIT;
            s->exit_since = now;
        }
    }
    child = wdc_poll(&s->child, now);
    if (child < 0) {
        stop(s, WVS_CHILD, now);
    } else if (child == 1) {
        if (s->state == WVS_WAIT_EXIT && WIFEXITED(s->child.status) &&
            !WEXITSTATUS(s->child.status))
            s->state = WVS_DONE;
        else
            stop(s, WVS_CHILD, now);
    } else if (s->state == WVS_WAIT_EXIT && now - s->exit_since >= 5000) {
        stop(s, WVS_EXIT_TIMEOUT, now);
    }
    update_presentation(s, now);
    return s->state;
}
void wvs_cancel(struct wvs_supervisor *s, uint64_t now) {
    if (!s || s->state == WVS_DONE || s->state == WVS_FAILED)
        return;
    if (now < s->now)
        now = s->now;
    s->now = now;
    stop(s, WVS_CANCELLED, now);
}
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
}
void wvs_close(struct wvs_supervisor *s) {
    if (!s || !s->active) {
        return;
    }
    cp_log_printf("video_main_stop session_reason=%s messages=%llu last_data_mono_ms=%llu "
                  "partial_age_ms=%llu header_bytes=%zu body_bytes=%zu body_length=%zu "
                  "kind_valid=%u kind=%u\n",
                  wss_error_name(s->session.error), (unsigned long long)s->session.failure.messages,
                  (unsigned long long)s->session.failure.last_data_ms,
                  (unsigned long long)s->session.failure.partial_age_ms,
                  s->session.failure.header_bytes, s->session.failure.body_bytes,
                  s->session.failure.body_length, s->session.failure.kind_valid,
                  s->session.failure.kind);
    wvs_cancel(s, now_ms());
    while (s->state != WVS_DONE && s->state != WVS_FAILED) {
        struct timespec pause = {0, WVS_TICK_MS * 1000000};
        nanosleep(&pause, NULL);
        wvs_tick(s, now_ms());
    }
    cp_log_printf("video_end state=%u error=%u type=110 session_state=%u session_error=%u "
                  "decoder_delivery_error=%u child_status=%d mono_ms=%llu "
                  "delivery_failure_mono_ms=%llu queue_oldest_age_ms=%llu queued_bytes=%zu "
                  "delivery_opened_mono_ms=%llu decoder_ready=%u decoder_ready_mono_ms=%llu "
                  "queue_age_limit_ms=%u queue_delivery_age_ms=%llu "
                  "receive_error=%s receive_failure_mono_ms=%llu receive_message_index=%llu "
                  "receive_kind_valid=%u receive_kind=%u receive_header_bytes=%zu "
                  "receive_body_bytes=%zu receive_body_length=%zu receive_allocation_errno=%d\n",
                  (unsigned)s->state, (unsigned)s->error, (unsigned)s->session.state,
                  (unsigned)s->session.error, (unsigned)s->session.decoder_error, s->child.status,
                  (unsigned long long)now_ms(), (unsigned long long)s->session.live.failure_at,
                  (unsigned long long)s->session.live.failure_oldest_age_ms,
                  s->session.live.failure_queued_bytes, (unsigned long long)s->session.live.opened,
                  s->session.live.ready, (unsigned long long)s->session.live.ready_at, WSL_AGE_MS,
                  (unsigned long long)s->session.live.failure_delivery_age_ms,
                  wsr_error_name(s->session.rx.failure.error),
                  (unsigned long long)s->session.rx.failure.detected_at_ms,
                  (unsigned long long)s->session.rx.failure.message_index,
                  s->session.rx.failure.kind_valid, s->session.rx.failure.kind,
                  s->session.rx.failure.header_bytes, s->session.rx.failure.body_bytes,
                  s->session.rx.failure.body_length, s->session.rx.failure.allocation_errno);
    s->active = 0;
    s->request_idr = NULL;
    s->command_context = NULL;
}
