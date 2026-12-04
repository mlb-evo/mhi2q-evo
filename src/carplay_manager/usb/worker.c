#define _POSIX_C_SOURCE 200809L
#include "../carplay_manager.h"
#include "iap2_link.h"
#include "iap2_identity.h"
#include "worker_ipc.h"
#include "../private_data.h"
#include "../vehicle_measurements.h"
#include "../../common/async_log.h"
#include "../../common/mfi/mfi_auth_job.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
static volatile sig_atomic_t stopping;
static void stop_worker(int signo) {
    (void)signo;
    stopping = 1;
}
static int write_all(int fd, const unsigned char *p, unsigned n) {
    while (n && !stopping) {
        ssize_t done = write(fd, p, n);
        if (done < 0 && errno == EINTR) {
            continue;
        }
        if (done <= 0) {
            return 0;
        }
        p += done;
        n -= (unsigned)done;
    }
    return n == 0;
}
static int progress(enum cm_progress value) {
    unsigned char record[CM_STATUS_BYTES] = {0};
    record[CM_STATUS_BYTES - 1] = (unsigned char)value;
    return write_all(CM_WORKER_STATUS_FD, record, sizeof(record));
}
struct usb_application {
    struct cua_capabilities capabilities;
    struct cm_usb_link *link;
    struct cua_message queue[CUA_SLOTS];
    unsigned head, count, peak;
    uint64_t now, report_at, usb_reads, usb_bytes, last_usb_ms;
    uint64_t control_seen, control_filtered, last_control_ms;
    uint64_t np_seen, np_filtered, np_queued, np_sent, last_np_ms;
    uint64_t ipc_sent, ipc_blocked, last_ipc_ms;
    uint64_t usb_writes, usb_write_bytes, last_write_ms, poll_calls, poll_timeouts, poll_input;
    unsigned last_poll_revents;
};
static void application_diagnostic(const struct usb_application *a, const char *stage) {
    int saved = errno;
    cp_log_printf("wired_usb_activity stage=%s usb_reads=%llu usb_bytes=%llu last_usb_ms=%llu "
                  "control_seen=%llu control_filtered=%llu last_control_ms=%llu np_seen=%llu "
                  "np_filtered=%llu np_queued=%llu np_sent=%llu last_np_ms=%llu ipc_sent=%llu "
                  "ipc_blocked=%llu last_ipc_ms=%llu now_ms=%llu queued=%u queue_peak=%u auth=%u "
                  "identified=%u application_ready=%u app_token=%u app_submitted=%u retries=%u "
                  "link_packets=%u control_packets=%u duplicates=%u unhandled_data=%u "
                  "frame_pending_bytes=%u csm_pending_bytes=%u protocol_error=%u "
                  "usb_writes=%llu usb_write_bytes=%llu last_write_ms=%llu poll_calls=%llu "
                  "poll_timeouts=%llu poll_input=%llu last_poll_revents=0x%x "
                  "rx_sequence=%u tx_sequence=%u last_flags=0x%x last_sequence=%u last_ack=%u "
                  "waiting=%u waiting_sequence=%u pending_bytes=%u\n",
                  stage, (unsigned long long)a->usb_reads, (unsigned long long)a->usb_bytes,
                  (unsigned long long)a->last_usb_ms, (unsigned long long)a->control_seen,
                  (unsigned long long)a->control_filtered, (unsigned long long)a->last_control_ms,
                  (unsigned long long)a->np_seen, (unsigned long long)a->np_filtered,
                  (unsigned long long)a->np_queued, (unsigned long long)a->np_sent,
                  (unsigned long long)a->last_np_ms, (unsigned long long)a->ipc_sent,
                  (unsigned long long)a->ipc_blocked, (unsigned long long)a->last_ipc_ms,
                  (unsigned long long)a->now, a->count, a->peak, a->link->core.auth_success,
                  a->link->core.identify_accepted, a->link->application_ready, a->link->app_token,
                  a->link->app_submitted, a->link->retries, a->link->core.received_packets,
                  a->link->core.control_packets, a->link->core.duplicate_packets,
                  a->link->core.unhandled_data_packets, a->link->core.used, a->link->core.csm_used,
                  (unsigned)a->link->core.error, (unsigned long long)a->usb_writes,
                  (unsigned long long)a->usb_write_bytes, (unsigned long long)a->last_write_ms,
                  (unsigned long long)a->poll_calls, (unsigned long long)a->poll_timeouts,
                  (unsigned long long)a->poll_input, a->last_poll_revents,
                  a->link->core.rx_sequence, a->link->core.tx_sequence,
                  a->link->core.last_packet_flags, a->link->core.last_packet_sequence,
                  a->link->core.last_packet_ack, a->link->core.waiting,
                  a->link->core.waiting_sequence, a->link->pending_size);
    errno = saved;
}
static int application_forward(struct usb_application *a, unsigned op, unsigned session,
                               const unsigned char *p, unsigned n) {
    if (a->count == CUA_SLOTS || n > sizeof(a->queue[0].payload)) {
        cp_log_printf("wired_usb_activity stage=queue_rejected now_ms=%llu op=%u session=%u "
                      "bytes=%u queued=%u\n",
                      (unsigned long long)a->now, op, session, n, a->count);
        return 0;
    }
    struct cua_message *m = &a->queue[(a->head + a->count++) % CUA_SLOTS];
    if (a->count > a->peak) {
        a->peak = a->count;
    }
    m->op = op;
    m->session = session;
    m->size = n;
    memcpy(m->payload, p, n);
    return 1;
}
static int application_control(void *context, const unsigned char *p, unsigned n) {
    struct usb_application *a = context;
    struct cm_usb_link *l = a->link;
    unsigned id = iap2_core_read_u16(p + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
    ++a->control_seen;
    a->last_control_ms = a->now;
    if (id == IAP2_MSG_NOW_PLAYING_UPDATE) {
        ++a->np_seen;
        a->last_np_ms = a->now;
    }
    int vehicle = a->capabilities.status_fields && (id == IAP2_MSG_START_VEHICLE_STATUS_UPDATES ||
                                                    id == IAP2_MSG_STOP_VEHICLE_STATUS_UPDATES);
    if (!l->core.auth_success || !l->core.identify_accepted ||
        (!cm_usb_message_received(id) && !vehicle)) {
        ++a->control_filtered;
        if (id == IAP2_MSG_NOW_PLAYING_UPDATE) {
            ++a->np_filtered;
        }
        return 1;
    }
    int accepted = application_forward(a, CUA_CONTROL, IAP2_LINK_CONTROL_SESSION, p, n);
    if (accepted && id == IAP2_MSG_NOW_PLAYING_UPDATE) {
        ++a->np_queued;
    }
    return accepted;
}
static int application_file(void *context, unsigned session, const unsigned char *p, unsigned n) {
    return application_forward(context, CUA_FILE, session, p, n);
}
static int application_tick(struct usb_application *a) {
    struct cm_usb_link *l = a->link;
    struct cua_message m;
    while (a->count) {
        struct cua_message *queued = &a->queue[a->head];
        int sent = cua_send(CM_WORKER_STATUS_FD, queued->op, 0, queued->session, queued->payload,
                            queued->size);
        if (sent < 0) {
            cp_log_printf(
                "wired_usb_activity stage=ipc_send_failed now_ms=%llu errno=%d op=%u bytes=%u\n",
                (unsigned long long)a->now, errno, queued->op, queued->size);
            return 0;
        }
        if (!sent) {
            ++a->ipc_blocked;
            return 1;
        }
        ++a->ipc_sent;
        a->last_ipc_ms = a->now;
        if (queued->op == CUA_CONTROL && queued->size >= IAP2_CONTROL_CSM_HEADER_BYTES &&
            iap2_core_read_u16(queued->payload + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET) ==
                IAP2_MSG_NOW_PLAYING_UPDATE) {
            ++a->np_sent;
        }
        cm_private_wipe(queued, sizeof(*queued));
        a->head = (a->head + 1u) % CUA_SLOTS;
        --a->count;
    }
    if (l->completed_token) {
        int rc = cua_send(CM_WORKER_STATUS_FD, CUA_SENT, l->completed_token, 0, NULL, 0);
        if (rc < 0) {
            return 0;
        }
        if (!rc) {
            return 1;
        }
        l->completed_token = 0;
    }
    int rc = cua_receive(CM_WORKER_STATUS_FD, &m);
    if (rc <= 0) {
        return rc == 0;
    }
    if (m.op == CUA_HELLO) {
        if (l->application_ready || m.size || m.session || m.token) {
            return 0;
        }
        l->application_ready = 1;
        l->application_control = application_control;
        l->application_file = application_file;
        l->application_context = a;
        return cua_send(CM_WORKER_STATUS_FD, CUA_READY, 0,
                        l->core.file_session_present ? l->core.file_session : 0,
                        (const unsigned char *)&a->capabilities, sizeof(a->capabilities)) == 1;
    }
    if ((m.op != CUA_CONTROL && m.op != CUA_FILE) ||
        (m.op == CUA_CONTROL && m.session != IAP2_LINK_CONTROL_SESSION) ||
        (m.op == CUA_FILE && m.session == IAP2_LINK_CONTROL_SESSION)) {
        return 0;
    }
    return cm_usb_application_queue(l, m.token, m.session, m.payload, m.size);
}
static int identity_prelude(struct cua_vehicle_identity *identity) {
    uint64_t start = cm_now_ms();
    while (!stopping) {
        struct cua_message message;
        int rc = cua_receive(CM_WORKER_STATUS_FD, &message);
        if (rc < 0) {
            return 0;
        }
        if (rc > 0) {
            if (message.op != CUA_IDENTITY || message.token || message.session ||
                message.size != sizeof(*identity)) {
                return 0;
            }
            memcpy(identity, message.payload, sizeof(*identity));
            return identity->available <= 1 &&
                   (identity->available ? identity->engine <= IAP2_VEHICLE_ENGINE_CNG
                                        : !identity->engine);
        }
        uint64_t now = cm_now_ms();
        if (!start || now < start || now - start >= CUA_IDENTITY_WAIT_MS) {
            return 0;
        }
        struct timespec pause = {0, CM_POLL_MS * 1000000L};
        nanosleep(&pause, NULL);
    }
    return 0;
}
static int run_usb(const char *endpoint, const char *identity_helper, const char *auth_helper) {
    struct cm_usb_link link;
    struct mfi_auth_job job;
    struct usb_application *application = NULL;
    unsigned char input[IAP2_CORE_FRAME], identity[IAP2_ID_SOURCE_MAX_BYTES];
    unsigned kind = 0;
    int result = 1, detected = 0, linked = 0, identified = 0, reported = 0, active = 0;
    int fd = -1, session = identity_helper && auth_helper;

    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_worker;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) || sigaction(SIGINT, &action, NULL)) {
        return result;
    }
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &action, NULL)) {
        return result;
    }
    if (session ? !cua_configure(CM_WORKER_STATUS_FD)
                : fcntl(CM_WORKER_STATUS_FD, F_SETFD, FD_CLOEXEC) < 0) {
        return result;
    }
    memset(&job, 0, sizeof(job));
    job.fd = -1;
    if (session) {
        application = calloc(1, sizeof(*application));
        if (!application) {
            goto done;
        }
        application->link = &link;
        if (auth_helper[0] != '/' || access(auth_helper, X_OK)) {
            cp_log_printf("carplay_manager=auth_helper_unavailable errno=%d\n", errno);
            goto done;
        }
        struct cua_vehicle_identity vehicle;
        if (!identity_prelude(&vehicle)) {
            cp_log_puts("carplay_manager=usb_identity_prelude_rejected");
            goto done;
        }
        int size = cm_usb_identity_child(identity_helper, identity, sizeof(identity), &stopping);
        if (size && vehicle.available) {
            unsigned char source[sizeof(identity)];
            memcpy(source, identity, (unsigned)size);
            size = (int)iap2_identity_add_vehicle(source, (unsigned)size, vehicle.engine,
                                                  CM_VEHICLE_STATUS_SUPPORTED, identity,
                                                  sizeof(identity));
            cm_private_wipe(source, sizeof(source));
        }
        unsigned status_fields = 0, location_fields = 0;
        if (size && !iap2_vehicle_identity_masks(identity, (unsigned)size, &status_fields,
                                                 &location_fields)) {
            size = 0;
        }
        application->capabilities.status_fields = status_fields;
        application->capabilities.location_fields = location_fields;
        if (!size || !cm_usb_session_init(&link, identity, (unsigned)size)) {
            goto done;
        }
    } else {
        cm_usb_link_init(&link);
    }
    cm_private_wipe(identity, sizeof(identity));
    if (stopping) {
        goto done;
    }
    fd = open(endpoint, O_RDWR);
    if (fd < 0) {
        cp_log_printf("carplay_manager=usb_open_failed stage=open errno=%d\n", errno);
        goto done;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        cp_log_printf("carplay_manager=usb_open_failed stage=cloexec errno=%d\n", errno);
        goto done;
    }
    if (!progress(CM_USB_OPEN)) {
        goto done;
    }
    link.next_send = cm_now_ms() + CM_USB_MARKER_RETRY_MS;
    while (!stopping) {
        uint64_t now = cm_now_ms();
        if (application) {
            application->now = now;
        }
        if (!now || !cm_usb_link_tick(&link, now)) {
            cp_log_printf("carplay_manager=usb_protocol_failed error=%u auth_stop=%u "
                          "transport_failure=%s retries=%u\n",
                          (unsigned)link.core.error, (unsigned)link.core.auth_stop,
                          link.failure == CM_USB_FAILURE_RETRY_EXHAUSTED ? "retry_exhausted"
                                                                         : "none",
                          link.retries);
            goto done;
        }
        if (link.output_size) {
            if (!write_all(fd, link.output, link.output_size)) {
                cp_log_printf("carplay_manager=usb_write_failed errno=%d\n", errno);
                goto done;
            }
            if (application) {
                ++application->usb_writes;
                application->usb_write_bytes += link.output_size;
                application->last_write_ms = cm_now_ms();
            }
            cm_usb_link_written(&link, cm_now_ms());
        }
        if (!linked && link.ready) {
            linked = 1;
            if (!progress(CM_USB_LINK_READY)) {
                goto done;
            }
            if (!session) {
                result = 0;
                goto done;
            }
        }
        if (linked && !identified && link.core.identify_accepted) {
            identified = 1;
            if (!progress(CM_USB_IDENTIFIED)) {
                goto done;
            }
        }
        if (identified && !reported && link.session_ready) {
            reported = 1;
            if (!progress(CM_USB_SESSION_READY)) {
                goto done;
            }
            cp_log_puts("carplay_manager=usb_identity_auth_ready media_ready=0");
        }
        if (reported && now >= application->report_at) {
            application_diagnostic(application, "periodic");
            application->report_at = now + CUA_DIAGNOSTIC_INTERVAL_MS;
        }
        if (reported && !application_tick(application)) {
            cp_log_puts("carplay_manager=usb_application_failed");
            goto done;
        }
        if (!active && session && link.core.backend_request) {
            kind = link.core.backend_request;
            if (!mfi_auth_job_start(&job, auth_helper, kind, link.core.challenge, now)) {
                cp_log_printf("carplay_manager=auth_start_failed stage=%s errno=%d\n", job.stage,
                              job.error);
                goto done;
            }
            active = 1;
        }
        if (active) {
            int state = mfi_auth_job_poll(&job, now);
            if (state < 0) {
                cp_log_printf("carplay_manager=auth_helper_failed stage=%s errno=%d\n", job.stage,
                              job.error);
                goto done;
            }
            if (state > 0) {
                if (!cm_usb_auth_complete(&link, kind, job.bytes + MFI_HELPER_HEADER_SIZE,
                                          (unsigned)job.used - MFI_HELPER_HEADER_SIZE)) {
                    goto done;
                }
                mfi_auth_job_clear(&job);
                active = 0;
            }
        }

        /* Backpressure is bounded in userspace; stop taking new USB bytes
         * until the parent drains the accepted application packets. */
        if (application && application->count) {
            struct pollfd empty = {-1, 0, 0};
            poll(&empty, 0, CM_POLL_MS);
            continue;
        }
        struct pollfd p = {fd, POLLIN, 0};
        int available = poll(&p, 1, CM_POLL_MS);
        if (application) {
            ++application->poll_calls;
            if (!available) {
                ++application->poll_timeouts;
            }
            if (p.revents & POLLIN) {
                ++application->poll_input;
            }
            application->last_poll_revents = (unsigned)p.revents;
        }
        if (available < 0 && errno == EINTR) {
            continue;
        }
        if (available < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            cp_log_printf("carplay_manager=usb_poll_failed errno=%d revents=0x%x linked=%d "
                          "identified=%d ready=%d\n",
                          available < 0 ? errno : 0, (unsigned)p.revents, linked, identified,
                          reported);
            goto done;
        }
        if (!(p.revents & POLLIN)) {
            continue;
        }
        ssize_t n = read(fd, input, sizeof(input));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (application && n > 0) {
            ++application->usb_reads;
            application->usb_bytes += (uint64_t)n;
            application->now = application->last_usb_ms = cm_now_ms();
        }
        if (n <= 0 || !cm_usb_link_feed(&link, input, (unsigned)n, cm_now_ms())) {
            cp_log_printf("carplay_manager=usb_receive_failed errno=%d protocol_error=%u "
                          "auth_stop=%u auth_failure=%u\n",
                          n < 0 ? errno : 0, (unsigned)link.core.error,
                          (unsigned)link.core.auth_stop, link.core.auth_failure);
            goto done;
        }
        if (!detected && link.core.detected) {
            detected = 1;
            if (!progress(CM_USB_DETECTED)) {
                goto done;
            }
        }
    }
    result = 0;
done:

    if (active || job.pid > 0) {
        mfi_auth_job_cancel(&job);
        while (mfi_auth_job_poll(&job, cm_now_ms()) == 0) {
            struct pollfd empty = {-1, 0, 0};
            poll(&empty, 0, CM_POLL_MS);
        }
    }
    mfi_auth_job_clear(&job);
    if (fd >= 0) {
        close(fd);
    }
    cm_private_wipe(identity, sizeof(identity));
    cm_private_wipe(input, sizeof(input));
    if (application && reported) {
        application->now = cm_now_ms();
        application_diagnostic(application, "exit");
    }
    cm_private_wipe(&link, sizeof(link));
    if (application) {
        cm_private_wipe(application, sizeof(*application));
        free(application);
    }
    return result;
}
int cm_usb_worker(const char *endpoint) {
    return run_usb(endpoint, NULL, NULL);
}
int cm_usb_session_worker(const char *endpoint, const char *identity, const char *auth) {
    return run_usb(endpoint, identity, auth);
}
