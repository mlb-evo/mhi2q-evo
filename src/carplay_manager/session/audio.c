#include "audio.h"
#include "../../../third_party/monocypher/monocypher.h"
#include "../../common/async_log.h"
#include <string.h>
uint64_t cp_audio_next_generation(uint64_t *counter) {
    return *counter == UINT64_MAX ? 0 : ++*counter;
}
static int poll_focus(const struct cp_audio_engine *e, const struct cp_audio_lane *l,
                      uint64_t now) {
    return l->focus_required ? e->focus->poll(e->focus->context, l->role, l->focus_id, now)
                             : CP_AUDIO_FOCUS_GRANTED;
}
static const char *sink(const struct cp_audio_lane *l) {
    return l->input                   ? "qnx_microphone"
           : !l->focus_required       ? "discard"
           : l->role == WAI_PCM_MEDIA ? "qnx_media_helper"
                                      : "qnx_main_output";
}
/* No keys, addresses or audio bytes; counters and state only. */
static void lane_state(unsigned i, const struct cp_audio_lane *l, uint64_t generation,
                       const struct wai_statistics *s, const char *reason) {
    cp_log_printf(
        "audio_state lane=%u type=%u generation=%llu audio_sink=%s "
        "authenticated_packets=%llu authenticated_bytes=%llu pcm_delivered=%llu "
        "pcm_discarded_bytes=%llu auth_failures=%llu replays=%llu gaps=%llu "
        "queue_drops=%llu total_drops=%llu control_packets=%llu compressed_queued=%u "
        "decoded_samples=%llu driver_bytes=%llu captured_samples=%llu sent_packets=%llu "
        "sent_bytes=%llu send_drops=%llu helper_ready=%u hmi_ready=%u reason=%s error=%u\n",
        i, (unsigned)l->type, (unsigned long long)generation, sink(l),
        (unsigned long long)s->authenticated, (unsigned long long)s->authenticated_bytes,
        (unsigned long long)s->delivered, (unsigned long long)s->discarded_bytes,
        (unsigned long long)s->auth_failures, (unsigned long long)s->replays,
        (unsigned long long)s->gap_samples, (unsigned long long)s->queue_drops,
        (unsigned long long)s->dropped, (unsigned long long)s->control_packets, s->queued,
        (unsigned long long)s->decoded_samples, (unsigned long long)s->driver_bytes,
        (unsigned long long)s->captured_samples, (unsigned long long)s->sent_packets,
        (unsigned long long)s->sent_bytes, (unsigned long long)s->send_drops, l->state.ready,
        l->state.started, reason, s->error);
}
int cp_audio_lane_ready(const struct cp_audio_lane *l) {
    return l->state.active && l->state.started && !l->state.closing && !l->state.failed;
}
int cp_audio_close(const struct cp_audio_engine *e, unsigned i, enum cp_audio_close_reason why,
                   const char *reason) {
    struct cp_audio_lane *l = &e->lane[i];
    crypto_wipe(l->buffered_key, sizeof(l->buffered_key));
    if (!l->state.active) {
        return 0;
    }
    lane_state(i, l, l->state.generation, &l->state.stats, reason);
    int closed = cp_audio_lane_close(&l->state, l->focus_required ? e->focus : NULL, l->role,
                                     l->focus_id, why, e->helper->pid > 0);
    cp_log_printf("audio_cleanup lane=%u type=%u result=%s\n", i, (unsigned)l->type,
                  l->state.closing ? "awaiting_service_close" : "complete");
    return closed;
}
static void lane_failed(const struct cp_audio_engine *e, unsigned i, enum cp_audio_close_reason why,
                        const char *reason) {
    e->lane[i].state.failed = 1;
    (void)cp_audio_close(e, i, why, reason);
}
void cp_audio_fail(const struct cp_audio_engine *e, const char *reason, uint64_t now) {
    for (unsigned i = 0; i < e->lane_count; ++i) {
        struct cp_audio_lane_state *s = &e->lane[i].state;
        s->failed |= s->active;
        (void)cp_audio_close(e, i, CP_AUDIO_CLOSE_OTHER, reason);
        /* A fresh helper must reconfigure every lane; nothing waits for CLOSE. */
        s->closing = s->close_sent = s->configured = 0;
        s->retiring_generation = 0;
    }
    wai_helper_stop(e->helper, now);
}
/* The helper is gone or unusable: no lane can still be acknowledged. */
static void engine_fault(const struct cp_audio_engine *e, enum cp_audio_fault fault, uint64_t now) {
    static const char *const reasons[] = {[CP_AUDIO_HELPER_REAP] = "helper_exit",
                                          [CP_AUDIO_PROTOCOL] = "helper_protocol",
                                          [CP_AUDIO_LIVENESS] = "helper_liveness",
                                          [CP_AUDIO_HEARTBEAT_SEND] = "helper_send",
                                          [CP_AUDIO_CLOSE_SEND] = "helper_close_send",
                                          [CP_AUDIO_CONFIGURE_SEND] = "helper_configure_send",
                                          [CP_AUDIO_START_SEND] = "helper_start_send",
                                          [CP_AUDIO_CAPTURE_SEND] = "helper_capture_control",
                                          [CP_AUDIO_UNEXPECTED_STARTED] =
                                              "helper_unexpected_started"};
    cp_audio_fail(e, reasons[fault], now);
}
static void lane_fault(const struct cp_audio_engine *e, unsigned i,
                       enum cp_audio_lane_fault fault) {
    static const char *const reasons[] = {
        [CP_AUDIO_START_EXPIRED] = "driver_prepare_timeout",
        [CP_AUDIO_READY_EXPIRED] = "service_prepare_timeout",
        [CP_AUDIO_RETIRED_EXPIRED] = "retired_lane_deadline",
        [CP_AUDIO_FOCUS_FAILED_FAULT] = "readiness_or_liveness_failed",
        [CP_AUDIO_READINESS_EXPIRED] = "readiness_or_liveness_failed",
        [CP_AUDIO_FOCUS_LOST_FAULT] = "audio_focus_lost"};
    const struct cp_audio_lane *l = &e->lane[i];
    lane_failed(
        e, i, fault == CP_AUDIO_FOCUS_LOST_FAULT ? CP_AUDIO_CLOSE_FOCUS_LOST : CP_AUDIO_CLOSE_OTHER,
        fault != CP_AUDIO_PREPARED_FAILED ? reasons[fault]
        : l->role != WAI_PCM_MEDIA        ? "microphone_hmi_prepared_failed"
                                          : "hmi_prepared_failed");
}
int cp_audio_slot(const struct cp_audio_engine *e, uint64_t type, enum ap_setup_role role) {
    role = ap_setup_normalized_role(role);
    int free_slot = -1;
    unsigned preferred = type == RX_STREAM_MAIN_AUDIO  ? WAI_MAIN
                         : type == RX_STREAM_ALT_AUDIO ? WAI_ALT
                                                       : WAI_MEDIA;
    for (unsigned i = 0; i < e->lane_count; ++i) {
        const struct cp_audio_lane *l = &e->lane[i];
        if (l->type == type && l->audio_type == role) {
            return (int)i;
        }
    }
    /* 102/103 share the sole AAC-media route; other roles have private slots. */
    if (preferred == WAI_MEDIA) {
        return preferred < e->lane_count ? (int)preferred : -1;
    }
    if (preferred < e->lane_count && !e->lane[preferred].state.active &&
        !e->lane[preferred].state.closing && !e->lane[preferred].state.retiring_generation) {
        return (int)preferred;
    }
    for (unsigned i = WAI_EXTRA; i < e->lane_count; ++i) {
        const struct cp_audio_lane *l = &e->lane[i];
        if (!l->state.active && !l->state.closing && !l->state.retiring_generation) {
            free_slot = (int)i;
            break;
        }
    }
    return free_slot;
}
static int lane_matches(const struct cp_audio_lane *l, uint64_t type, unsigned has_id, uint64_t id,
                        unsigned has_role, enum ap_setup_role role) {
    return l->type == type && (!has_id || (l->connection_id_present && l->id == id)) &&
           (!has_role || l->audio_type == role);
}
/* The replaced stream of a cross-type handover still answers its own selector. */
static int retired_matches(const struct cp_audio_lane *l, uint64_t type, unsigned has_id,
                           uint64_t id, unsigned has_role, enum ap_setup_role role) {
    return l->retired_type == type && l->type != type &&
           (!has_id || (l->retired_id_present && l->retired_id == id)) &&
           (!has_role || l->retired_audio_type == role);
}
int cp_audio_select(const struct cp_audio_engine *e, uint64_t type, unsigned has_id, uint64_t id,
                    unsigned has_role, enum ap_setup_role role) {
    int found = -1;
    for (unsigned live = 1;; --live) {
        for (unsigned i = 0; i < e->lane_count; ++i) {
            const struct cp_audio_lane *l = &e->lane[i];
            if (live ? !l->state.active || !lane_matches(l, type, has_id, id, has_role, role)
                : l->state.active ? !retired_matches(l, type, has_id, id, has_role, role)
                                  : !lane_matches(l, type, has_id, id, has_role, role) &&
                                        !retired_matches(l, type, has_id, id, has_role, role)) {
                continue;
            }
            if (found >= 0) {
                return -2;
            }
            found = (int)i;
        }
        if (found >= 0 || !live) {
            break;
        }
    }
    return found;
}
/* Every media output stream is one transport of the one media route:
 * realtime 100 (USB) or 102 (WLAN) and buffered 103. The phone moves media
 * between them while the old stream is still set up (USB capture 2026-12-02:
 * type-100 media PCM, then a type-103 SETUP; WLAN car log 2026-12-03: a
 * type-102 SETUP before the type-103 TEARDOWN on a switch to Spotify).
 * Refusing it ended the session, so the newer stream takes the route, in
 * either direction and on a shared or a separate lane. */
int cp_audio_media_lane(const struct cp_audio_lane *l) {
    return l->role == WAI_PCM_MEDIA && !l->input && l->focus_required &&
           (l->type == RX_STREAM_MAIN_AUDIO || l->type == RX_STREAM_MAIN_HIGH_AUDIO ||
            l->type == RX_STREAM_MAIN_BUFFERED_AUDIO);
}
static int media_handover(const struct cp_audio_lane *request, const struct cp_audio_lane *other) {
    return cp_audio_media_lane(request) && cp_audio_media_lane(other);
}
int cp_audio_inherited_ports(const struct cp_audio_lane *l, uint64_t type, unsigned *data,
                             unsigned *control) {
    if (l->type == type && (l->state.active || l->state.closing || l->state.retiring_generation)) {
        *data = l->data_port;
        *control = l->control_port;
        return 1;
    }
    if (l->retired_type == type && l->state.retiring_generation) {
        *data = l->retired_data_port;
        *control = l->retired_control_port;
        return 1;
    }
    return 0;
}
int cp_audio_open(const struct cp_audio_engine *e, unsigned i, const struct cp_audio_lane *request,
                  uint64_t now) {
    if (i >= e->lane_count) {
        return 0;
    }
    struct cp_audio_lane *l = &e->lane[i];
    const int cross_type = l->state.active && l->type != request->type;
    if (e->helper->stopping || (l->state.active &&
                                (l->type != request->type ||
                                 l->audio_type != ap_setup_normalized_role(request->audio_type)) &&
                                !(cross_type && media_handover(request, l)))) {
        return 0;
    }
    /* Native routes and capture devices have one owner each. Reject before
     * replacing anything; role aliases never silently steal another route. */
    for (unsigned n = 0; n < e->lane_count; ++n) {
        const struct cp_audio_lane *other = &e->lane[n];
        if (n != i && other->state.active && !media_handover(request, other) &&
            ((request->input && other->input) ||
             (request->focus_required && other->focus_required && request->role == other->role))) {
            return 0;
        }
    }
    for (unsigned n = 0; n < e->lane_count; ++n) {
        if (n != i && e->lane[n].state.active && media_handover(request, &e->lane[n])) {
            (void)cp_audio_close(e, n, CP_AUDIO_CLOSE_OTHER, "media_handover");
        }
    }
    if (l->state.active) {
        (void)cp_audio_close(e, i, CP_AUDIO_CLOSE_OTHER,
                             cross_type ? "media_handover" : "same_role_replacement");
    }
    /* A selective TEARDOWN may still wait for its old CLOSE ACK: keep that
     * configuration as the retiring generation; the new lane waits behind it. */
    uint64_t retiring = l->state.closing ? l->state.generation : l->state.retiring_generation;
    unsigned close_sent = l->state.close_sent;
    struct cp_audio_lane retired = *l;
    if (l->type && l->type != request->type) {
        retired.retired_type = l->type;
        retired.retired_id = l->id;
        retired.retired_id_present = l->connection_id_present;
        retired.retired_audio_type = l->audio_type;
        retired.retired_data_port = l->data_port;
        retired.retired_control_port = l->control_port;
    }
    *l = *request;
    l->retired_type = retired.retired_type;
    l->retired_id = retired.retired_id;
    l->retired_id_present = retired.retired_id_present;
    l->retired_audio_type = retired.retired_audio_type;
    l->retired_data_port = retired.retired_data_port;
    l->retired_control_port = retired.retired_control_port;
    crypto_wipe(&retired, sizeof(retired));
    l->audio_type = ap_setup_normalized_role(l->audio_type);
    memset(&l->state, 0, sizeof(l->state));
    l->state.retiring_generation = retiring;
    l->state.close_sent = close_sent;
    l->focus_id = cp_audio_next_generation(e->next_generation);
    l->state.generation = cp_audio_next_generation(e->next_generation);
    if (!l->focus_id || !l->state.generation) {
        l->state.failed = 1;
        return 0;
    }
    l->state.deadline = now + WAI_PREPARE_MS;
    l->state.active = 1;
    if (l->focus_required &&
        !e->focus->begin(e->focus->context, l->role, l->focus_id, l->state.deadline)) {
        lane_failed(e, i, CP_AUDIO_CLOSE_OTHER, "hmi_begin_failed");
        return 0;
    }
    return 1;
}
int cp_audio_publish_prepared(const struct cp_audio_engine *e, unsigned i) {
    const struct cp_audio_lane *l = &e->lane[i];
    return !l->focus_required || e->focus->prepared(e->focus->context, l->role, l->focus_id);
}
/* A CLOSED or FAILED report for the current generation ends the lane; for a
 * lane already closed it is the configuration's final report. */
static void terminal(const struct cp_audio_engine *e, unsigned i, const struct wai_message *m) {
    struct cp_audio_lane_state *s = &e->lane[i].state;
    if (s->active) {
        lane_failed(e, i, CP_AUDIO_CLOSE_OTHER,
                    m->op == WAI_FAILED ? "helper_failed" : "helper_closed");
    } else {
        lane_state(i, &e->lane[i], m->stream_generation, &m->stats, "retired_closed");
    }
    s->closing = s->configured = s->close_sent = s->ready = s->start_sent = s->started =
        s->capture_paused = 0;
    s->stats.queued = 0;
}
/* The helper runs (started now if needed) before a lane is configured. */
static int helper_running(const struct cp_audio_engine *e, uint64_t now) {
    if (e->helper->pid > 0) {
        return !e->helper->stopping;
    }
    return wai_helper_start(e->helper, *e->helper_path,
                            cp_audio_next_generation(e->next_generation), now);
}
static int send_lane(const struct cp_audio_engine *e, unsigned i, enum wai_op op,
                     uint64_t generation, const struct cp_audio_packet *packet) {
    struct wai_message m;
    wai_init(&m, op, e->helper->generation);
    m.lane = i;
    m.stream_generation = generation;
    if (packet) {
        m.size = packet->size;
        memcpy(m.payload, packet->payload, m.size);
    }
    int result = wai_send(e->helper->fd, &m);
    crypto_wipe(&m, sizeof(m));
    return result;
}
/* The helper's queue is bounded by its media slots; its counters only grow
 * within one stream generation. */
static int valid_statistics(const struct wai_message *m, const struct wai_statistics *s) {
    return m->stream_generation && m->stats.queued <= WAI_MEDIA_QUEUE_SLOTS &&
           m->stats.authenticated >= s->authenticated &&
           m->stats.decoded_samples >= s->decoded_samples &&
           m->stats.driver_bytes >= s->driver_bytes &&
           m->stats.captured_samples >= s->captured_samples &&
           m->stats.sent_packets >= s->sent_packets && m->stats.sent_bytes >= s->sent_bytes &&
           m->stats.send_drops >= s->send_drops;
}
static int receive_messages(const struct cp_audio_engine *e, uint64_t now) {
    for (unsigned n = 0; n < WAI_KERNEL_SLOTS * WAI_LANES; ++n) {
        struct wai_message m;
        int rc = wai_receive(e->helper->fd, &m, e->helper->generation);
        if (!rc) {
            break;
        }
        if (rc < 0 || m.reserved) {
            engine_fault(e, CP_AUDIO_PROTOCOL, now);
            return 0;
        }
        e->helper->report_at = now;
        if (m.lane == WAI_SERVICE_LANE) {
            if (m.op != WAI_STATUS || m.stream_generation || m.size) {
                engine_fault(e, CP_AUDIO_PROTOCOL, now);
                return 0;
            }
            continue;
        }
        if (m.lane >= e->lane_count) {
            engine_fault(e, CP_AUDIO_PROTOCOL, now);
            return 0;
        }
        struct cp_audio_lane_state *s = &e->lane[m.lane].state;
        if (s->retiring_generation && m.stream_generation == s->retiring_generation &&
            (m.op == WAI_CLOSED || m.op == WAI_FAILED)) {
            lane_state(m.lane, &e->lane[m.lane], m.stream_generation, &m.stats, "retired_closed");
            s->retiring_generation = 0;
            s->close_sent = 0;
            continue;
        }
        if (m.stream_generation != s->generation) {
            continue;
        }
        if (m.op == WAI_BUFFERED_ACK && e->policy->control_reply &&
            e->policy->control_reply(e->context, &m)) {
            continue;
        }
        if (m.size) {
            engine_fault(e, CP_AUDIO_PROTOCOL, now);
            return 0;
        }
        if ((m.op != WAI_READY && m.op != WAI_STARTED && m.op != WAI_STATUS && m.op != WAI_CLOSED &&
             m.op != WAI_FAILED) ||
            !valid_statistics(&m, &s->stats)) {
            engine_fault(e, CP_AUDIO_PROTOCOL, now);
            return 0;
        }
        s->stats = m.stats;
        if (m.op == WAI_CLOSED || m.op == WAI_FAILED) {
            terminal(e, m.lane, &m);
        } else if (m.op == WAI_READY && s->active) {
            if (now >= s->deadline && !s->ready) {
                lane_fault(e, m.lane, CP_AUDIO_READY_EXPIRED);
                continue;
            }
            s->ready = 1;
        } else if (m.op == WAI_STARTED && s->active) {
            if (!s->start_sent || !s->ready) {
                engine_fault(e, CP_AUDIO_UNEXPECTED_STARTED, now);
                return 0;
            }
            if (now >= s->deadline) {
                lane_fault(e, m.lane, CP_AUDIO_START_EXPIRED);
                continue;
            }
            s->started = 1;
            cp_log_printf("audio_started lane=%u type=%u generation=%llu\n", m.lane,
                          (unsigned)e->lane[m.lane].type, (unsigned long long)s->generation);
        }
    }
    return 1;
}
static int heartbeat(const struct cp_audio_engine *e, uint64_t now) {
    if (now - e->helper->report_at >= WAI_LIVENESS_MS) {
        engine_fault(e, CP_AUDIO_LIVENESS, now);
        return 0;
    }
    if (now >= e->helper->heartbeat_at) {
        struct wai_message m;
        wai_init(&m, WAI_STATUS, e->helper->generation);
        int rc = wai_send(e->helper->fd, &m);
        if (rc < 0) {
            engine_fault(e, CP_AUDIO_HEARTBEAT_SEND, now);
            return 0;
        }
        if (rc == 1) {
            e->helper->heartbeat_at = now + WAI_STATUS_MS;
        }
    }
    return 1;
}
static enum cp_audio_flow close_lane(const struct cp_audio_engine *e, unsigned i, uint64_t now) {
    struct cp_audio_lane_state *s = &e->lane[i].state;
    if (!s->close_sent && e->helper->pid > 0 && !e->helper->stopping) {
        uint64_t generation = s->retiring_generation ? s->retiring_generation : s->generation;
        int rc = send_lane(e, i, WAI_CLOSE, generation, NULL);
        if (rc < 0) {
            engine_fault(e, CP_AUDIO_CLOSE_SEND, now);
            return CP_AUDIO_HALT;
        }
        if (rc == 1) {
            s->close_sent = 1;
        }
    }
    if (s->active && now >= s->deadline) {
        lane_fault(e, i, CP_AUDIO_RETIRED_EXPIRED);
    }
    return CP_AUDIO_SKIP_LANE;
}
static enum cp_audio_flow run_lane(const struct cp_audio_engine *e, unsigned i, uint64_t now) {
    const struct cp_audio_policy *p = e->policy;
    const struct cp_audio_lane *l = &e->lane[i];
    struct cp_audio_lane_state *s = &e->lane[i].state;
    int rc, focus = poll_focus(e, l, now);
    enum cp_audio_flow flow;
    if (focus == CP_AUDIO_FOCUS_LOST) {
        lane_fault(e, i, CP_AUDIO_FOCUS_LOST_FAULT);
        return CP_AUDIO_SKIP_LANE;
    }
    if (focus == CP_AUDIO_FOCUS_FAILED) {
        lane_fault(e, i, CP_AUDIO_FOCUS_FAILED_FAULT);
        return CP_AUDIO_SKIP_LANE;
    }
    if ((!s->ready || (s->driver_preparing && !s->started)) && now >= s->deadline) {
        lane_fault(e, i, CP_AUDIO_READINESS_EXPIRED);
        return CP_AUDIO_SKIP_LANE;
    }
    if (!s->configured) {
        if (!helper_running(e, now)) {
            lane_failed(e, i, CP_AUDIO_CLOSE_OTHER, "helper_start_failed");
            return CP_AUDIO_SKIP_LANE;
        }
        struct cp_audio_packet packet;
        memset(&packet, 0, sizeof(packet));
        flow = p->configure(e->context, i, &packet, now);
        if (flow != CP_AUDIO_ADVANCE) {
            crypto_wipe(&packet, sizeof(packet));
            return flow;
        }
        if (packet.size > sizeof(packet.payload)) {
            crypto_wipe(&packet, sizeof(packet));
            engine_fault(e, CP_AUDIO_PROTOCOL, now);
            return CP_AUDIO_HALT;
        }
        rc = send_lane(e, i, packet.op, s->generation, &packet);
        crypto_wipe(&packet, sizeof(packet));
        if (rc < 0) {
            engine_fault(e, CP_AUDIO_CONFIGURE_SEND, now);
            return CP_AUDIO_HALT;
        }
        if (rc == 1) {
            s->configured = 1;
        }
    }
    if (l->capture && s->ready && s->started) {
        unsigned paused = !e->focus->capture_enabled(e->focus->context, l->focus_id);
        if (paused != s->capture_paused) {
            rc = send_lane(e, i, paused ? WAI_CAPTURE_PAUSE : WAI_CAPTURE_RESUME, s->generation,
                           NULL);
            if (rc < 0) {
                engine_fault(e, CP_AUDIO_CAPTURE_SEND, now);
                return CP_AUDIO_HALT;
            }
            if (rc == 1) {
                s->capture_paused = paused;
            }
        }
    }
    if (s->ready && l->focus_required) {
        if (!cp_audio_publish_prepared(e, i)) {
            lane_fault(e, i, CP_AUDIO_PREPARED_FAILED);
            return CP_AUDIO_SKIP_LANE;
        }
        focus = poll_focus(e, l, now);
    }
    if (s->ready && !s->started && !s->start_sent && focus == CP_AUDIO_FOCUS_GRANTED) {
        if (!s->driver_preparing) {
            s->driver_preparing = 1;
            s->deadline = now + WAI_DRIVER_PREPARE_MS;
            cp_log_printf("audio_driver stage=begin stream=%llu deadline_ms=%llu\n",
                          (unsigned long long)l->focus_id, (unsigned long long)s->deadline);
        }
        rc = send_lane(e, i, WAI_START, s->generation, NULL);
        if (rc < 0) {
            engine_fault(e, CP_AUDIO_START_SEND, now);
            return CP_AUDIO_HALT;
        }
        if (rc == 1) {
            s->start_sent = 1;
        }
    }
    if (now >= e->lane[i].report_at) {
        lane_state(i, l, s->generation, &s->stats, "tick");
        unsigned initial = e->lane[i].reports < CP_AUDIO_REPORT_INITIAL;
        e->lane[i].report_at = now + (initial ? CP_AUDIO_REPORT_MS : CP_AUDIO_REPORT_LATER_MS);
        e->lane[i].reports += initial;
    }
    return CP_AUDIO_ADVANCE;
}
void cp_audio_tick(const struct cp_audio_engine *e, uint64_t now) {
    if (wai_helper_poll(e->helper, now)) {
        engine_fault(e, CP_AUDIO_HELPER_REAP, now);
    }
    if (e->helper->stopping) {
        return;
    }
    if (e->helper->pid > 0 && (!receive_messages(e, now) || !heartbeat(e, now))) {
        return;
    }
    for (unsigned i = 0; i < e->lane_count; ++i) {
        const struct cp_audio_lane_state *s = &e->lane[i].state;
        if (s->closing || s->retiring_generation) {
            if (close_lane(e, i, now) == CP_AUDIO_HALT) {
                return;
            }
            continue;
        }
        if (s->active && run_lane(e, i, now) == CP_AUDIO_HALT) {
            return;
        }
    }
}
int cp_audio_close_releases(int media, int started, enum cp_audio_close_reason why) {
    return !media ||
           (why != CP_AUDIO_CLOSE_FOCUS_LOST && (!started || why != CP_AUDIO_CLOSE_TEARDOWN));
}
int cp_audio_lane_close(struct cp_audio_lane_state *s, const struct cp_audio_focus *focus,
                        unsigned role, uint64_t focus_id, enum cp_audio_close_reason why,
                        int helper_alive) {
    if (!s->active) {
        return 0;
    }
    if (focus && focus->cancel && cp_audio_close_releases(role == WAI_PCM_MEDIA, s->started, why)) {
        focus->cancel(focus->context, role, focus_id);
    }
    s->active = s->started = s->ready = s->start_sent = s->driver_preparing = 0;
    s->closing = s->configured && helper_alive;
    s->close_sent = 0;
    return 1;
}
