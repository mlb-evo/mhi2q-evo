/* Diagnostic AirPlay pairing/control/type130 endpoint. No media success claim.
 * One authenticated control connection owns event/data sockets and counters.
 * Receiver lifetime is independent of the Bluetooth bootstrap connection. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../session/command.h"
#include "../session/engine.h"
#include "../../common/async_log.h"
#include "receiver_internal.h"
#include "setup_policy.h"
#include "receiver.h"
#include "../vehicle_provider.h"
#include "../../common/iap2/iap2_identity.h"
#include "media.h"
#include "event.h"
#include "hmi_bridge.h"
#include "../airplay/clock.h"
#include "timing.h"
#include "../../common/carplay_video_config.h"
#include "../../common/airplay/stream.h"
#include <sys/stat.h>
#include "../airplay/pairing/pair_store.h"
#include "ports.h"
#include "lifetime.h"
#include "mdns.h"
#include "mfi_sap_child.h"
#include "iap2_tunnel_session.h"
#include "../coverart/carplay_coverart.h"
#include "../cluster/carplay_cluster.h"
#include "../../common/mfi/mfi_auth_job.h"
#include "../airplay/http.h"
#include "bluetooth_handoff_child.h"
#include "../airplay/control_records.h"
#include "../airplay/plist.h"
#include "../profile/info.h"
#include "../session/parameter.h"
#include "../profile/commands.h"
#include "feedback.h"
#include "../airplay/pairing/pair_setup.h"
#include "../airplay/pairing/pair_verify.h"
#include "iap2_tunnel_rx.h"
#include "../../common/iap2/iap2_tunnel_key.h"
#include "../../common/crypto/crypto_primitives.h"
#include "crypto_selftest.h"
#include "../../../third_party/monocypher/monocypher-ed25519.h"
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include "interface.h"
/* Local receiver policy; these durations are not protocol requirements. */
#define RX_BIND_TIMEOUT_MS 60000u
#define RX_TRANSPORT_IDLE_LOG_MS 5000u
#define RX_SAP_JOB_TICK_MS 50u
/* Native/startup polling period while waiting in select (local policy; the
 * former SI lease half-heartbeat, 125 ms). */
#define RX_NATIVE_TICK_MS 125u
#define RX_AUDIO_TICK_MS 10u
/* Local diagnostic bound, not a limit on protocol command names. */
#define RX_TCP_LOG_LIMIT 64u
static int handshake_permitted(const struct receiver *r);
static int receiver_stopping(const struct receiver *r) {
    return r->host->stopping(r->host->context);
}
static int nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0 &&
           fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0;
}
/* HID uses small event-channel writes; disable TCP packet coalescing. */
static int event_socket_setup(int fd) {
    const int enabled = 1;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled))) {
        cp_log_printf("event_socket_setup tcp_nodelay=0 errno=%d\n", errno);
        return 0;
    }
    cp_log_puts("event_socket_setup tcp_nodelay=1");
    return 1;
}
int receiver_listen_on(struct receiver *r, unsigned *port, int udp, unsigned requested) {
    struct sockaddr_in a;
    socklen_t n = sizeof(a);
    int fd = socket(AF_INET, udp ? SOCK_DGRAM : SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr = r->bind_address;
    a.sin_port = htons((uint16_t)requested);
    /* A fixed TCP port whose previous connection we closed stays in
     * TIME_WAIT; without SO_REUSEADDR the next stream's bind fails with
     * EADDRINUSE (car log 2026-12-04: type 103 after 102). A live listener on
     * the same address still conflicts. */
    int reuse = 1;
    if (!udp && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse))) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (!nonblock(fd) || bind(fd, (struct sockaddr *)&a, sizeof(a)) || (!udp && listen(fd, 2)) ||
        getsockname(fd, (struct sockaddr *)&a, &n)) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    *port = ntohs(a.sin_port);
    return fd;
}
static void close_fd(int *fd) {
    if (*fd >= 0) {
        close(*fd);
    }
    *fd = -1;
}
static void channel_clear(struct cp_channel *c) {
    close_fd(&c->fd);
    cp_channel_clear(c);
}
/* No packet bodies, credentials or peer identifiers in failure diagnostics. */
static int receiver_failure(const char *stage, const char *reason, unsigned line) {
    cp_log_printf("receiver_failure stage=%s reason=%s source_line=%u\n", stage, reason, line);
    return 0;
}
#define RX_FAIL(reason) receiver_failure(__func__, reason, __LINE__)

/* Retain only allowlisted names and numeric metadata, never arbitrary paths,
 * CSeq text, peer IDs, headers, bodies or cryptographic material. */
static const char *diagnostic_method(const struct ap_http_request *q) {
    static const char *const names[] = {"GET",           AP_HTTP_METHOD_POST, "SETUP",
                                        "RECORD",        "TEARDOWN",          "OPTIONS",
                                        "GET_PARAMETER", "SET_PARAMETER"};
    if (q->response) {
        return "reply";
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!strcmp(q->method, names[i])) {
            return names[i];
        }
    }
    return "other";
}
static const char *diagnostic_route(const struct ap_http_request *q) {
    static const char *const names[] = {"/info",       WC_PATH,        WFB_PATH,
                                        "/pair-setup", "/pair-verify", "/auth-setup"};
    if (q->response) {
        return "reply_status";
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!strcmp(q->path, names[i])) {
            return names[i];
        }
    }
    return !strncmp(q->path, "rtsp://", sizeof("rtsp://") - 1) ? "rtsp_session" : "other";
}
static void channel_history_add(struct cp_channel *c, const struct ap_http_request *q,
                                const char *kind, unsigned status, size_t body_bytes,
                                uint64_t write_end) {
    struct cp_channel_history *h = cp_channel_history_add(c, airplay_clock_now_ms());
    uint64_t sequence = 0;
    h->kind = kind;
    h->method = diagnostic_method(q);
    h->route = diagnostic_route(q);
    h->body_bytes = body_bytes;
    /* ap_http_parse validates a peer response's status token before this call. */
    h->status = q->response ? (unsigned)strtoul(q->path, NULL, 10) : status;
    h->write_end = write_end;
    h->cseq_valid = q->cseq[0] != 0;
    for (unsigned i = 0; q->cseq[i]; ++i) {
        if (q->cseq[i] < '0' || q->cseq[i] > '9') {
            h->cseq_valid = 0;
            break;
        }
        sequence = sequence * 10u + (unsigned)(q->cseq[i] - '0');
        if (sequence > UINT32_MAX) {
            h->cseq_valid = 0;
            break;
        }
    }
    h->cseq = h->cseq_valid ? (unsigned)sequence : 0;
}

static int response(struct cp_channel *c, const struct ap_http_request *q, unsigned status,
                    const char *type, const unsigned char *body, size_t n) {
    if (!cp_channel_reply(c, q, status, type, body, n)) {
        return RX_FAIL("validation_or_state");
    }
    /* Queue completion is not proof of delivery to the peer. No body/key data. */
    cp_log_printf("response_queued status=%u bytes=%lu encrypted=%u\n", status, (unsigned long)n,
                  c->encrypted);
    channel_history_add(c, q, "response_queued", status, n,
                        c->diagnostic.tx_bytes + c->tx_n - c->tx_at);
    return 1;
}
static uint64_t receiver_generation(const struct receiver *r) {
    return r->host->session->generation;
}
static int authorised(struct receiver *r) {
    unsigned char bytes[33];
    size_t n;
    /* Once the managed, protected Wi-Fi session is accepted, SI/manager own
     * that exact control session. A closed BT bootstrap cannot revoke it or
     * authorize a replacement connection. Network authentication stays live. */
    if (r->owner_session_started) {
        return !r->terminate && !cp_session_closing(&r->core.lifetime) && r->control.fd >= 0 &&
               r->control.encrypted && cp_phase_authenticated(r->core.lifetime.phase);
    }
    /* Until transfer, a stale token or dead BT owner is not authorization. */
    if (r->authorization_owner &&
        (r->authorization_owner <= 1 || kill(r->authorization_owner, 0))) {
        return 0;
    }
    return pair_store_read_file(r->gate, bytes, sizeof(bytes), &n) && n == 33 &&
           bytes[32] == '\n' && !memcmp(bytes, r->token, 32);
}
static int open_tunnel(void *opaque, const unsigned char nonce[12], const unsigned char aad[2],
                       const unsigned char *sealed, size_t n, unsigned char *plain) {
    struct receiver *r = opaque;
    return crypto_chacha20poly1305_open(r->data_key, nonce, aad, 2, sealed, n, plain);
}
static void network_iap_diagnostic(const struct receiver *r, const char *stage) {
    const struct wlan_iap2_tunnel_session *s = &r->app;
    const struct iap2_core *c = &s->core;
    cp_log_printf(
        "network_iap_link stage=%s mono_ms=%llu packets=%u flags=0x%02x peer_seq=%u peer_ack=%u "
        "tx_seq=%u rx_seq=%u waiting=%u wait_seq=%u wait_ms=%llu tx_bytes=%lu tx_kind=%u "
        "reply_id=0x%04x reply_offset=%u reply_size=%u signature_sent=%u event_pending=%u "
        "peer_version=%u peer_window=%u peer_length=%u peer_retransmit_ms=%u "
        "peer_acktime_ms=%u peer_retx=%u file_session_present=%u file_session=%u "
        "file_packets=%u file_bytes=%llu file_dropped=%u control_packets=%u\n",
        stage, (unsigned long long)s->now, c->received_packets, c->last_packet_flags,
        c->last_packet_sequence, c->last_packet_ack, c->tx_sequence, c->rx_sequence, c->waiting,
        c->waiting_sequence,
        (unsigned long long)(c->waiting && s->now >= s->wait_at ? s->now - s->wait_at : 0),
        (unsigned long)s->tx_n, s->tx_kind, c->reply_id, c->reply_offset, c->reply_size,
        c->signature_sent, r->core.events.transaction[CP_EVENT_TUNNEL].pending, c->version,
        c->peer_window, c->peer_length, c->peer_retransmit, c->peer_acktime, c->peer_retx,
        c->file_session_present, c->file_session, s->artwork_packets,
        (unsigned long long)s->artwork_bytes, s->artwork_dropped, c->control_packets);
}
static void receiver_vehicle_lease(struct receiver *r, uint64_t epoch, unsigned fields,
                                   uint64_t now) {
    if (r->provider) {
        dsicarplay_vehicle_warning_lease(r->provider, epoch, fields, now);
    }
}
static int receive_vehicle_state(void *opaque, struct cm_vehicle_measurements *measurements) {
    struct receiver *r = opaque;
    return r->provider && dsicarplay_vehicle_snapshot(r->provider, measurements, NULL);
}
int receiver_playback_allowed(struct receiver *r) {
    struct cm_vehicle_measurements state = {0};
    int valid = receive_vehicle_state(r, &state);
    carplay_cluster_playback_park(r->cluster, valid && state.park_valid && state.parked);
    return carplay_cluster_playback_allowed(r->cluster);
}
static int receive_now_playing_state(void *opaque, uint64_t epoch,
                                     const struct iap2_now_playing_state *state) {
    struct receiver *r = opaque;
    if (cp_session_closing(&r->core.lifetime) || !cp_phase_authenticated(r->core.lifetime.phase)) {
        return 0;
    }
    return r->provider && dsicarplay_now_playing_update(r->provider, epoch, state);
}
static void receive_route_guidance(void *opaque, unsigned id, const unsigned char *m, size_t n) {
    struct receiver *r = opaque;
    carplay_cluster_receive_route(r->cluster, id, m, n, airplay_clock_now_ms());
}
static size_t schedule_phone_command(void *context, uint64_t now, unsigned char *out, size_t cap) {
    struct receiver *r = context;
    return carplay_cluster_phone_command(r->cluster, now,
                                         cp_phase_authenticated(r->core.lifetime.phase) &&
                                             !cp_session_closing(&r->core.lifetime),
                                         out, cap);
}
static void receive_phone_lists(void *opaque, const unsigned char *p, size_t n) {
    struct receiver *r = opaque;
    carplay_cluster_receive_lists(r->cluster, p, n);
}

static int receive_phone_state(void *opaque, uint64_t epoch, const struct iap2_phone_state *state,
                               enum iap2_phone_family family) {
    struct receiver *r = opaque;
    if (cp_session_closing(&r->core.lifetime) || !cp_phase_authenticated(r->core.lifetime.phase)) {
        return 0;
    }
    carplay_cluster_update_phone(r->cluster, state);
    return r->provider && dsicarplay_phone_update(r->provider, epoch, state, family);
}
static int receive_iap(void *opaque, const unsigned char *p, size_t n) {
    struct receiver *r = opaque;
    r->received_iap++;
    if (n > IAP2_CORE_FRAME) {
        return RX_FAIL("validation_or_state");
    }
    unsigned before = r->app.messages;
    int ok = wlan_iap2_tunnel_feed(&r->app, p, n, airplay_clock_now_ms());
    network_iap_diagnostic(r, "receive");
    if (r->app.messages != before) {
        cp_log_printf("network_iap_csm count=%u last_id=0x%04x\n", r->app.messages,
                      r->app.last_message);
    }
    if (!ok) {
        cp_log_printf("network_iap_error=%u name=%s\n", wlan_iap2_tunnel_error_code(&r->app),
                      wlan_iap2_tunnel_failure_name(&r->app));
    }
    return ok;
}
/* IDs remain reserved after lane teardown, until the verified key epoch ends. */
static void startup_service_close(struct receiver *r) {
    unsigned configured = r->native.configured;
    if (r->provider) {
        cm_native_session_end(&r->native);
    }
    if (configured) {
        cp_log_printf(
            "wireless_startup stage=service_gate_closed mono_ms=%llu si_generation=%llu\n",
            (unsigned long long)airplay_clock_now_ms(), (unsigned long long)receiver_generation(r));
    }
}
static void sap_cancel(struct receiver *r, const char *reason) {
    if (r->sap_pending) {
        cp_log_printf("network_sap stage=cancel mono_ms=%llu generation=%llu control_epoch=%llu "
                      "reason=%s duration_ms=%llu\n",
                      (unsigned long long)airplay_clock_now_ms(),
                      (unsigned long long)r->sap_si_generation,
                      (unsigned long long)r->sap_control_epoch, reason,
                      (unsigned long long)(airplay_clock_now_ms() - r->sap_job.start_ms));
        r->sap_pending = 0;
        memset(&r->sap_request, 0, sizeof(r->sap_request));
    }
    mfi_sap_job_cancel(&r->sap_job);
}
static void settings_close(void *owner) {
    struct receiver *r = owner;
    close_fd(&r->settings_listener);
    close_fd(&r->settings_fd);
    ap_video_settings_clear(&r->settings);
    crypto_wipe(r->settings_tx, sizeof(r->settings_tx));
    r->settings_tx_used = r->settings_tx_sent = r->settings_port = 0;
    r->core.settings.opened = 0;
}
static int settings_output(void *owner, const unsigned char *p, size_t n) {
    struct receiver *r = owner;
    return cp_io_append(r->settings_tx, sizeof(r->settings_tx), &r->settings_tx_used,
                        &r->settings_tx_sent, p, n);
}
static unsigned settings_open(void *owner, const struct ap_setup_descriptor *d,
                              struct setup_stream *stream) {
    struct receiver *r = owner;
    unsigned char read[AP_RECORD_KEY_BYTES], write[AP_RECORD_KEY_BYTES];
    if (!d->dictionary_valid || !d->type.integer || !d->seed.integer ||
        (d->id.present && !d->id.integer) ||
        (d->wants_dedicated_socket.present && !d->wants_dedicated_socket.valid)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    stream->type = RX_STREAM_DATA;
    stream->seed = d->seed.value;
    stream->id = d->id.value;
    stream->connection_id_present = d->id.present;
    unsigned status = receiver_reserve_setup_id(r, stream);
    if (status != AP_HTTP_RESPONSE_OK) {
        return status;
    }
    int ok = iap2_tunnel_derive_read_key(r->verify.shared, stream->seed, crypto_hmac_sha512, NULL,
                                         read) &&
             iap2_tunnel_derive_write_key(r->verify.shared, stream->seed, crypto_hmac_sha512, NULL,
                                          write);
    if (ok) {
        ap_video_settings_init(&r->settings, read, write);
    }
    crypto_wipe(read, sizeof(read));
    crypto_wipe(write, sizeof(write));
    if (!ok) {
        goto failed;
    }
    r->settings_listener =
        receiver_listen_on(r, &r->settings_port, 0, WCP_BIND_PORT(WCP_SETTINGS_PORT));
    if (r->settings_listener < 0) {
        goto failed;
    }
    stream->data_port = r->settings_port;
    return AP_HTTP_RESPONSE_OK;
failed:
    settings_close(r);
    return AP_HTTP_RESPONSE_UNAVAILABLE;
}
static void session_release(struct receiver *r, unsigned keep) {
    receiver_vehicle_lease(r, r->app.phone_epoch, 0, 0);
    sap_cancel(r, "session_end");
    if (!keep) {
        startup_service_close(r);
    }
    wlan_hmi_close(r);
    wireless_audio_close(r, RX_AUDIO_MAIN, CP_AUDIO_CLOSE_OTHER, "control_session_end");
    wireless_audio_close(r, RX_AUDIO_ALT, CP_AUDIO_CLOSE_OTHER, "control_session_end");
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_OTHER, "control_session_end");
    wireless_audio_service_stop(r);
    wireless_video_close(r);
    if (r->data_opened) {
        cp_log_printf(
            "network_iap_end identified=%u authenticated=%u subscriptions=%u ready=%u error=%u "
            "partial=%lu\n",
            r->app.core.identify_accepted, r->app.core.auth_success, r->app.scheduler.subscriptions,
            r->app.ready, wlan_iap2_tunnel_error_code(&r->app),
            (unsigned long)(r->app.core.used + r->app.core.csm_used));
    }
    if (r->mfi_active) {
        mfi_auth_job_cancel(&r->mfi_job);
    }
    carplay_coverart_reset(r->coverart);
    r->playback_pending = 0;
    carplay_cluster_playback_close(r->cluster, 0);
    if (r->data_opened) {
        carplay_cluster_reset(r->cluster, "disconnect");
    }
    wlan_iap2_tunnel_clear(&r->app);
    r->app_status = 0;
    bt_handoff_child_release(&r->handoff_child, airplay_clock_now_ms());
    channel_clear(&r->control);
    channel_clear(&r->event);
    close_fd(&r->event_listener);
    settings_close(r);
    close_fd(&r->data_listener);
    close_fd(&r->data_fd);
    close_fd(&r->timing_fd);
    memset(&r->feedback_clock, 0, sizeof(r->feedback_clock));
    r->timing_request_at = r->timing_peer_port = 0;
    pair_setup_clear(&r->setup);
    pair_verify_clear(&r->verify);
    iap2_tunnel_clear(&r->tunnel);
    crypto_wipe(r->data_key, 32);
    /* The next control connection starts over; session_close decides whether
     * the attempt continues (only before the session SETUP). */
    cp_session_release(&r->core, CP_PHASE_DISCONNECT);
    r->event_port = r->data_port = r->timing_port = 0;
    r->peer_address.s_addr = 0;
    memset(r->audio, 0, sizeof(r->audio));
    r->control_progress_ms = 0;
    r->transport_idle_report_ms = 0;
    r->event_rx_bytes = 0;
    r->data_opened = 0;
    r->sap_attempted = 0;
    r->main_buffered = 0;
    cp_buffered_reset(&r->buffered);
    r->net_sent = 0;
    r->handoff_requested = 0;
}
static void session_close(struct receiver *r) {
    /* Pair-setup and pair-verify may use separate control connections. Keep
     * the same admitted attempt until an actual session SETUP/teardown, or
     * until the owning manager/authorization goes away. */
    unsigned keep = !cp_phase_in_session(r->core.lifetime.phase) && !r->owner_session_started &&
                    !cp_session_closing(&r->core.lifetime) && !r->terminate &&
                    !receiver_stopping(r) && authorised(r);
    if (!keep) {
        r->terminate = 1;
    }
    session_release(r, keep);
}
static int service_failed(struct receiver *r, const char *reason) {
    cp_log_printf("wireless_startup stage=attempt_failed mono_ms=%llu si_generation=%llu "
                  "reason=%s started=%u record_delivered_at=%llu network_identified=%u "
                  "network_authenticated=%u\n",
                  (unsigned long long)airplay_clock_now_ms(),
                  (unsigned long long)receiver_generation(r), reason, r->owner_session_started,
                  (unsigned long long)r->core.record.delivered_at, r->app.core.identify_accepted,
                  r->app.core.auth_success);
    r->terminate = 1;
    return 0;
}
static int native_manager_tick(struct receiver *r) {
    if (cp_session_closing(&r->core.lifetime) || r->terminate) {
        return 1;
    }
    if (!authorised(r)) {
        return service_failed(r, "managed_authorization_lost");
    }
    /* Stock DIO reports STARTED at AirPlay session start (RECORD), before
     * type130 bootstrap. Delivery in budget remains valid if the event loop
     * next runs after the deadline; a late delivery must not cancel startup
     * failure. */
    if (!r->owner_session_started && handshake_permitted(r) && r->control.fd >= 0 &&
        r->control.encrypted && r->core.record.delivered && r->core.record.delivered_at &&
        cp_phase_in_session(r->core.lifetime.phase) && r->event.fd >= 0 && r->event.encrypted &&
        !wlan_iap2_tunnel_error_code(&r->app) &&
        (!r->native.start_deadline || r->core.record.delivered_at <= r->native.start_deadline)) {
        if (!r->host->session->event(r->host->session->context, WR_SESSION_STARTED)) {
            return service_failed(r, "managed_started_rejected");
        }
        r->owner_session_started = 1;
        cm_native_session_started(&r->native);
        cp_log_printf("wireless_startup stage=wifi_ownership_transferred mono_ms=%llu "
                      "si_generation=%llu record_delivered_at=%llu network_identified=%u "
                      "network_authenticated=%u\n",
                      (unsigned long long)airplay_clock_now_ms(),
                      (unsigned long long)receiver_generation(r),
                      (unsigned long long)r->core.record.delivered_at,
                      r->app.core.identify_accepted, r->app.core.auth_success);
    }
    return 1;
}
int receiver_video_ipc_progress(void *context) {
    struct receiver *r = context;
    if (receiver_stopping(r) || r->terminate || cp_session_closing(&r->core.lifetime)) {
        return 0;
    }
    uint64_t now = airplay_clock_now_ms();
    wireless_video_close_tick(r, now);
    return 1;
}
static int reply_plist(struct receiver *r, const struct ap_http_request *q, int root) {
    size_t n;
    if (root < 0 || !bp_finish(&r->writer, (unsigned)root, &n)) {
        return RX_FAIL("validation_or_state");
    }
    return response(&r->control, q, 200, "application/x-apple-binary-plist", r->writer.bytes, n);
}
static void close_data(void *owner, uint64_t type);
int receiver_reserve_setup_id(struct receiver *r, const struct setup_stream *stream) {
    uint64_t epoch = stream->type == RX_STREAM_DATA ? stream->seed : stream->id;
    if (cp_stream_ids_used(&r->core.ids, epoch)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    /* A key sent to another process or exposed by a listener must never restart
     * its nonce counter, including after a failed setup. */
    return cp_stream_ids_reserve(&r->core.ids, epoch) ? AP_HTTP_RESPONSE_OK
                                                      : AP_HTTP_RESPONSE_UNAVAILABLE;
}
static void session_feature_diagnostic(const char *stage, const char *field,
                                       const struct bp_view *v, unsigned array, unsigned count) {
    static const char *known[] = {"iAPChannel", "altScreen", "viewAreas",
                                  WI_SESSION_FEATURE_MAIN_BUFFERED, AP_PLAYBACK_FEATURE};
    unsigned present[sizeof(known) / sizeof(known[0])] = {0};
    unsigned i, j, obj, unknown = 0, invalid = 0;
    const unsigned char *text;
    size_t size;
    for (i = 0; i < count; i++) {
        if (!bp_array_at(v, array, i, &obj) || !bp_bytes(v, obj, BP_ASCII_STRING, &text, &size)) {
            invalid++;
            continue;
        }
        for (j = 0; j < sizeof(known) / sizeof(known[0]); j++) {
            if (size == strlen(known[j]) && !memcmp(text, known[j], size)) {
                present[j]++;
                break;
            }
        }
        if (j == sizeof(known) / sizeof(known[0])) {
            unknown++;
        }
    }
    for (j = 0; j < sizeof(known) / sizeof(known[0]); j++) {
        cp_log_printf("session_feature stage=%s field=%s name=%s count=%u\n", stage, field,
                      known[j], present[j]);
    }
    cp_log_printf("session_feature_other stage=%s field=%s unknown=%u invalid=%u\n", stage, field,
                  unknown, invalid);
}
static int feature_offered(const struct bp_view *v, const char *name) {
    unsigned array, count, obj;
    const unsigned char *text;
    size_t size;
    if (!bp_dict(v, v->root, "features", &array) || !bp_array_count(v, array, &count)) {
        return 0;
    }
    for (unsigned i = 0; i < count; i++) {
        if (bp_array_at(v, array, i, &obj) && bp_bytes(v, obj, BP_ASCII_STRING, &text, &size) &&
            size == strlen(name) && !memcmp(text, name, size)) {
            return 1;
        }
    }
    return 0;
}
/* Log allowlisted structure only: never dump a peer plist or arbitrary values. */
static void session_plist_diagnostic(const char *stage, const struct bp_view *v) {
    static const char *arrays[] = {"streams", "requestedFeatures", "enabledFeatures"};
    static const char *numbers[] = {"features", "reason", "error", "status"};
    unsigned count, obj, i;
    uint64_t value;
    if (bp_dict_count(v, v->root, &count)) {
        cp_log_printf("session_plist stage=%s dictionary=1 fields=%u\n", stage, count);
    } else {
        cp_log_printf("session_plist stage=%s dictionary=0\n", stage);
    }
    for (i = 0; i < sizeof(arrays) / sizeof(arrays[0]); i++) {
        int present = bp_dict(v, v->root, arrays[i], &obj);
        int valid = present && bp_array_count(v, obj, &count);
        cp_log_printf("session_array stage=%s field=%s present=%d valid=%d count=%u\n", stage,
                      arrays[i], present, valid, valid ? count : 0);
        if (valid && strcmp(arrays[i], "streams")) {
            session_feature_diagnostic(stage, arrays[i], v, obj, count);
        }
    }
    /* Numeric fields are metadata, not interpreted error semantics. */
    for (i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        int present = bp_dict(v, v->root, numbers[i], &obj);
        int valid = present && bp_uint(v, obj, &value);
        cp_log_printf("session_number stage=%s field=%s present=%d uint=%d value=%llu\n", stage,
                      numbers[i], present, valid, (unsigned long long)(valid ? value : 0));
    }
}
static void session_transport_diagnostic(const struct receiver *r, const char *stage) {
    cp_log_printf("session_transport stage=%s mono_ms=%llu since_record_ms=%llu event_connected=%d "
                  "event_rx_bytes=%llu event_tx_bytes=%llu event_tx_pending=%lu event_responses=%u "
                  "iap_pending=%u iap_deliveries=%u data_opened=%u media_requested=%u\n",
                  stage, (unsigned long long)airplay_clock_now_ms(),
                  (unsigned long long)(r->core.record.accepted
                                           ? airplay_clock_now_ms() - r->core.record.queued_at
                                           : 0),
                  r->event.fd >= 0, (unsigned long long)r->event_rx_bytes,
                  (unsigned long long)r->core.events.written,
                  (unsigned long)(r->event.tx_n - r->event.tx_at), r->event_response,
                  r->core.events.transaction[CP_EVENT_TUNNEL].pending, r->received_iap,
                  r->data_opened, r->media_requested);
}
static uint64_t diagnostic_age(uint64_t now, uint64_t at) {
    return at && now >= at ? now - at : 0;
}
/* Silence is an observation, not proof of failure: static video and paused
 * audio are valid. Never read SO_ERROR here (it consumes socket error state). */
static void transport_idle_diagnostic(struct receiver *r) {
    uint64_t now = airplay_clock_now_ms();
    uint64_t control_at = r->control.diagnostic.last_rx_ms;
    uint64_t event_at = r->event.diagnostic.last_rx_ms;
    if (!r->core.record.accepted || cp_session_closing(&r->core.lifetime) || r->control.fd < 0 ||
        r->event.fd < 0) {
        return;
    }
    if (!control_at) {
        control_at = r->core.record.queued_at;
    }
    if (!event_at) {
        event_at = r->core.record.queued_at;
    }
    if (diagnostic_age(now, control_at) < RX_TRANSPORT_IDLE_LOG_MS ||
        diagnostic_age(now, event_at) < RX_TRANSPORT_IDLE_LOG_MS) {
        if (r->transport_idle_report_ms) {
            cp_log_printf("transport_idle state=read_resumed mono_ms=%llu epoch=%llu\n",
                          (unsigned long long)now, (unsigned long long)r->control_epoch);
        }
        r->transport_idle_report_ms = 0;
        return;
    }
    if (r->transport_idle_report_ms &&
        diagnostic_age(now, r->transport_idle_report_ms) < RX_TRANSPORT_IDLE_LOG_MS) {
        return;
    }
    r->transport_idle_report_ms = now;
    for (unsigned lane = 0; lane < 2; ++lane) {
        const struct cp_channel *c = lane ? &r->event : &r->control;
        cp_log_printf("transport_idle state=no_recent_read mono_ms=%llu epoch=%llu channel=%s "
                      "rx_seen=%u rx_age_ms=%llu rx_bytes=%llu tx_bytes=%llu "
                      "plaintext_pending=%lu sealed_pending=%lu tx_pending=%lu "
                      "action=observe\n",
                      (unsigned long long)now, (unsigned long long)r->control_epoch,
                      lane ? "event" : "control", c->diagnostic.last_rx_ms != 0,
                      (unsigned long long)diagnostic_age(now, lane ? event_at : control_at),
                      (unsigned long long)c->diagnostic.rx_bytes,
                      (unsigned long long)c->diagnostic.tx_bytes, (unsigned long)c->input_n,
                      (unsigned long)c->sealed_n, (unsigned long)(c->tx_n - c->tx_at));
    }
}
static void connection_failure_diagnostic(const struct receiver *r, const char *stage) {
    uint64_t now = airplay_clock_now_ms();
    session_transport_diagnostic(r, stage);
    cp_log_printf(
        "connection_failure stage=%s epoch=%llu verified=%u setup=%u record=%u "
        "record_written=%u closing=%u control_idle_ms=%llu si_ready=%u "
        "si_generation=%llu sap_pending=%u mfi_active=%u audio_setup_pending=%u "
        "mode_pending=%u video_command_pending=%u iap_ready=%u iap_bootstrap=%u "
        "iap_error=%u iap_messages=%u\n",
        stage, (unsigned long long)r->control_epoch, cp_phase_authenticated(r->core.lifetime.phase),
        cp_phase_in_session(r->core.lifetime.phase), r->core.record.accepted,
        r->core.record.delivered, cp_session_closing(&r->core.lifetime),
        (unsigned long long)diagnostic_age(now, r->control_progress_ms), r->native.configured,
        (unsigned long long)receiver_generation(r), r->sap_pending, r->mfi_active,
        r->core.setup.active, r->core.events.transaction[CP_EVENT_COMMAND].pending,
        r->core.events.transaction[CP_EVENT_VIDEO].pending, r->app.ready, r->app.bootstrap_complete,
        wlan_iap2_tunnel_error_code(&r->app), r->app.messages);
    for (unsigned lane = 0; lane < 2; ++lane) {
        const struct cp_channel *c = lane ? &r->event : &r->control;
        const char *name = lane ? "event" : "control";
        int socket_error = 0, query_error = 0;
        socklen_t length = sizeof(socket_error);
        if (c->fd >= 0 && getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &socket_error, &length)) {
            query_error = errno;
        }
        cp_log_printf("connection_channel channel=%s open=%u encrypted=%u failure=%s "
                      "io_errno=%d so_error=%d so_error_query_errno=%d rx_bytes=%llu "
                      "tx_bytes=%llu rx_seen=%u rx_age_ms=%llu tx_seen=%u tx_age_ms=%llu "
                      "read_retries=%llu write_retries=%llu plaintext_pending=%lu "
                      "sealed_pending=%lu tx_pending=%lu tx_peak=%lu cipher_failed=%u "
                      "rx_records=%llu tx_records=%llu\n",
                      name, c->fd >= 0, c->encrypted,
                      c->diagnostic.failure ? c->diagnostic.failure : "none",
                      c->diagnostic.io_error, socket_error, query_error,
                      (unsigned long long)c->diagnostic.rx_bytes,
                      (unsigned long long)c->diagnostic.tx_bytes, c->diagnostic.last_rx_ms != 0,
                      (unsigned long long)diagnostic_age(now, c->diagnostic.last_rx_ms),
                      c->diagnostic.last_tx_ms != 0,
                      (unsigned long long)diagnostic_age(now, c->diagnostic.last_tx_ms),
                      (unsigned long long)c->diagnostic.read_retries,
                      (unsigned long long)c->diagnostic.write_retries, (unsigned long)c->input_n,
                      (unsigned long)c->sealed_n, (unsigned long)(c->tx_n - c->tx_at),
                      (unsigned long)c->diagnostic.tx_peak, c->cipher.failed,
                      (unsigned long long)c->cipher.rx, (unsigned long long)c->cipher.tx);
        for (unsigned i = 0; i < c->diagnostic.count; ++i) {
            unsigned index = (c->diagnostic.next + CP_CHANNEL_HISTORY - c->diagnostic.count + i) %
                             CP_CHANNEL_HISTORY;
            const struct cp_channel_history *h = &c->diagnostic.recent[index];
            cp_log_printf("connection_recent channel=%s index=%u age_ms=%llu kind=%s method=%s "
                          "route=%s cseq_valid=%u cseq=%u status=%u body_bytes=%lu "
                          "socket_written=%u\n",
                          name, i, (unsigned long long)diagnostic_age(now, h->at_ms), h->kind,
                          h->method, h->route, h->cseq_valid, h->cseq, h->status,
                          (unsigned long)h->body_bytes,
                          h->write_end && c->diagnostic.tx_bytes >= h->write_end);
        }
    }
    for (unsigned i = 0; i < RX_AUDIO_COUNT; ++i) {
        const struct cp_audio_lane *a = &r->audio[i];
        cp_log_printf("connection_audio slot=%u active=%u type=%u helper_present=%u "
                      "helper_ready=%u hmi_ready=%u authenticated=%llu auth_failures=%llu "
                      "replays=%llu compressed_queued=%u decoded_samples=%llu driver_bytes=%llu "
                      "queue_drops=%llu session_error=%u\n",
                      i, a->state.active, (unsigned)a->type, r->audio_service.pid > 0,
                      a->state.ready, a->state.started,
                      (unsigned long long)a->state.stats.authenticated,
                      (unsigned long long)a->state.stats.auth_failures,
                      (unsigned long long)a->state.stats.replays, a->state.stats.queued,
                      (unsigned long long)a->state.stats.decoded_samples,
                      (unsigned long long)a->state.stats.driver_bytes,
                      (unsigned long long)a->state.stats.queue_drops, a->state.stats.error);
    }
    for (unsigned i = 0; i < RX_SCREEN_COUNT; ++i) {
        cp_log_printf("connection_video slot=%u enabled=%u opened=%u owner_connected=%u\n", i,
                      r->screens[i].video_enabled, r->core.screen[i].opened,
                      r->core.screen[i].owner >= 0);
    }
}
static void info_diagnostic(const struct receiver *r) {
    static const char *arrays[] = {"displays", "audioFormats", "audioLatencies", "hidDevices"};
    struct bp_view v;
    unsigned i, obj, count;
    uint64_t value;
    if (!bp_open(&v, r->info, r->info_n)) {
        return;
    }
    if (bp_dict(&v, v.root, "features", &obj) && bp_uint(&v, obj, &value)) {
        cp_log_printf("info_profile features=%llu\n", (unsigned long long)value);
    }
    for (i = 0; i < sizeof(arrays) / sizeof(arrays[0]); i++) {
        int valid = bp_dict(&v, v.root, arrays[i], &obj) && bp_array_count(&v, obj, &count);
        cp_log_printf("info_array field=%s valid=%d count=%u\n", arrays[i], valid,
                      valid ? count : 0);
    }
}
static int setup_data(struct receiver *r, const struct ap_setup_descriptor *d,
                      struct setup_stream *stream) {
    unsigned i;
    const unsigned char *uuid;
    size_t n;
    int status;
    if (r->data_opened) {
        return AP_HTTP_RESPONSE_INVALID_STATE;
    }
    uuid = d->client_uuid;
    n = d->client_uuid_size;
    if (!d->client_uuid_valid || n != sizeof(RX_DATA_CLIENT_TYPE_UUID) - 1) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    for (i = 0; i < sizeof(RX_DATA_CLIENT_TYPE_UUID) - 1; i++) {
        if (toupper(uuid[i]) != RX_DATA_CLIENT_TYPE_UUID[i]) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
    }
    if (!d->seed.valid) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    stream->seed = d->seed.value;
    stream->connection_id_present = d->id.present;
    if (stream->connection_id_present && !d->id.valid) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    stream->id = d->id.value;
    status = receiver_reserve_setup_id(r, stream);
    if (status != AP_HTTP_RESPONSE_OK) {
        return status;
    }
    if (!iap2_tunnel_derive_read_key(r->verify.shared, stream->seed, crypto_hmac_sha512, NULL,
                                     r->data_key) ||
        !iap2_tunnel_init(&r->tunnel, open_tunnel, receive_iap, r)) {
        goto resource_failure;
    }
    if (!pair_store_read_file(r->iap_identity_path, r->iap_identity, sizeof(r->iap_identity),
                              &r->iap_identity_n)) {
        goto resource_failure;
    }
    struct cm_vehicle_identity vehicle_identity = {0};
    if (r->provider && dsicarplay_vehicle_snapshot(r->provider, NULL, &vehicle_identity) &&
        vehicle_identity.engine_valid) {
        unsigned char extended[sizeof(r->iap_identity)];
        size_t n =
            iap2_identity_add_vehicle(r->iap_identity, r->iap_identity_n, vehicle_identity.engine,
                                      CM_VEHICLE_STATUS_SUPPORTED, extended, sizeof(extended));
        if (!n) {
            goto resource_failure;
        }
        memcpy(r->iap_identity, extended, n);
        r->iap_identity_n = n;
    } else {
        cp_log_puts("network_iap_vehicle stage=identity status=omitted reason=engine_unavailable");
    }
    if (!wlan_iap2_tunnel_init(&r->app, r->iap_identity, r->iap_identity_n,
                               airplay_clock_now_ms())) {
        goto resource_failure;
    }
    r->app.artwork_data = carplay_coverart_data;
    r->app.artwork_context = r->coverart;
    r->app.artwork_reply = carplay_coverart_reply;
    r->app.phone_epoch = r->provider ? dsicarplay_phone_begin(r->provider) : 0;
    receiver_vehicle_lease(r, r->app.phone_epoch, 0, 0);
    r->app.vehicle_read = receive_vehicle_state;
    r->app.vehicle_context = r;
    carplay_coverart_begin(r->coverart, r->app.phone_epoch);
    r->app.phone_update = receive_phone_state;
    r->app.phone_context = r;
    r->app.now_playing_update = receive_now_playing_state;
    r->app.now_playing_context = r;
    r->app.route_guidance_update = receive_route_guidance;
    r->app.route_guidance_context = r;
    r->app.phone_lists_update = receive_phone_lists;
    r->app.phone_lists_context = r;
    r->app.phone_command = schedule_phone_command;
    r->app.phone_command_context = r;
    carplay_cluster_begin(r->cluster);
    if (r->iap_endpoint.ssid.data) {
        r->iap_endpoint.port = r->port;
        if (!wlan_iap2_tunnel_set_endpoint(&r->app, &r->iap_endpoint)) {
            goto resource_failure;
        }
    }
    r->data_listener = receiver_listen_on(r, &r->data_port, 0, WCP_BIND_PORT(WCP_DATA_PORT));
    if (r->data_listener < 0) {
        goto resource_failure;
    }
    stream->data_port = r->data_port;
    r->data_opened = 1;
    return AP_HTTP_RESPONSE_OK;
resource_failure:
    cp_log_printf("data_resource_failure errno=%d\n", errno);
    close_data(r, stream->type);
    return AP_HTTP_RESPONSE_UNAVAILABLE;
}
/* The type-130 data stream is the receiver's own (the OTHER stream). */
static void close_data(void *owner, uint64_t type) {
    struct receiver *r = owner;
    if (type != RX_STREAM_DATA) {
        return;
    }
    close_fd(&r->data_listener);
    wlan_iap2_tunnel_clear(&r->app);
    iap2_tunnel_clear(&r->tunnel);
    crypto_wipe(r->data_key, sizeof(r->data_key));
    r->data_opened = r->data_port = 0;
}
static void report_setup_stream(const struct setup_stream *stream) {
    switch (stream->type) {
    case RX_STREAM_MAIN_HIGH_AUDIO:
        cp_log_printf("audio_setup_prepared type=%u format=%llu dataPort=%u controlPort=%u "
                      "readiness=pending\n",
                      (unsigned)stream->type, (unsigned long long)stream->format, stream->data_port,
                      stream->control_port);
        break;
    case RX_STREAM_MAIN_AUDIO:
    case RX_STREAM_ALT_AUDIO:
        cp_log_printf(
            "audio_setup_accepted type=%u format=%llu direction=output audio_sink=discard "
            "listener=ready dataPort=%u controlPort=%u playback=unconfirmed\n",
            (unsigned)stream->type, (unsigned long long)stream->format, stream->data_port,
            stream->control_port);
        break;
    case RX_STREAM_SCREEN_MAIN:
    case RX_STREAM_SCREEN_CLUSTER:
        cp_log_printf("video_listener=ready mode=service_owned type=%lu\n",
                      (unsigned long)stream->type);
        break;
    case RX_STREAM_DATA:
        cp_log_puts("type130_listener=ready");
        break;
    }
}

static int setup_session(struct receiver *r, const struct ap_http_request *q,
                         const struct bp_view *v) {
    unsigned obj, count, keys[3], values[3], items[5];
    session_plist_diagnostic("setup", v);
    {
        uint64_t mask;
        if (bp_dict(v, v->root, "features", &obj) && bp_uint(v, obj, &mask)) {
            cp_log_printf("setup_peer_features=%llu\n", (unsigned long long)mask);
        } else {
            cp_log_puts("setup_peer_features=absent_or_noninteger");
        }
        /* Metadata only: never log ekey/eiv, device identity or auth material. */
        cp_log_printf(
            "setup_peer_options timingPort=%d keepAliveLowPower=%d updateSessionRequest=%d\n",
            bp_dict(v, v->root, "timingPort", &obj), bp_dict(v, v->root, "keepAliveLowPower", &obj),
            bp_dict(v, v->root, "updateSessionRequest", &obj));
    }
    r->event_listener = receiver_listen_on(r, &r->event_port, 0, WCP_BIND_PORT(WCP_EVENT_PORT));
    r->timing_fd = receiver_listen_on(r, &r->timing_port, 1, WCP_BIND_PORT(WCP_TIMING_PORT));
    if (r->event_listener < 0 || r->timing_fd < 0) {
        return RX_FAIL("validation_or_state");
    }
    keys[0] = (unsigned)bp_text(&r->writer, "eventPort");
    values[0] = (unsigned)bp_int(&r->writer, r->event_port);
    keys[1] = (unsigned)bp_text(&r->writer, "timingPort");
    values[1] = (unsigned)bp_int(&r->writer, r->timing_port);
    items[0] = (unsigned)bp_text(&r->writer, "iAPChannel");
    count = 1;
    if (r->screens[RX_SCREEN_CLUSTER].video_enabled) {
        items[count++] = (unsigned)bp_text(&r->writer, "altScreen");
    }
    r->core.view_areas = r->screens[RX_SCREEN_CLUSTER].video_enabled &&
                         feature_offered(v, "viewAreas") && wireless_video_has_view_areas(r);
    if (r->core.view_areas) {
        items[count++] = (unsigned)bp_text(&r->writer, "viewAreas");
    }
    r->main_buffered = feature_offered(v, WI_SESSION_FEATURE_MAIN_BUFFERED);
    if (r->main_buffered) {
        items[count++] = (unsigned)bp_text(&r->writer, WI_SESSION_FEATURE_MAIN_BUFFERED);
    }
    /* Echoed only when proposed (an unproposed echo fails activation). */
    r->core.playback.negotiated = feature_offered(v, AP_PLAYBACK_FEATURE);
    if (r->core.playback.negotiated) {
        items[count++] = (unsigned)bp_text(&r->writer, AP_PLAYBACK_FEATURE);
    }
    cp_log_printf("setup_enabled_features=iAPChannel%s%s%s%s\n",
                  r->screens[RX_SCREEN_CLUSTER].video_enabled ? ",altScreen" : "",
                  r->core.view_areas ? ",viewAreas" : "",
                  feature_offered(v, WI_SESSION_FEATURE_MAIN_BUFFERED) ? ",mainBuffered" : "",
                  r->core.playback.negotiated ? ",videoPlayback" : "");
    values[2] = (unsigned)bp_array(&r->writer, items, count);
    keys[2] = (unsigned)bp_text(&r->writer, "enabledFeatures");
    if (!wlan_timing_init(r)) {
        return RX_FAIL("feedback_clock_init");
    }
    if (bp_dict(v, v->root, "timingPort", &obj)) {
        uint64_t peer_port;
        if (bp_uint(v, obj, &peer_port) && peer_port > 0 && peer_port <= UINT16_MAX) {
            r->timing_peer_port = (unsigned)peer_port;
        }
    }
    if (!reply_plist(r, q, bp_object(&r->writer, keys, values, 3))) {
        return RX_FAIL("setup_session_reply");
    }
    if (!cp_phase_advance(&r->core.lifetime.phase, CP_PHASE_SETUP)) {
        return RX_FAIL("request_phase");
    }
    cp_log_puts("setup_session=accepted");
    return 1;
}

/* The request being handled: the engine port context. */
struct wlan_request {
    struct receiver *receiver;
    struct cp_channel *channel;
    const struct ap_http_request *request;
    const struct cp_session_port *port;
};
static void setup_completed(void *owner, unsigned status, unsigned streams) {
    const struct receiver *r = owner;
    cp_log_printf("audio_setup_completion status=%d streams=%u service_present=%u\n", (int)status,
                  streams, r->audio_service.pid > 0);
}
static void stream_accepted(void *context, const struct setup_stream *stream) {
    (void)context;
    if (stream->type == RX_STREAM_DATA) {
        cp_log_printf("type130_setup_response streamID=%u dataPort=%u "
                      "streamConnectionID_present=%u streamConnectionID=%llu\n",
                      RX_DATA_STREAM_ID, stream->data_port, stream->connection_id_present,
                      (unsigned long long)stream->id);
    }
    report_setup_stream(stream);
}
static struct cp_setup_result stream_open(void *context, const struct ap_setup_descriptor *d,
                                          struct setup_stream *stream) {
    struct receiver *r = ((const struct wlan_request *)context)->receiver;
    int status;
    if (!d->type.valid) {
        return (struct cp_setup_result){CP_SETUP_ERROR, AP_HTTP_RESPONSE_BAD_REQUEST};
    }
    cp_log_printf("setup_stream_type=%lu\n", (unsigned long)stream->type);
    if (stream->type != RX_STREAM_DATA) {
        r->media_requested = 1;
    }
    /* Keep the existing unsupported buffered-audio diagnostic callback. */
    if (!d->type_allowed && stream->type != RX_STREAM_MAIN_BUFFERED_AUDIO) {
        status = AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    } else {
        switch (stream->type) {
        case RX_STREAM_MAIN_AUDIO:
        case RX_STREAM_ALT_AUDIO:
        case RX_STREAM_MAIN_HIGH_AUDIO:
        case RX_STREAM_MAIN_BUFFERED_AUDIO:
            status = wireless_audio_setup(r, d, stream);
            break;
        case RX_STREAM_SCREEN_MAIN:
        case RX_STREAM_SCREEN_CLUSTER:
            status = wireless_video_setup(r, d, stream);
            break;
        case RX_STREAM_DATA:
            status = setup_data(r, d, stream);
            break;
        default:
            status = AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
            break;
        }
    }
    if (status == RX_AUDIO_SETUP_PENDING &&
        (stream->type == RX_STREAM_MAIN_AUDIO || stream->type == RX_STREAM_ALT_AUDIO ||
         stream->type == RX_STREAM_MAIN_HIGH_AUDIO ||
         stream->type == RX_STREAM_MAIN_BUFFERED_AUDIO)) {
        return (struct cp_setup_result){CP_SETUP_WAIT, AP_HTTP_RESPONSE_OK};
    }
    return (struct cp_setup_result){status == AP_HTTP_RESPONSE_OK ? CP_SETUP_READY : CP_SETUP_ERROR,
                                    (unsigned)status};
}
static struct cp_session_port session_port(struct wlan_request *request);
/* The deferred stream SETUP reply goes to the control request it answers. */
static int audio_setup_complete(struct receiver *r) {
    struct wlan_request request = {r, &r->control, &r->audio_setup_request, NULL};
    const struct cp_session_port port = session_port(&request);
    return cp_session_stream_setup_complete(&r->core, &port);
}

static int handle_setup(const struct wlan_request *request, const struct ap_http_request *q,
                        const unsigned char *body) {
    struct receiver *r = request->receiver;
    struct bp_view v;
    unsigned streams;
    if (!bp_open(&v, body, q->body)) {
        return response(&r->control, q, AP_HTTP_RESPONSE_BAD_REQUEST, NULL, NULL, 0);
    }
    /* Diagnose parsed audio requests before resource or session-state refusal.
     * No peer body, keys or audio bytes are logged. Bound work to SETUP limit. */
    if (bp_dict(&v, v.root, "streams", &streams)) {
        unsigned count, entry, obj, i;
        uint64_t type;
        if (bp_array_count(&v, streams, &count)) {
            for (i = 0; i < count && i < RX_SETUP_STREAM_LIMIT; ++i) {
                if (bp_array_at(&v, streams, i, &entry) && bp_dict(&v, entry, "type", &obj) &&
                    bp_uint(&v, obj, &type) &&
                    (type == RX_STREAM_MAIN_AUDIO || type == RX_STREAM_ALT_AUDIO ||
                     type == RX_STREAM_MAIN_HIGH_AUDIO || type == RX_STREAM_MAIN_BUFFERED_AUDIO)) {
                    wireless_audio_setup_report(&v, entry, (unsigned)type);
                }
            }
        }
    }
    if (!wlan_hmi_info(r)) {
        return response(&r->control, q, AP_HTTP_RESPONSE_UNAVAILABLE, NULL, NULL, 0);
    }
    cp_profile_freeze(&r->core.profile);
    bp_init(&r->writer);
    int stream_setup = bp_dict(&v, v.root, AP_STREAM_FIELD_LIST, &streams);
    if (stream_setup && r->core.setup.active) {
        return response(&r->control, q, AP_HTTP_RESPONSE_INVALID_STATE, NULL, NULL, 0);
    }
    struct cp_admission admission = cp_phase_admit(
        r->core.lifetime.phase, stream_setup ? CP_REQUEST_STREAM_SETUP : CP_REQUEST_SESSION_SETUP);
    if (admission.action == CP_ADMIT_FAIL) {
        return RX_FAIL("request_phase");
    }
    if (admission.action == CP_ADMIT_REFUSE) {
        return response(&r->control, q, admission.status, NULL, NULL, 0);
    }
    if (!stream_setup) {
        return setup_session(r, q, &v);
    }
    int rc = cp_session_stream_setup(&r->core, request->port, &v, streams);
    if (rc && r->core.setup.active) {
        r->audio_setup_request = *q;
    }
    return rc;
}

/* Only the event channel carries phone replies; they own nothing. */
static int handle_peer_response(struct receiver *r, struct cp_channel *c,
                                const struct ap_http_request *q) {
    if (c != &r->event) {
        return RX_FAIL("unexpected_peer_response");
    }
    r->event_response++;
    return cp_session_event_request(&r->core, c, NULL, q, NULL);
}
static int handle_pair_setup(struct receiver *r, struct cp_channel *c,
                             const struct ap_http_request *q, const unsigned char *body) {
    unsigned char rnd[PAIR_SETUP_RANDOM_BYTES], out[PAIR_TLV8_MAX];
    size_t out_n = 0;
    int ok;
    if (cp_phase_authenticated(r->core.lifetime.phase)) {
        cp_log_puts("pair_setup=rejected_verified_control");
        return response(c, q, AP_HTTP_RESPONSE_FORBIDDEN, NULL, NULL, 0);
    }
    if (!pair_store_random_bytes(rnd, sizeof(rnd))) {
        return RX_FAIL("validation_or_state");
    }
    ok = pair_setup_handle(&r->setup, body, q->body, rnd, r->identity.sk,
                           (const unsigned char *)r->identity.id, sizeof(r->identity.id) - 1, out,
                           &out_n);
    crypto_wipe(rnd, sizeof(rnd));
    if (!ok) {
        cp_log_puts("pair_setup=failed");
        return response(c, q, AP_HTTP_RESPONSE_BAD_REQUEST, NULL, NULL, 0);
    }
    cp_log_printf("pair_setup_state=%u\n", r->setup.state);
    if (r->setup.state == PAIR_TLV8_M6) {
        struct pair_store_peer candidate;
        memset(&candidate, 0, sizeof(candidate));
        candidate.present = 1;
        candidate.id_n = r->setup.peer_id_n;
        memcpy(candidate.id, r->setup.peer_id, candidate.id_n);
        memcpy(candidate.pk, r->setup.peer_key, sizeof(candidate.pk));
        /* M5's signature has been verified by pair_setup_handle. Never replace a
         * stored controller merely because SRP completed again. */
        if (r->peer.present) {
            if (candidate.id_n != r->peer.id_n ||
                memcmp(candidate.id, r->peer.id, candidate.id_n) ||
                memcmp(candidate.pk, r->peer.pk, sizeof(candidate.pk))) {
                pair_setup_clear(&r->setup);
                crypto_wipe(&candidate, sizeof(candidate));
                cp_log_puts("pair_setup=rejected_stored_peer_mismatch");
                return response(c, q, AP_HTTP_RESPONSE_FORBIDDEN, NULL, NULL, 0);
            }
            cp_log_puts("pairing_store=reused");
        } else {
            if (!pair_store_peer_save(r->peer_path, r->token, &r->identity, &candidate)) {
                return RX_FAIL("validation_or_state");
            }
            r->peer = candidate;
            cp_log_puts("pairing_store=committed");
        }
        crypto_wipe(&candidate, sizeof(candidate));
        pair_setup_clear(&r->setup);
    }
    return response(c, q, AP_HTTP_RESPONSE_OK, "application/pairing+tlv8", out, out_n);
}

static int handle_pair_verify(struct receiver *r, struct cp_channel *c,
                              const struct ap_http_request *q, const unsigned char *body) {
    struct pair_tlv8_map map;
    const unsigned char *p;
    size_t n, out_n = 0;
    unsigned char rnd[sizeof(r->verify.own)], out[PAIR_TLV8_MAX], state;
    int ok;
    if (cp_phase_authenticated(r->core.lifetime.phase) || !r->peer.present ||
        !pair_tlv8_parse(&map, body, q->body)) {
        return RX_FAIL("validation_or_state");
    }
    p = pair_tlv8_get(&map, PAIR_TLV8_STATE, &n);
    if (!p || n != sizeof(state)) {
        return RX_FAIL("validation_or_state");
    }
    state = p[0];
    if (state == PAIR_TLV8_M1) {
        unsigned char sealed[PAIR_VERIFY_SUB_MAX + CRYPTO_CHACHA20POLY1305_TAG_BYTES];
        size_t sealed_n;
        p = pair_tlv8_get(&map, PAIR_TLV8_PUBLIC_KEY, &n);
        if (!p || n != sizeof(r->verify.peer) ||
            !pair_store_random_bytes(rnd, sizeof(r->verify.own))) {
            return RX_FAIL("validation_or_state");
        }
        ok = pair_verify_start(&r->verify, p, rnd, r->identity.sk,
                               (const unsigned char *)r->identity.id, sizeof(r->identity.id) - 1,
                               sealed, &sealed_n);
        crypto_wipe(rnd, sizeof(rnd));
        if (!ok) {
            return RX_FAIL("validation_or_state");
        }
        state = PAIR_TLV8_M2;
        if (!pair_tlv8_put(out, sizeof(out), &out_n, PAIR_TLV8_STATE, &state, sizeof(state)) ||
            !pair_tlv8_put(out, sizeof(out), &out_n, PAIR_TLV8_PUBLIC_KEY, r->verify.own,
                           sizeof(r->verify.own)) ||
            !pair_tlv8_put(out, sizeof(out), &out_n, PAIR_TLV8_ENCRYPTED_DATA, sealed, sealed_n)) {
            return RX_FAIL("validation_or_state");
        }
    } else if (state == PAIR_TLV8_M3) {
        p = pair_tlv8_get(&map, PAIR_TLV8_ENCRYPTED_DATA, &n);
        if (!p || !pair_verify_finish(&r->verify, p, n, r->peer.id, r->peer.id_n, r->peer.pk)) {
            return RX_FAIL("validation_or_state");
        }
        state = PAIR_TLV8_M4;
        if (!pair_tlv8_put(out, sizeof(out), &out_n, PAIR_TLV8_STATE, &state, sizeof(state))) {
            return RX_FAIL("validation_or_state");
        }
    } else {
        return RX_FAIL("validation_or_state");
    }
    if (!response(c, q, AP_HTTP_RESPONSE_OK, "application/pairing+tlv8", out, out_n)) {
        return RX_FAIL("validation_or_state");
    }
    if (state == PAIR_TLV8_M4) {
        cp_channel_secure(c, r->verify.read, r->verify.write);
        if (!cp_phase_advance(&r->core.lifetime.phase, CP_PHASE_AUTHENTICATE)) {
            return RX_FAIL("request_phase");
        }
        cp_log_puts("pair_verify=accepted control_encryption=enabled");
    }
    return 1;
}

static int process_input(struct receiver *, struct cp_channel *);
static int handle_auth_setup(struct receiver *r, struct cp_channel *c,
                             const struct ap_http_request *q, const unsigned char *body) {
    if (r->core.lifetime.phase != CP_PHASE_AUTHENTICATED || r->sap_attempted++ ||
        q->body != MFI_SAP_REQUEST_SIZE || body[0] != MFI_SAP_REQUEST_PREFIX ||
        r->sap_job.pid > 0 ||
        !wr_lifetime_has_budget(r->deadline, airplay_clock_now_ms(), WR_SAP_BUDGET_MS)) {
        return RX_FAIL("validation_or_state");
    }
    uint64_t now = airplay_clock_now_ms();
    if (!mfi_sap_job_start(&r->sap_job, r->sap_helper, body, now)) {
        cp_log_printf("network_sap stage=start_failed mono_ms=%llu errno=%d\n",
                      (unsigned long long)now, r->sap_job.error);
        return RX_FAIL("sap_start_failed");
    }
    r->sap_request = *q;
    r->sap_control_fd = c->fd;
    r->sap_control_epoch = r->control_epoch;
    r->sap_si_generation = receiver_generation(r);
    r->sap_pending = 1;
    cp_log_printf("network_sap stage=start mono_ms=%llu generation=%llu control_epoch=%llu "
                  "spawn_duration_ms=%llu deadline_ms=%llu startup_deadline_ms=%llu\n",
                  (unsigned long long)now, (unsigned long long)r->sap_si_generation,
                  (unsigned long long)r->sap_control_epoch,
                  (unsigned long long)(airplay_clock_now_ms() - now),
                  (unsigned long long)(now + MFI_SAP_JOB_TIMEOUT_MS),
                  (unsigned long long)r->native.start_deadline);
    return 1;
}
static int sap_tick(struct receiver *r, uint64_t now) {
    if (!r->sap_job.started) {
        return 1;
    }
    int rc = mfi_sap_job_poll(&r->sap_job, now);
    if (!r->sap_pending) {
        if (rc) {
            cp_log_printf("network_sap stage=reaped mono_ms=%llu status=%d\n",
                          (unsigned long long)now, r->sap_job.status);
            mfi_sap_job_clear(&r->sap_job);
        }
        return 1;
    }
    if (r->control.fd != r->sap_control_fd || r->control_epoch != r->sap_control_epoch ||
        receiver_generation(r) != r->sap_si_generation || !authorised(r)) {
        sap_cancel(r, "stale_or_unauthorized");
        return 1;
    }
    if (r->sap_job.error || rc < 0) {
        cp_log_printf("network_sap stage=failed mono_ms=%llu generation=%llu control_epoch=%llu "
                      "reason=%s errno=%d duration_ms=%llu\n",
                      (unsigned long long)now, (unsigned long long)r->sap_si_generation,
                      (unsigned long long)r->sap_control_epoch, r->sap_job.stage, r->sap_job.error,
                      (unsigned long long)(now - r->sap_job.start_ms));
        return RX_FAIL("sap_failed");
    }
    if (!rc) {
        return 1;
    }
    cp_log_printf("network_sap stage=complete mono_ms=%llu generation=%llu control_epoch=%llu "
                  "duration_ms=%llu acceptance_not_yet_known=1\n",
                  (unsigned long long)now, (unsigned long long)r->sap_si_generation,
                  (unsigned long long)r->sap_control_epoch,
                  (unsigned long long)(now - r->sap_job.start_ms));
    int ok = response(&r->control, &r->sap_request, AP_HTTP_RESPONSE_OK, NULL,
                      r->sap_job.bytes + MFI_HELPER_HEADER_SIZE,
                      r->sap_job.used - MFI_HELPER_HEADER_SIZE);
    r->sap_pending = 0;
    memset(&r->sap_request, 0, sizeof(r->sap_request));
    mfi_sap_job_clear(&r->sap_job);
    /* Do not fake ongoing progress while waiting. A valid completed response
     * releases buffered requests only after it owns the control TX queue. */
    r->control_progress_ms = now;
    return ok && process_input(r, &r->control);
}

static void command_bluetooth(void *context, const char *address) {
    struct receiver *r = ((struct wlan_request *)context)->receiver;
    if (r->handoff_requested) {
        return;
    }
    r->handoff_requested = 1;
    if (!r->handoff_helper) {
        cp_log_puts("bluetooth_handoff=requested action=not_performed "
                    "reason=adapter_not_configured");
    } else if (!bt_handoff_child_start(&r->handoff_child, r->handoff_helper, r->handoff_config,
                                       address)) {
        cp_log_puts("bluetooth_handoff=requested action=not_performed "
                    "reason=child_start_failed_or_busy");
    }
}
static const struct cp_command_policy command_policy = {.bluetooth = command_bluetooth};

static int port_reply(void *context, unsigned status, const char *type, const unsigned char *body,
                      size_t size) {
    const struct wlan_request *ctx = context;
    return response(ctx->channel, ctx->request, status, type, body, size);
}
static void port_body_diagnostic(void *context, const char *stage, const struct bp_view *v) {
    (void)context;
    if (v) {
        session_plist_diagnostic(stage, v);
    } else {
        cp_log_printf("session_plist stage=%s body=absent\n", stage);
    }
}
static void port_stage_diagnostic(void *context, const char *stage) {
    session_transport_diagnostic(((const struct wlan_request *)context)->receiver, stage);
}
static int port_authorised(void *context) {
    return authorised(((const struct wlan_request *)context)->receiver);
}
static int port_setup(void *context, const struct ap_http_request *q, const unsigned char *body) {
    return handle_setup(context, q, body);
}
static void port_withdraw(void *context) {
    struct receiver *r = ((const struct wlan_request *)context)->receiver;
    wlan_hmi_close(r);
    carplay_coverart_reset(r->coverart);
    carplay_cluster_reset(r->cluster, "teardown");
    receiver_vehicle_lease(r, r->app.phone_epoch, 0, 0);
    wlan_iap2_tunnel_finish(&r->app);
}
/* Audio replies carry their control port and connection ID; the data stream
 * its stream ID and the connection ID it was given. */
static const struct cp_stream_entry wlan_streams[] = {
    {RX_STREAM_SCREEN_MAIN, CP_STREAM_SCREEN, RX_SCREEN_MAIN, 0},
    {RX_STREAM_SCREEN_CLUSTER, CP_STREAM_SCREEN, RX_SCREEN_CLUSTER, 0},
    {RX_STREAM_MAIN_AUDIO, CP_STREAM_AUDIO, RX_AUDIO_MAIN,
     CP_SETUP_REPLY_CONTROL_PORT | CP_SETUP_REPLY_CONNECTION_ID},
    {RX_STREAM_ALT_AUDIO, CP_STREAM_AUDIO, RX_AUDIO_ALT,
     CP_SETUP_REPLY_CONTROL_PORT | CP_SETUP_REPLY_CONNECTION_ID},
    {RX_STREAM_MAIN_HIGH_AUDIO, CP_STREAM_AUDIO, RX_AUDIO_MEDIA,
     CP_SETUP_REPLY_CONTROL_PORT | CP_SETUP_REPLY_CONNECTION_ID},
    {RX_STREAM_MAIN_BUFFERED_AUDIO, CP_STREAM_AUDIO, RX_AUDIO_MEDIA, CP_SETUP_REPLY_BUFFERED},
    {RX_STREAM_DATA, CP_STREAM_OTHER, 0,
     CP_SETUP_REPLY_STREAM_ID | CP_SETUP_REPLY_CONNECTION_ID_PRESENT}};
static void port_close_screen(void *owner, unsigned screen, const char *reason) {
    wireless_video_lane_close(owner, screen, reason);
}
static unsigned playback_message(void *context, uint64_t stream,
                                 const struct cp_playback_command *command) {
    struct wlan_request *request = context;
    struct receiver *r = request->receiver;
    if (r->playback_pending || r->playback_key == UINT64_MAX) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    unsigned status = carplay_cluster_playback(r->cluster, ++r->playback_key, stream, command,
                                               airplay_clock_now_ms());
    if (!status) {
        r->playback_pending = 1;
        r->playback_channel = request->channel;
        r->playback_request = *request->request;
    }
    return status;
}
static void playback_closed(void *owner, uint64_t stream) {
    carplay_cluster_playback_close(((struct receiver *)owner)->cluster, stream);
}
static int playback_tick(struct receiver *r) {
    if (r->core.playback.negotiated && r->event.fd >= 0) {
        const unsigned char *body;
        uint64_t stream, boundary;
        size_t n = carplay_cluster_playback_event(r->cluster, &body, &stream);
        if (n && cp_playback_find(&r->core.playback, stream) >= 0) {
            char header[CP_CHANNEL_REPLY_HEADER_BYTES];
            if (cp_event_queue_playback(header, sizeof(header), cp_event_next(&r->core.events),
                                        stream, body, n, receiver_event_emit, r,
                                        &boundary) != CP_EVENT_QUEUED) {
                return 0;
            }
        }
    }
    r->core.playback.allowed = receiver_playback_allowed(r);
    const struct cp_event_port port = wlan_event_port(r);
    if (!cp_session_playback_step(&r->core, &port, airplay_clock_now_ms())) {
        return 0;
    }
    if (r->playback_pending) {
        unsigned status =
            carplay_cluster_playback_poll(r->cluster, r->playback_key, airplay_clock_now_ms());
        if (status) {
            r->playback_pending = 0;
            if (status == AP_HTTP_RESPONSE_OK) {
                const unsigned char *body = NULL;
                uint64_t stream = 0, boundary;
                size_t n =
                    carplay_cluster_playback_reply(r->cluster, r->playback_key, &body, &stream);
                if (n) {
                    char header[CP_CHANNEL_REPLY_HEADER_BYTES];
                    if (r->event.fd < 0 ||
                        cp_event_queue_playback(
                            header, sizeof(header), cp_event_next(&r->core.events), stream, body, n,
                            receiver_event_emit, r, &boundary) != CP_EVENT_QUEUED) {
                        return 0;
                    }
                }
            }
            return response(r->playback_channel, &r->playback_request, status, NULL, NULL, 0);
        }
    }
    return 1;
}
static struct cp_session_port session_port(struct wlan_request *request) {
    struct receiver *r = request->receiver;
    r->player = (struct cp_playback_player){request, playback_message};
    r->audio_engine = wireless_audio_engine(r);
    return (struct cp_session_port){.context = request,
                                    .owner = r,
                                    .reply = port_reply,
                                    .body_diagnostic = port_body_diagnostic,
                                    .stage_diagnostic = port_stage_diagnostic,
                                    .authorised = port_authorised,
                                    .setup = port_setup,
                                    .queue = request->channel,
                                    .streams = wlan_streams,
                                    .stream_count = sizeof(wlan_streams) / sizeof(wlan_streams[0]),
                                    .lane_capacity = RX_SETUP_STREAM_LIMIT,
                                    .audio = &r->audio_engine,
                                    .close_screen = port_close_screen,
                                    .close_other = close_data,
                                    .withdraw = port_withdraw,
                                    .command = &command_policy,
                                    .hmi = r->provider ? &r->native.hmi : NULL,
                                    .channel =
                                        request->channel == &r->control ? "control" : "event",
                                    .writer = &r->writer,
                                    .clock = &r->feedback_clock,
                                    .receiver_name = r->info_configuration.name,
                                    .setup_policy = wlan_setup_policy(),
                                    .setup_capacity = RX_SETUP_STREAM_LIMIT,
                                    .stream_open = stream_open,
                                    .data_stream_id = RX_DATA_STREAM_ID,
                                    .settings_open = settings_open,
                                    .settings_close = settings_close,
                                    .stream_accepted = stream_accepted,
                                    .setup_completed = setup_completed,
                                    .player = &r->player,
                                    .playback_closed = playback_closed};
}
/* Session requests go through the shared engine; the receiver keeps its
 * channels, pairing, auth-setup, /info and SETUP preparation. */
static int handle_session(struct receiver *r, struct cp_channel *c, const struct ap_http_request *q,
                          const unsigned char *body) {
    struct wlan_request request = {r, c, q, NULL};
    const struct cp_session_port port = session_port(&request);
    request.port = &port;
    return cp_session_handle(&r->core, &port, q, body, airplay_clock_now_ms());
}
static int handle(struct receiver *r, struct cp_channel *c, const struct ap_http_request *q,
                  const unsigned char *body) {
    if (q->response) {
        return handle_peer_response(r, c, q);
    }
    /* No private request body or identifiers are logged. */
    cp_log_printf("request_channel=%s method=%s path=%s bytes=%lu mono_ms=%llu\n",
                  c == &r->control ? "control" : "event", q->method, q->path,
                  (unsigned long)q->body, (unsigned long long)airplay_clock_now_ms());
    if (c == &r->event) {
        struct wlan_request request = {r, c, q, NULL};
        const struct cp_session_port port = session_port(&request);
        request.port = &port;
        return cp_session_event_request(&r->core, c, &port, q, body);
    }
    if (cp_session_route(q) == CP_ROUTE_COMMAND) {
        return handle_session(r, c, q, body);
    }
    if (!authorised(r)) {
        return response(c, q, AP_HTTP_RESPONSE_FORBIDDEN, NULL, NULL, 0);
    }
    if (!strcmp(q->path, "/pair-setup")) {
        return handle_pair_setup(r, c, q, body);
    }
    if (!strcmp(q->path, "/pair-verify")) {
        return handle_pair_verify(r, c, q, body);
    }
    if (!strcmp(q->path, AP_HTTP_PATH_INFO)) {
        if (!wlan_hmi_info(r) || !wireless_buffered_info(r)) {
            return response(c, q, AP_HTTP_RESPONSE_UNAVAILABLE, NULL, NULL, 0);
        }
        cp_profile_freeze(&r->core.profile);
        info_diagnostic(r);
        session_transport_diagnostic(r, "info");
        return response(c, q, AP_HTTP_RESPONSE_OK, "application/x-apple-binary-plist", r->info,
                        r->info_n);
    }
    if (!strcmp(q->path, "/auth-setup")) {
        return handle_auth_setup(r, c, q, body);
    }
    int buffered = wireless_buffered_request(r, q, body);
    if (buffered >= 0) {
        return buffered;
    }
    return handle_session(r, c, q, body);
}
static int application_tick(struct receiver *r) {
    const unsigned char *bytes;
    size_t size, n;
    unsigned keys[2], values[2], status;
    char head[256];
    int root;
    if (r->mfi_active) {
        int rc = mfi_auth_job_poll(&r->mfi_job, airplay_clock_now_ms());
        if (rc) {
            cp_log_printf("network_iap_helper complete=%u error=%d child_status=%d stage=%s "
                          "child_started=%u\n",
                          rc > 0, r->mfi_job.error, r->mfi_job.status, r->mfi_job.stage,
                          r->mfi_job.child_started);
            if (r->data_fd >= 0) {
                wlan_iap2_tunnel_complete_auth_backend(
                    &r->app, rc > 0, r->mfi_job.bytes + MFI_HELPER_HEADER_SIZE,
                    r->mfi_job.used >= MFI_HELPER_HEADER_SIZE
                        ? r->mfi_job.used - MFI_HELPER_HEADER_SIZE
                        : 0,
                    airplay_clock_now_ms());
            }
            mfi_auth_job_clear(&r->mfi_job);
            r->mfi_active = 0;
        }
    }
    struct cm_vehicle_measurements navigation_measurements = {0};
    (void)receive_vehicle_state(r, &navigation_measurements);
    carplay_cluster_playback_park(r->cluster, navigation_measurements.park_valid &&
                                                  navigation_measurements.parked);
    carplay_cluster_tick(r->cluster, airplay_clock_now_ms(), &navigation_measurements.fix);
    if (r->data_fd < 0) {
        (void)carplay_cluster_phone_command(r->cluster, airplay_clock_now_ms(), 0, NULL, 0);
        return 1;
    }
    if (!wlan_iap2_tunnel_tick(&r->app, airplay_clock_now_ms())) {
        network_iap_diagnostic(r, "tick_failed");
        session_transport_diagnostic(r, "iap_tick_failed");
        cp_log_printf("network_iap_error=%u name=%s\n", wlan_iap2_tunnel_error_code(&r->app),
                      wlan_iap2_tunnel_failure_name(&r->app));
        return RX_FAIL("validation_or_state");
    }
    receiver_vehicle_lease(r, r->app.phone_epoch, r->app.vehicle.status_requested,
                           airplay_clock_now_ms());
    if (r->app.core.backend_request && !r->mfi_active) {
        if (!mfi_auth_job_start(&r->mfi_job, r->iap_helper, r->app.core.backend_request,
                                r->app.core.challenge, airplay_clock_now_ms())) {
            cp_log_printf("network_iap_helper start_failed=%d stage=%s child_started=%u\n",
                          r->mfi_job.error, r->mfi_job.stage, r->mfi_job.child_started);
            return RX_FAIL("validation_or_state");
        }
        r->mfi_active = 1;
    }
    status = r->app.core.identify_accepted | r->app.core.auth_success << 1 |
             r->app.scheduler.subscriptions << 2 | r->app.ready << 5;
    if (status != r->app_status) {
        r->app_status = status;
        cp_log_printf("network_iap_app identified=%u authenticated=%u subscriptions=%u ready=%u\n",
                      r->app.core.identify_accepted, r->app.core.auth_success,
                      r->app.scheduler.subscriptions, r->app.ready);
    }
    if (r->event.fd < 0 || r->core.events.transaction[CP_EVENT_TUNNEL].pending ||
        r->core.events.transaction[CP_EVENT_VIDEO].pending ||
        r->core.events.transaction[CP_EVENT_COMMAND].pending ||
        r->core.events.transaction[CP_EVENT_PLAYBACK_PERMISSION].pending) {
        return 1;
    }
    size = wlan_iap2_tunnel_prepare_send(&r->app, &bytes, airplay_clock_now_ms());
    if (!size) {
        if (wlan_iap2_tunnel_error_code(&r->app)) {
            cp_log_printf("network_iap_error=%u name=%s\n", wlan_iap2_tunnel_error_code(&r->app),
                          wlan_iap2_tunnel_failure_name(&r->app));
        }
        return !wlan_iap2_tunnel_error_code(&r->app);
    }
    network_iap_diagnostic(r, "send");
    bp_init(&r->writer);
    keys[0] = (unsigned)bp_text(&r->writer, WC_DATA);
    values[0] = (unsigned)bp_data(&r->writer, bytes, size);
    values[1] = (unsigned)bp_object(&r->writer, keys, values, 1);
    keys[1] = (unsigned)bp_text(&r->writer, WC_PARAMS);
    keys[0] = (unsigned)bp_text(&r->writer, WC_TYPE);
    values[0] = (unsigned)bp_text(&r->writer, WC_IAP_SEND_MESSAGE);
    root = bp_object(&r->writer, keys, values, 2);
    if (root < 0 || !bp_finish(&r->writer, (unsigned)root, &n)) {
        return RX_FAIL("validation_or_state");
    }
    unsigned seq = receiver_event_next_cseq(r);
    if (!seq) {
        return RX_FAIL("event_cseq_allocation");
    }
    uint64_t boundary;
    if (receiver_event_queue_command(r, head, sizeof(head), seq, n, &boundary) != CP_EVENT_QUEUED) {
        return RX_FAIL("validation_or_state");
    }
    r->net_sent++;
    cp_event_begin(&r->core.events.transaction[CP_EVENT_TUNNEL], seq, boundary);
    /* Absolute encrypted-byte boundary survives queue compaction and commands
     * appended after this request. Completion requires all request bytes. */
    return 1;
}
static int process_input(struct receiver *r, struct cp_channel *c) {
    struct ap_http_request q;
    enum cp_channel_input rc = CP_CHANNEL_INCOMPLETE;
    c->allow_resources = r->core.playback.negotiated;
    while ((!cp_session_closing(&r->core.lifetime) || c == &r->event) &&
           !(r->playback_pending && c == r->playback_channel) &&
           !(c == &r->control && (r->sap_pending || r->buffered.pending || r->core.setup.active)) &&
           (rc = cp_channel_next(c, &q)) == CP_CHANNEL_REQUEST) {
        channel_history_add(c, &q, q.response ? "peer_response" : "request", 0, q.body, 0);
        if (!handle(r, c, &q, cp_channel_data(c) + q.head)) {
            return RX_FAIL("validation_or_state");
        }
        /* Only a complete handled control request advances establishment.
         * Event/iAP traffic and partial plaintext or encrypted records do not. */
        if (c == &r->control && !q.response) {
            r->control_progress_ms = airplay_clock_now_ms();
        }
        cp_channel_consume(c, &q);
    }
    if (rc == CP_CHANNEL_OVERFLOW) {
        return RX_FAIL("validation_or_state");
    }
    return rc >= 0 || RX_FAIL("malformed_or_authentication_failed");
}
static int read_channel(struct receiver *r, struct cp_channel *c) {
    int saved, accepted;
    c->diagnostic.failure = "parse_or_dispatch";
    c->diagnostic.io_error = 0;
    uint64_t before = c->diagnostic.rx_bytes;
    enum cp_io io = cp_channel_read(c, airplay_clock_now_ms(), &saved);
    if (io == CP_IO_DONE) {
        if (c == &r->event && c->encrypted) {
            r->event_rx_bytes += c->diagnostic.rx_bytes - before;
        }
        accepted = process_input(r, c);
        if (accepted) {
            c->diagnostic.failure = NULL;
        }
        return accepted;
    }
    if (io == CP_IO_AGAIN) {
        c->diagnostic.failure = NULL;
        return 1;
    }
    if (io == CP_IO_ERROR && saved == EMSGSIZE) {
        return RX_FAIL("validation_or_state");
    }
    cp_log_printf("channel_io operation=%s channel=%s result=%ld errno=%d encrypted=%u\n", __func__,
                  c == &r->control ? "control" : "event", io == CP_IO_CLOSED ? 0L : -1L, saved,
                  c->encrypted);
    return RX_FAIL(io == CP_IO_CLOSED ? "peer_eof_or_zero_write" : "socket_error");
}
/* Process select readiness before deciding whether establishment made progress. */
static void control_read_and_expire(struct receiver *r, const fd_set *rd) {
    uint64_t now, idle_ms;
    if (!cp_session_closing(&r->core.lifetime) && r->control.fd >= 0 &&
        FD_ISSET(r->control.fd, rd)) {
        if (!read_channel(r, &r->control)) {
            connection_failure_diagnostic(r, "control_read_failure");
            cp_log_puts("control_closed_or_invalid=1");
            session_close(r);
        }
    }
    if (r->control.fd < 0 || cp_phase_in_session(r->core.lifetime.phase) ||
        cp_session_closing(&r->core.lifetime)) {
        return;
    }
    now = airplay_clock_now_ms();
    idle_ms = now >= r->control_progress_ms ? now - r->control_progress_ms : 0;
    if (cp_control_establish_expired(r->control_progress_ms, now,
                                     cp_phase_in_session(r->core.lifetime.phase))) {
        cp_log_printf("control_establish_timeout stage=%s reason=no_complete_control_request "
                      "idle_ms=%llu limit_ms=%u\n",
                      cp_phase_authenticated(r->core.lifetime.phase) ? "await_session_setup"
                                                                     : "pairing",
                      (unsigned long long)idle_ms, CP_CONTROL_ESTABLISH_IDLE_TIMEOUT_MS);
        session_close(r);
    }
}
static void control_connected(struct receiver *r, int fd) {
    if (r->control_epoch == UINT64_MAX) {
        r->terminate = 1;
    } else {
        ++r->control_epoch;
    }
    r->control.fd = fd;
    (void)cp_phase_advance(&r->core.lifetime.phase, CP_PHASE_CONNECT);
    r->clients++;
    r->control_progress_ms = airplay_clock_now_ms();
    memset(&r->setup, 0, sizeof(r->setup));
    memset(&r->verify, 0, sizeof(r->verify));
    cp_log_puts("control_connected=1");
}
static int event_delivery_written(void *context, enum cp_event_kind kind) {
    struct receiver *r = context;
    if (kind == CP_EVENT_TUNNEL) {
        unsigned seq = r->core.events.transaction[CP_EVENT_TUNNEL].pending;
        wlan_iap2_tunnel_complete_send(&r->app, 1, airplay_clock_now_ms());
        r->core.events.transaction[CP_EVENT_TUNNEL].pending = 0;
        r->core.events.transaction[CP_EVENT_TUNNEL].write_end = 0;
        cp_log_printf("event_iap_send=written cseq=%u policy=socket_write\n", seq);
        if (wlan_iap2_tunnel_error_code(&r->app)) {
            return RX_FAIL("iap_socket_completion");
        }
    } else if (kind == CP_EVENT_PLAYBACK_PERMISSION) {
        cp_session_playback_written(&r->core);
    } else if (kind == CP_EVENT_COMMAND) {
        wlan_hmi_written(r);
    } else {
        cp_session_video_written(&r->core);
    }
    return 1;
}
static const enum cp_event_kind event_delivery_order[] = {
    CP_EVENT_TUNNEL, CP_EVENT_COMMAND, CP_EVENT_VIDEO, CP_EVENT_PLAYBACK_PERMISSION};
static const struct cp_event_delivery_policy event_delivery_policy = {
    event_delivery_written, event_delivery_order,
    sizeof(event_delivery_order) / sizeof(event_delivery_order[0])};
static int flush_channel(struct receiver *r, struct cp_channel *c) {
    uint64_t send_at_ns = c == &r->event && r->input_received_ns ? airplay_clock_now_ns() : 0;
    size_t n = 0;
    int send_errno, ok;
    enum cp_io io;
    if (c == &r->event) {
        ok = cp_session_event_flush(&r->core, c, &event_delivery_policy, r, airplay_clock_now_ms(),
                                    &io, &send_errno);
    } else {
        ok = (io = cp_channel_flush(c, airplay_clock_now_ms(), &n, &send_errno)) == CP_IO_DONE ||
             io == CP_IO_AGAIN;
    }
    if (send_at_ns) {
        uint64_t end_ns = airplay_clock_now_ns();
        ++r->input_send_calls;
        if (end_ns >= send_at_ns) {
            r->input_send_ns += end_ns - send_at_ns;
        }
        if (io == CP_IO_AGAIN) {
            ++r->input_send_eagain;
        }
    }
    if (io == CP_IO_DONE) {
        if (c == &r->control) {
            if (cp_session_control_written(&r->core, c, airplay_clock_now_ms())) {
                cp_log_printf("wireless_startup stage=record_delivered mono_ms=%llu "
                              "si_generation=%llu\n",
                              (unsigned long long)r->core.record.delivered_at,
                              (unsigned long long)receiver_generation(r));
            }
        }
        return ok;
    }
    if (io == CP_IO_AGAIN) {
        return 1;
    }
    cp_log_printf("channel_io operation=%s channel=%s result=%ld errno=%d encrypted=%u\n", __func__,
                  c == &r->control ? "control" : "event", io == CP_IO_CLOSED ? 0L : -1L, send_errno,
                  c->encrypted);
    return RX_FAIL(io == CP_IO_CLOSED ? "peer_eof_or_zero_write" : "socket_error");
}
/* Normal cleanup waits for the complete queued reply to reach the socket.
 * Failed/stalled delivery is bounded separately; remote receipt after TCP failure
 * cannot be guaranteed by local send completion. */
static int session_drained(void *context) {
    const struct receiver *r = context;
    return r->control.tx_n == r->control.tx_at &&
           (r->app.scheduler.stop_done || r->event.fd < 0 || wlan_iap2_tunnel_error_code(&r->app));
}
static uint64_t session_drain_now(void *context) {
    (void)context;
    return airplay_clock_now_ms();
}
static void teardown_finish_if_drained(struct receiver *r) {
    enum cp_session_drain_result result =
        cp_session_drain(&r->core.lifetime, session_drained, session_drain_now, r);
    if (result == CP_SESSION_DRAINED || result == CP_SESSION_DRAIN_TIMEOUT) {
        (void)r->host->session->event(r->host->session->context, WR_SESSION_ENDED);
    }
    if (result == CP_SESSION_DRAINED) {
        session_close(r);
        cp_log_puts("teardown scope=session reason=response_sent result=closed listener=retained");
    } else if (result == CP_SESSION_DRAIN_TIMEOUT) {
        cp_log_puts("teardown scope=session reason=response_drain_timeout result=closed "
                    "delivery=unconfirmed listener=retained");
        session_close(r);
    }
}
static int accept_peer(struct receiver *r, int listener, int control) {
    struct sockaddr_in a;
    socklen_t len = sizeof(a);
    int fd = accept(listener, (struct sockaddr *)&a, &len);
    if (fd < 0) {
        return -1;
    }
    uint64_t now = airplay_clock_now_ms();
    unsigned authorized = authorised(r), permitted = handshake_permitted(r);
    unsigned log_attempt = r->tcp_attempts++ < RX_TCP_LOG_LIMIT;
    const char *reason = "ok";
    int setup_errno = 0;
    if (!nonblock(fd)) {
        reason = "socket_setup";
        setup_errno = errno;
    } else if (!authorized) {
        reason = "authorization_revoked";
    } else if (!permitted) {
        reason = "service_gate_closed";
    } else if (control && r->control.fd >= 0) {
        reason = "control_busy";
    } else if (!control && a.sin_addr.s_addr != r->peer_address.s_addr) {
        reason = "stream_peer_mismatch";
    } else if (control && (r->core.screen[RX_SCREEN_MAIN].owner >= 0 ||
                           r->core.screen[RX_SCREEN_CLUSTER].owner >= 0)) {
        reason = "video_owner_busy";
    } else if (control && r->mfi_active) {
        reason = "mfi_busy";
    } else if (control && r->sap_job.pid > 0) {
        reason = "sap_busy";
    }
    unsigned accepted = !strcmp(reason, "ok");
    if (log_attempt) {
        cp_log_printf("network_tcp_attempt port_kind=%s source=%s authorized=%u mono_ms=%llu "
                      "si_generation=%llu\n",
                      control ? "control" : "stream", inet_ntoa(a.sin_addr), authorized,
                      (unsigned long long)now, (unsigned long long)receiver_generation(r));
        cp_log_printf("network_tcp_decision port_kind=%s mono_ms=%llu si_generation=%llu "
                      "result=%s reason=%s authorized=%u handshake_permitted=%u "
                      "startup_deadline_ms=%llu deadline_elapsed=%u errno=%d\n",
                      control ? "control" : "stream", (unsigned long long)now,
                      (unsigned long long)receiver_generation(r),
                      accepted ? "accepted" : "rejected", reason, authorized, permitted,
                      (unsigned long long)r->native.start_deadline,
                      r->native.start_deadline && now >= r->native.start_deadline, setup_errno);
    }
    if (!accepted) {
        close(fd);
        return -1;
    }
    if (control) {
        r->peer_address = a.sin_addr;
    }
    return fd;
}
/* The single-instance lock lives beside the bootstrap gate (boot-local /tmp). */
static int instance_lock(struct receiver *r) {
    const char *slash = strrchr(r->gate, '/');
    size_t n;
    if (!slash) {
        return 0;
    }
    n = (size_t)(slash - r->gate);
    if (n + 20 >= sizeof(r->lock_path)) {
        return 0;
    }
    memcpy(r->lock_path, r->gate, n);
    strcpy(r->lock_path + n, "/wcp-receiver.lock");
    if (!wr_instance_acquire(&r->instance, r->lock_path)) {
        return 0;
    }
#ifdef __QNXNTO__
    cp_log_puts("receiver_instance=acquired mechanism=qnx_name_attach");
#else
    cp_log_puts("receiver_instance=acquired mechanism=host_record_lock");
#endif
    return 1;
}
/* Local startup policy: after a valid HMI configuration, bound handshake below
 * the observed stock HMI 10 s wait. Discovery alone never starts this timer. */
/* The first configuration must build a compatible /info profile. */
static int configuration_valid(void *context, const struct dm_configuration *config,
                               uint64_t generation) {
    (void)config;
    if (!wlan_hmi_info(context)) {
        cp_log_printf("startup_failure stage=configuration_validate generation=%llu\n",
                      (unsigned long long)generation);
        return 0;
    }
    return 1;
}
static int startup_service_tick(struct receiver *r) {
    struct dm_configuration config;
    uint64_t generation;
    enum wd_error error;
    if (!r->provider || !dsicarplay_active(r->provider)) {
        return 1;
    }
    switch (cm_native_session_tick(&r->native, airplay_clock_now_ms(), configuration_valid, r,
                                   &config, &generation, &error)) {
    case CM_NATIVE_FAILED:
        return service_failed(r, error == WD_ERR_CONFIGURATION ? "configuration_invalid"
                                                               : dsicarplay_error_name(error));
    case CM_NATIVE_CONFIGURED:
        /* The gate is receiver state only; the manager learns of the session
         * through WR_SESSION_STARTED. */
        cp_log_printf("wireless_startup stage=handshake_permitted mono_ms=%llu "
                      "configuration_generation=%llu si_generation=%llu "
                      "startup_deadline_ms=%llu\n",
                      (unsigned long long)airplay_clock_now_ms(), (unsigned long long)generation,
                      (unsigned long long)receiver_generation(r),
                      (unsigned long long)r->native.start_deadline);
        return 1;
    default:
        return 1;
    }
}
static int handshake_permitted(const struct receiver *r) {
    return r->provider && dsicarplay_active(r->provider) && r->native.configured;
}
/* Fixed-size counters only on the hot path; emit through the process logger. */
static void receiver_latency_mark(struct receiver *r, enum rx_latency_stage stage) {
    rx_latency_mark(&r->latency, stage, airplay_clock_now_ns());
}
static void receiver_latency_report(struct receiver *r, uint64_t now_ns) {
    static const char *const names[RX_LATENCY_STAGE_COUNT] = {
        "idle",         "native",        "startup",      "sap",        "mdns_tick",
        "handoff",      "timing_send",   "audio",        "video",      "resource",
        "preselect",    "select",        "wake",         "mdns_io",    "accept",
        "control_read", "control_write", "event_accept", "event_read", "event_write",
        "iap_read",     "timing_read",   "application",  "teardown",   "report"};
    struct rx_latency *m = &r->latency;
    cp_log_printf("receiver_latency window_end_ns=%llu loops=%llu loop_max_ns=%llu "
                  "loop_max_at_ns=%llu mode_cseq=%u iap_cseq=%u video_cseq=%u "
                  "event_pending_bytes=%lu\n",
                  (unsigned long long)now_ns, (unsigned long long)m->loop.calls,
                  (unsigned long long)m->loop.max_ns, (unsigned long long)m->loop.max_at_ns,
                  r->core.events.transaction[CP_EVENT_COMMAND].pending,
                  r->core.events.transaction[CP_EVENT_TUNNEL].pending,
                  r->core.events.transaction[CP_EVENT_VIDEO].pending,
                  (unsigned long)(r->event.tx_n - r->event.tx_at));
    for (unsigned i = 0; i < RX_LATENCY_STAGE_COUNT; ++i) {
        const struct rx_latency_sample *s = &m->stage[i];
        if (!s->calls) {
            continue;
        }
        cp_log_printf("receiver_latency stage=%s window_end_ns=%llu calls=%llu total_ns=%llu "
                      "max_ns=%llu max_at_ns=%llu\n",
                      names[i], (unsigned long long)now_ns, (unsigned long long)s->calls,
                      (unsigned long long)s->total_ns, (unsigned long long)s->max_ns,
                      (unsigned long long)s->max_at_ns);
    }
    rx_latency_reset(m, now_ns);
}
static int receiver_run(const struct wlan_receiver_config *config,
                        const struct wlan_receiver_host *host) {
    struct receiver *r;
    uint64_t start;
    unsigned seconds = config->duration_seconds;
    int status = 1;
    if ((config->handoff_helper || config->handoff_config) &&
        (!config->handoff_helper || config->handoff_helper[0] != '/' || !config->handoff_config ||
         config->handoff_config[0] != '/' || access(config->handoff_helper, X_OK) ||
         access(config->handoff_config, R_OK))) {
        return 2;
    }
    r = calloc(1, sizeof(*r));
    if (!r) {
        return 1;
    }
    r->host = host;
    wr_instance_init(&r->instance);
    r->authorization_owner = host->authorization_owner;
    r->listener = r->event_listener = r->data_listener = r->data_fd = r->timing_fd = -1;
    r->settings_listener = r->settings_fd = -1;
    cp_session_init(&r->core);
    r->screens[RX_SCREEN_MAIN].video_enabled = config->main_video;
    r->screens[RX_SCREEN_CLUSTER].video_enabled = config->cluster_video;
    r->audio_service.fd = -1;
    r->audio_helper = config->audio_helper;
    r->mfi_job.fd = -1;
    r->handoff_helper = config->handoff_helper;
    r->handoff_config = config->handoff_config;
    bt_handoff_child_init(&r->handoff_child);
    r->iap_identity_path = config->iap_identity_path;
    r->iap_helper = config->iap_helper;
    r->control.fd = r->event.fd = -1;
    r->sap_helper = config->sap_helper;
    r->peer_path = config->peer_path;
    r->token = config->token;
    r->gate = config->gate_path;
    cp_log_puts("connection_diagnostics=bounded-channel-history-v1");
    start = airplay_clock_now_ms();
    r->deadline = wr_lifetime_deadline(start, seconds);
    cp_log_printf("receiver_lifetime mode=%s seconds=%u start_ms=%llu\n",
                  seconds ? "bounded_probe" : "service", seconds, (unsigned long long)start);
    cp_log_puts("wireless-video-setup=1");
    cp_log_puts("wireless_receiver=diagnostic_v1");
    cp_log_printf("token=%s\n", r->token);
    if (!instance_lock(r)) {
        cp_log_printf("stop=instance_lock errno=%d\n", errno);
        goto done;
    }
    r->provider = host->provider;
    cm_native_session_init(&r->native, r->provider, NULL, NULL, r);
    r->focus = r->native.focus;
    cm_native_session_begin(&r->native, host->session->generation);
    r->bind_address = config->bind_address;
    {
        const char *operation;
        if (!pair_store_identity_load_or_create(config->identity_path, config->peer_path,
                                                &r->identity, &operation)) {
            cp_log_printf("stop=config_or_store stage=identity_load operation=%s errno=%d\n",
                          operation, errno);
            goto done;
        }
    }
    if (!pair_store_peer_load(config->peer_path, &r->identity, &r->peer)) {
        cp_log_puts("stop=config_or_store stage=peer_load reason=load_or_validation_failed");
        goto done;
    }
    if (!carplay_info_identity(&r->writer, config->device_id, &r->info_n)) {
        cp_log_puts("stop=config_or_store stage=info_build reason=profile_or_capacity");
        goto done;
    }
    {
        memcpy(r->info, r->writer.bytes, r->info_n);
        r->info_cluster = !config->main_video || config->cluster_video;
        snprintf(r->info_bluetooth_id, sizeof(r->info_bluetooth_id), "%s",
                 config->bluetooth_id ? config->bluetooth_id : config->device_id);
        snprintf(r->device_id, sizeof(r->device_id), "%s", config->device_id);
    }
    if (config->wifi_config) {
        size_t config_size;
        unsigned i;
        if (!pair_store_read_file(config->wifi_config, r->iap_wifi_config,
                                  sizeof(r->iap_wifi_config), &config_size) ||
            !iap2_control_decode_wifi(r->iap_wifi_config, config_size, &r->iap_endpoint) ||
            !inet_ntop(AF_INET, &r->bind_address, r->iap_address, sizeof(r->iap_address))) {
            cp_log_puts("stop=network_iap_config reason=invalid_wireless_endpoint");
            goto done;
        }
        for (i = 0; i < sizeof(r->identity.pk); ++i) {
            snprintf(r->iap_public_key + 2 * i, 3, "%02x", r->identity.pk[i]);
        }
        r->iap_endpoint.device_id.data = (const unsigned char *)r->device_id;
        r->iap_endpoint.device_id.size = strlen(r->device_id);
        r->iap_endpoint.public_key.data = (const unsigned char *)r->iap_public_key;
        r->iap_endpoint.public_key.size = strlen(r->iap_public_key);
        r->iap_endpoint.source_version.data = (const unsigned char *)WI_SOURCE_VERSION;
        r->iap_endpoint.source_version.size = sizeof(WI_SOURCE_VERSION) - 1;
        r->iap_endpoint.addresses[0].data = (const unsigned char *)r->iap_address;
        r->iap_endpoint.addresses[0].size = strlen(r->iap_address);
        r->iap_endpoint.address_count = 1;
        cp_log_puts("network_iap_control endpoint=current_receiver config=private_wifi_file");
    }
    /* BT writes iAP identity only after listener-ready and identification.
     * Require an absolute destination now; data SETUP reads and validates the
     * identity before initializing network iAP2. Checking existence here would
     * prevent BT from ever reaching the publication step. */
    if (r->iap_helper[0] != '/' || access(r->iap_helper, X_OK) || r->iap_identity_path[0] != '/') {
        cp_log_puts("stop=network_iap_config");
        goto done;
    }
    cp_log_puts("network_iap_mode=application_v1");
    if (crypto_selftest()) {
        cp_log_puts("stop=crypto_selftest");
        goto done;
    }
    {
        unsigned char check[32];
        if (!pair_store_random_bytes(check, sizeof(check))) {
            cp_log_puts("stop=rng");
            goto done;
        }
        crypto_wipe(check, sizeof(check));
    }
    /* AP interface may not exist at earliest boot; bounded wait before ready. */
    while (!receiver_stopping(r) && airplay_clock_now_ms() - start < RX_BIND_TIMEOUT_MS) {
        r->listener = receiver_listen_on(r, &r->port, 0, WCP_BIND_PORT(WCP_CONTROL_PORT));
        if (r->listener >= 0) {
            break;
        }
        if (errno != EADDRNOTAVAIL) {
            break;
        }
        {
            struct timespec wait = {0, 250000000};
            nanosleep(&wait, NULL);
        }
    }
    if (r->listener < 0) {
        cp_log_printf("stop=listen_or_ready stage=control_listen errno=%d\n", errno);
        goto done;
    }
    {
        struct wif_diagnostic diagnostic;
        int updated;
#ifdef WCP_TEST_LOOPBACK_INFO
        /* Host integration only; production always requires a real transport MAC. */
        if (ntohl(r->bind_address.s_addr) == INADDR_LOOPBACK) {
            memset(&diagnostic, 0, sizeof(diagnostic));
            updated = 0;
        } else
#endif
            updated = wif_refresh(r->info, r->info_n, r->bind_address, &diagnostic);
        if (updated < 0) {
            char bind_ip[INET_ADDRSTRLEN];
            const char *address = inet_ntop(AF_INET, &r->bind_address, bind_ip, sizeof(bind_ip));
            cp_log_printf(
                "info_mac_failure stage=%s reason=%s errno=%d bind_ip=%s interface=%s "
                "entries=%u ipv4_entries=%u link_entries=%u bind_matches=%u matching_links=%u "
                "sdl_len=%u sdl_nlen=%u sdl_alen=%u plist_mac_length=%lu\n",
                diagnostic.stage, diagnostic.reason, diagnostic.error,
                address ? address : "unavailable",
                diagnostic.interface_name[0] ? diagnostic.interface_name : "unresolved",
                diagnostic.entries, diagnostic.ipv4_entries, diagnostic.link_entries,
                diagnostic.bind_matches, diagnostic.matching_links, diagnostic.link_length,
                diagnostic.name_length, diagnostic.address_length,
                (unsigned long)diagnostic.plist_mac_length);
            cp_log_puts("stop=info_transport_mac_unresolved");
            goto done;
        }
        cp_log_puts(updated ? "info_mac_address=live_bound_interface"
                            : "info_mac_address=not_advertised");
        if (updated) {
            cp_log_printf(
                "info_mac_selection interface=%s entries=%u ipv4_entries=%u link_entries=%u "
                "bind_matches=%u matching_links=%u\n",
                diagnostic.interface_name, diagnostic.entries, diagnostic.ipv4_entries,
                diagnostic.link_entries, diagnostic.bind_matches, diagnostic.matching_links);
        }
    }
    r->mdns = wm_open(r->bind_address, r->port, r->device_id, r->identity.id, r->identity.pk);
    if (!r->mdns) {
        cp_log_printf("stop=listen_or_ready stage=mdns_open errno=%d\n", errno);
        goto done;
    }
    if (!wm_control_configure(r->mdns, r->gate, r->token, r->device_id)) {
        cp_log_puts("stop=listen_or_ready stage=mdns_control_configure");
        goto done;
    }
    if (host->session->listening &&
        !host->session->listening(host->session->context, r->port, r->identity.pk,
                                  sizeof(r->identity.pk))) {
        goto done;
    }
    if (!host->session->event(host->session->context, WR_SESSION_LISTENING)) {
        goto done;
    }
    r->coverart = carplay_coverart_start(r->provider);
    r->cluster = carplay_cluster_start();
    if (!r->cluster) {
        cp_log_puts("cluster stage=start_failed reason=allocation");
    }
    cp_log_puts("receiver_listener=ready");
    r->latency.report_at_ns = airplay_clock_now_ns();
    while (!receiver_stopping(r) && !wr_lifetime_expired(r->deadline, airplay_clock_now_ms())) {
        uint64_t loop_ns = airplay_clock_now_ns();
        rx_latency_loop(&r->latency, loop_ns);
        receiver_latency_mark(r, RX_LATENCY_REPORT);
        if (rx_latency_due(&r->latency, loop_ns)) {
            receiver_latency_report(r, loop_ns);
        }
        receiver_latency_mark(r, RX_LATENCY_NATIVE);
        fd_set rd, wr;
        int max = -1, rc, fds[9], i;
        struct timeval wait = {1, 0};
        /* A whole TEARDOWN drains its reply while closing; that is not an
         * authorization loss. */
        if (r->control.fd >= 0 && !cp_session_closing(&r->core.lifetime) && !authorised(r)) {
            cp_log_puts("bluetooth_handoff=release reason=authorization_revoked");
            session_close(r);
        }
        if (!native_manager_tick(r)) {
            /* A failed managed attempt ends this receiver process. */
            session_close(r);
            goto done;
        }
        receiver_latency_mark(r, RX_LATENCY_STARTUP);
        if (!startup_service_tick(r)) {
            status = 1;
            goto done;
        }
        receiver_latency_mark(r, RX_LATENCY_SAP);
        if (!sap_tick(r, airplay_clock_now_ms())) {
            session_close(r);
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_MDNS_TICK);
        unsigned advertise = authorised(r) && handshake_permitted(r);
        wm_tick(r->mdns, advertise, airplay_clock_now_ms());
        wm_control_tick(r->mdns, advertise,
                        r->control.fd >= 0 || cp_phase_authenticated(r->core.lifetime.phase),
                        airplay_clock_now_ms());
        wait.tv_sec = 0;
        wait.tv_usec = RX_NATIVE_TICK_MS * 1000u;
        if (r->sap_job.started) {
            wait.tv_sec = 0;
            wait.tv_usec = RX_SAP_JOB_TICK_MS * 1000u;
        }
        receiver_latency_mark(r, RX_LATENCY_TEARDOWN);
        if (cp_session_closing(&r->core.lifetime)) {
            fd_set drain, drain_read;
            struct timeval drain_wait = {0, 10000};
            int drain_max = r->control.fd;
            int drain_ok = 1;
            FD_ZERO(&drain);
            FD_ZERO(&drain_read);
            if (cp_channel_pending(&r->control)) {
                FD_SET(r->control.fd, &drain);
            }
            if (r->data_opened && r->event.fd >= 0 && !r->app.scheduler.stop_done) {
                drain_ok = application_tick(r);
                if (cp_channel_pending(&r->event)) {
                    FD_SET(r->event.fd, &drain);
                }
                FD_SET(r->event.fd, &drain_read);
                if (r->event.fd > drain_max) {
                    drain_max = r->event.fd;
                }
                if (r->data_fd >= 0) {
                    FD_SET(r->data_fd, &drain_read);
                    if (r->data_fd > drain_max) {
                        drain_max = r->data_fd;
                    }
                }
            } else {
                r->app.scheduler.stop_done = 1;
            }
            rc = select(drain_max + 1, &drain_read, &drain, NULL, &drain_wait);
            if (rc > 0 && r->data_fd >= 0 && FD_ISSET(r->data_fd, &drain_read)) {
                unsigned char incoming[IAP2_NETWORK_FRAME];
                ssize_t received = recv(r->data_fd, incoming, sizeof(incoming), 0);
                if (received > 0) {
                    drain_ok = drain_ok && iap2_tunnel_feed(&r->tunnel, incoming, (size_t)received);
                } else if (!received ||
                           (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
                    drain_ok = 0;
                }
            }
            if (rc > 0 && r->event.fd >= 0 && FD_ISSET(r->event.fd, &drain_read)) {
                drain_ok = drain_ok && read_channel(r, &r->event);
            }
            if (rc > 0 && r->event.fd >= 0 && FD_ISSET(r->event.fd, &drain)) {
                drain_ok = drain_ok && flush_channel(r, &r->event);
            }
            if (!drain_ok || (rc < 0 && errno != EINTR)) {
                cp_log_puts("teardown scope=session reason=select_error result=closed "
                            "delivery=unconfirmed");
                session_close(r);
            } else if (rc > 0 && FD_ISSET(r->control.fd, &drain) &&
                       !flush_channel(r, &r->control)) {
                connection_failure_diagnostic(r, "teardown_write_failure");
                cp_log_puts(
                    "teardown scope=session reason=send_error result=closed delivery=unconfirmed");
                session_close(r);
            } else {
                teardown_finish_if_drained(r);
            }
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_HANDOFF);
        bt_handoff_child_poll(&r->handoff_child, airplay_clock_now_ms());
        receiver_latency_mark(r, RX_LATENCY_TIMING_SEND);
        wlan_timing_request(r);
        receiver_latency_mark(r, RX_LATENCY_AUDIO);
        wireless_audio_tick(r);
        if (!wireless_buffered_tick(r) || !playback_tick(r) || !audio_setup_complete(r) ||
            (!r->buffered.pending && r->control.fd >= 0 && !process_input(r, &r->control))) {
            session_close(r);
            continue;
        }
        if (r->audio[RX_AUDIO_MAIN].state.active || r->audio[RX_AUDIO_ALT].state.active ||
            r->audio[RX_AUDIO_MEDIA].state.active || r->audio_service.pid > 0) {
            wait.tv_sec = 0;
            wait.tv_usec = RX_AUDIO_TICK_MS * 1000u;
        }
        if (r->app.vehicle.epoch &&
            (r->app.vehicle.status_requested || r->app.vehicle.location_requested) &&
            (wait.tv_sec || wait.tv_usec > CM_VEHICLE_SAMPLE_INTERVAL_MS * 1000L)) {
            wait.tv_sec = 0;
            wait.tv_usec = CM_VEHICLE_SAMPLE_INTERVAL_MS * 1000L;
        }
        receiver_latency_mark(r, RX_LATENCY_VIDEO);
        if (!wireless_video_tick(r, airplay_clock_now_ms())) {
            session_close(r);
            continue;
        }
        if (wireless_video_has_pending_close(r) &&
            (wait.tv_sec || wait.tv_usec > (long)RX_VIDEO_OWNER_CLOSE_TICK_MS * 1000)) {
            wait.tv_sec = 0;
            wait.tv_usec = RX_VIDEO_OWNER_CLOSE_TICK_MS * 1000u;
        }
        receiver_latency_mark(r, RX_LATENCY_RESOURCE);
        if (!wlan_hmi_tick(r, airplay_clock_now_ms())) {
            session_close(r);
            if (r->provider && dsicarplay_failed(r->provider)) {
                goto done;
            }
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_PRESELECT);
        if (r->core.events.exhausted) {
            session_close(r);
            continue;
        }
        if (r->core.screen[RX_SCREEN_MAIN].owner >= 0 ||
            r->core.screen[RX_SCREEN_CLUSTER].owner >= 0) {
            wait.tv_sec = 0;
            wait.tv_usec = 10000;
        }
        if (r->mfi_active || r->data_fd >= 0) {
            wait.tv_sec = 0;
            wait.tv_usec = 10000;
        }
        if (r->core.hmi.media_release_at) {
            uint64_t now_ms = airplay_clock_now_ms();
            uint64_t remaining_ms =
                r->core.hmi.media_release_at > now_ms ? r->core.hmi.media_release_at - now_ms : 0;
            if (remaining_ms && (wait.tv_sec || wait.tv_usec > (long)remaining_ms * 1000)) {
                wait.tv_sec = 0;
                wait.tv_usec = (long)remaining_ms * 1000;
            }
        }
        if (r->mfi_active && r->data_fd < 0) {
            (void)application_tick(r);
        }
        FD_ZERO(&rd);
        FD_ZERO(&wr);
        fds[0] = r->listener;
        fds[1] = r->control.fd;
        fds[2] = r->event_listener;
        fds[3] = r->event.fd;
        fds[4] = r->data_listener;
        fds[5] = r->data_fd;
        fds[6] = r->provider ? dsicarplay_wakeup(r->provider) : -1;
        fds[7] = r->settings_listener;
        fds[8] = r->settings_fd;
        for (i = 0; i < 9; i++) {
            if (fds[i] >= 0) {
                if (fds[i] >= FD_SETSIZE) {
                    cp_log_printf("stop=select_fd_limit slot=%d fd=%d limit=%d\n", i, fds[i],
                                  FD_SETSIZE);
                    goto done;
                }
                /* Apply settings backpressure without stalling iAP or control. */
                if (i != 8 || r->settings_tx_used == r->settings_tx_sent) {
                    FD_SET(fds[i], &rd);
                }
                if (fds[i] > max) {
                    max = fds[i];
                }
            }
        }

        (void)wm_select(r->mdns, &rd, &max);
        wm_control_select(r->mdns, &rd, &wr, &max);
        if (r->timing_fd >= 0) {
            if (r->timing_fd >= FD_SETSIZE) {
                cp_log_printf("stop=select_fd_limit channel=timing fd=%d limit=%d\n", r->timing_fd,
                              FD_SETSIZE);
                goto done;
            }
            FD_SET(r->timing_fd, &rd);
            if (r->timing_fd > max) {
                max = r->timing_fd;
            }
        }
        if (r->control.fd >= 0 && r->control.tx_n > r->control.tx_at) {
            FD_SET(r->control.fd, &wr);
        }
        if (r->event.fd >= 0 && r->event.tx_n > r->event.tx_at) {
            FD_SET(r->event.fd, &wr);
        }
        if (r->settings_fd >= 0 && r->settings_tx_used > r->settings_tx_sent) {
            FD_SET(r->settings_fd, &wr);
        }
        receiver_latency_mark(r, RX_LATENCY_SELECT);
        rc = select(max + 1, &rd, &wr, NULL, &wait);
        receiver_latency_mark(r, RX_LATENCY_WAKE);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            cp_log_printf("stop=select errno=%d\n", errno);
            goto done;
        }

        if (fds[6] >= 0 && FD_ISSET(fds[6], &rd)) {
            dsicarplay_drain(r->provider);
        }
        receiver_latency_mark(r, RX_LATENCY_MDNS_IO);
        wm_process(r->mdns, &rd);
        wm_control_process(r->mdns, &rd, &wr,
                           !authorised(r) || !handshake_permitted(r) || r->control.fd >= 0 ||
                               FD_ISSET(r->listener, &rd));
        receiver_latency_mark(r, RX_LATENCY_ACCEPT);
        if (FD_ISSET(r->listener, &rd)) {
            int fd = accept_peer(r, r->listener, 1);
            if (fd >= 0) {
                if (r->control.fd >= 0) {
                    close(fd);
                } else {
                    control_connected(r, fd);
                }
            }
        }
        receiver_latency_mark(r, RX_LATENCY_CONTROL_READ);
        control_read_and_expire(r, &rd);
        if (cp_session_closing(&r->core.lifetime)) {
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_CONTROL_WRITE);
        if (r->control.fd >= 0 && FD_ISSET(r->control.fd, &wr) && !flush_channel(r, &r->control)) {
            connection_failure_diagnostic(r, "control_write_failure");
            session_close(r);
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_EVENT_ACCEPT);
        if (r->event_listener >= 0 && FD_ISSET(r->event_listener, &rd)) {
            int fd = accept_peer(r, r->event_listener, 0);
            if (fd >= 0) {
                unsigned char read[32], write[32];
                if (!event_socket_setup(fd)) {
                    close(fd);
                    session_close(r);
                    continue;
                }
                r->event.fd = fd;
                close_fd(&r->event_listener);
                crypto_hkdf_sha512_32(r->verify.shared, "Events-Salt", "Events-Read-Encryption-Key",
                                      read);
                crypto_hkdf_sha512_32(r->verify.shared, "Events-Salt",
                                      "Events-Write-Encryption-Key", write);
                cp_channel_secure(&r->event, read, write);
                crypto_wipe(read, 32);
                crypto_wipe(write, 32);
                cp_log_puts("event_connected=1");
                session_transport_diagnostic(r, "event_connected");
            }
        }
        receiver_latency_mark(r, RX_LATENCY_EVENT_READ);
        if (r->event.fd >= 0 && FD_ISSET(r->event.fd, &rd) && !read_channel(r, &r->event)) {
            connection_failure_diagnostic(r, "event_read_failure");
            cp_log_puts("event_closed_or_invalid=1");
            session_close(r);
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_EVENT_WRITE);
        if (r->event.fd >= 0 && FD_ISSET(r->event.fd, &wr) && !flush_channel(r, &r->event)) {
            connection_failure_diagnostic(r, "event_write_failure");
            session_close(r);
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_IAP_READ);
        if (r->data_listener >= 0 && FD_ISSET(r->data_listener, &rd)) {
            int fd = accept_peer(r, r->data_listener, 0);
            if (fd >= 0) {
                r->data_fd = fd;
                close_fd(&r->data_listener);
                cp_log_puts("type130_connected=1");
            }
        }
        if (r->data_fd >= 0 && FD_ISSET(r->data_fd, &rd)) {
            ssize_t n = recv(r->data_fd, r->scratch, sizeof(r->scratch), 0);
            if (n > 0) {
                if (!iap2_tunnel_feed(&r->tunnel, r->scratch, (size_t)n)) {
                    cp_log_puts("type130_auth_or_frame_error=1");
                    session_close(r);
                }
            } else if (!n) {
                cp_log_printf("type130_eof_complete=%d\n", iap2_tunnel_finish(&r->tunnel));
                session_close(r);
            } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                cp_log_printf("type130_read_failed errno=%d\n", errno);
                session_close(r);
            }
        }

        if (r->settings_listener >= 0 && FD_ISSET(r->settings_listener, &rd)) {
            int fd = accept_peer(r, r->settings_listener, 0);
            if (fd >= 0) {
                r->settings_fd = fd;
                close_fd(&r->settings_listener);
                cp_log_puts("settings_stream=connected");
            }
        }
        if (r->settings_fd >= 0 && FD_ISSET(r->settings_fd, &rd)) {
            ssize_t n = recv(r->settings_fd, r->scratch, RX_SETTINGS_READ_BYTES, 0);
            if (n > 0) {
                if (!ap_video_settings_feed(&r->settings, r->scratch, (size_t)n, settings_output,
                                            r)) {
                    cp_log_puts("settings_stream=closed reason=authentication_framing_or_queue");
                    settings_close(r);
                }
            } else if (!n || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
                cp_log_printf("settings_stream=closed reason=%s complete=%u\n",
                              n ? "read_error" : "eof", ap_video_settings_complete(&r->settings));
                settings_close(r);
            }
        }
        if (r->settings_fd >= 0 && FD_ISSET(r->settings_fd, &wr)) {
            size_t moved;
            int error;
            enum cp_io result =
                cp_io_send(r->settings_fd, r->settings_tx + r->settings_tx_sent,
                           r->settings_tx_used - r->settings_tx_sent, 0, &moved, &error);
            if (result == CP_IO_DONE) {
                r->settings_tx_sent += moved;
                if (r->settings_tx_sent == r->settings_tx_used) {
                    r->settings_tx_sent = r->settings_tx_used = 0;
                }
            } else if (result != CP_IO_AGAIN) {
                cp_log_printf("settings_stream=closed reason=write_error errno=%d\n", error);
                settings_close(r);
            }
        }

        receiver_latency_mark(r, RX_LATENCY_TIMING_READ);
        if (r->timing_fd >= 0 && FD_ISSET(r->timing_fd, &rd)) {
            wlan_timing_receive(r);
        }
        if (r->core.events.exhausted) {
            session_close(r);
            continue;
        }
        receiver_latency_mark(r, RX_LATENCY_APPLICATION);
        if (!application_tick(r)) {
            cp_log_puts("event_iap_send_failed=1");
            session_close(r);
        }
        transport_idle_diagnostic(r);
        if (r->terminate && r->control.tx_n == r->control.tx_at) {
            break;
        }
    }
    cp_log_printf("receiver_exit reason=%s mono_ms=%llu\n",
                  receiver_stopping(r) ? "owner_stop"
                  : r->terminate       ? "peer_teardown"
                                       : "lifetime_deadline",
                  (unsigned long long)airplay_clock_now_ms());
    status = 0;
done:
    if (r->latency.loop_at_ns) {
        uint64_t end_ns = airplay_clock_now_ns();
        rx_latency_loop(&r->latency, end_ns);
        receiver_latency_mark(r, RX_LATENCY_REPORT);
        receiver_latency_report(r, end_ns);
    }
    r->terminate = 1; /* Final shutdown releases the attempt and its service gate. */
    wm_close(r->mdns);
    cp_log_printf("network_evidence tcp_attempts=%u\n", r->tcp_attempts);
    cp_log_printf("receiver_end clients=%u iap_deliveries=%u media_requested=%u status=%d\n",
                  r->clients, r->received_iap, r->media_requested, status);
    session_close(r);
    /* Final process shutdown only: ordinary stream close/reap is nonblocking.
     * No audio worker may outlive this provider without a bounded kill/reap. */
    {
        uint64_t end = airplay_clock_now_ms() + WAI_CLOSE_MS * 2u;
        unsigned running;
        do {
            struct timespec pause = {0, WAI_TICK_MS * 1000000u};
            wireless_audio_tick(r);
            running = 0;
            if (r->audio_service.pid > 0) {
                ++running;
            }
            if (running) {
                nanosleep(&pause, NULL);
            }
        } while (running && airplay_clock_now_ms() < end);
        if (running) {
            cp_log_printf("audio_cleanup reap_deadline=1 children=%u\n", running);
        }
    }
    carplay_coverart_stop(r->coverart);
    r->coverart = NULL;
    carplay_cluster_stop(r->cluster);
    r->cluster = NULL;
    bt_handoff_child_finish(&r->handoff_child);
    close_fd(&r->listener);

    while (r->mfi_active || r->sap_job.started) {
        struct timespec pause = {0, 10000000};
        (void)application_tick(r);
        (void)sap_tick(r, airplay_clock_now_ms());
        if (r->mfi_active || r->sap_job.started) {
            nanosleep(&pause, NULL);
        }
    }
    mfi_auth_job_clear(&r->mfi_job);
    if (!wr_instance_release(&r->instance)) {
        cp_log_printf("receiver_instance=release_failed errno=%d\n", errno);
    }
    crypto_wipe(r, sizeof(*r));
    free(r);
    return status;
}
int wlan_receiver_run(const struct wlan_receiver_config *config,
                      const struct wlan_receiver_host *host) {
    if (!config || !config->identity_path || !config->peer_path || !config->device_id ||
        !config->token || !config->gate_path || !config->sap_helper || !config->iap_identity_path ||
        !config->iap_helper || !host || !host->stopping || !host->session ||
        !host->session->generation || !host->session->event) {
        return 2;
    }
    if (!host->provider || !dsicarplay_active(host->provider)) {
        return 1;
    }
    return receiver_run(config, host);
}
