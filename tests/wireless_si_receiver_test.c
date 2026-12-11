#include <sys/socket.h>
#include "../src/carplay_manager/session/io.h"
static size_t test_send_limit;
/* Limits each channel write to exercise partial sends. */
static enum cp_io test_send(int fd, const void *bytes, size_t size, int flags, size_t *moved,
                         int *error) {
    if (test_send_limit && size > test_send_limit)
        size = test_send_limit;
    return cp_io_send(fd, bytes, size, flags, moved, error);
}
#define cp_io_send test_send
#include "../src/carplay_manager/session/channel.c"
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#undef cp_io_send
#include <sys/un.h>

static int write_record(const char *path, const unsigned char *bytes, size_t size) {
    FILE *file = fopen(path, "wb");
    int ok;
    assert(file);
    ok = fwrite(bytes, 1, size, file) == size;
    return fclose(file) == 0 && ok;
}

static int queued_control_client(unsigned port, int listener) {
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((uint16_t)port);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
    fd_set ready;
    struct timeval wait = {1, 0};
    FD_ZERO(&ready);
    FD_SET(listener, &ready);
    assert(select(listener + 1, &ready, NULL, NULL, &wait) == 1);
    return fd;
}
static unsigned managed_starts;
static int managed_event(void *context, enum wlan_receiver_event event) {
    (void)context;
    assert(event == WR_SESSION_STARTED);
    ++managed_starts;
    return 1;
}
static void managed_wifi_handoff(struct dsicarplay_provider *dsi, const char *gate,
                                 const char *token) {
    struct receiver *r = calloc(1, sizeof(*r));
    const struct wlan_receiver_session session = {93, managed_event, NULL, NULL};
    const struct wlan_receiver_host host = {receiver_fixture_stopping, NULL, dsi, getpid(),
                                            &session};
    int sockets[2];
    assert(r && !socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    r->host = &host;
    receiver_fixture_platform_set(r, dsi);
    r->gate = gate;
    r->token = token;
    r->authorization_owner = getpid();
    r->control.fd = sockets[0];
    r->event.fd = sockets[1];
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->control.encrypted = r->native.configured = 1;
    assert(authorised(r));
    assert(native_manager_tick(r) && !managed_starts); /* No RECORD delivery. */
    r->core.record.delivered = 1;
    r->core.record.delivered_at = airplay_clock_now_ms();
    assert(native_manager_tick(r) && !managed_starts); /* Event encryption missing. */
    r->event.encrypted = 1;
    assert(native_manager_tick(r) && managed_starts == 1 && r->owner_session_started);
    assert(!unlink(gate));
    r->authorization_owner = -1;
    assert(authorised(r) && native_manager_tick(r) && managed_starts == 1);
    r->core.lifetime.phase = CP_PHASE_CONNECTED;
    assert(!authorised(r));
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->control.encrypted = 0;
    assert(!authorised(r));
    r->control.encrypted = 1;
    r->core.lifetime.phase = CP_PHASE_CLOSING;
    assert(!authorised(r));
    r->core.lifetime.phase = CP_PHASE_SESSION;
    assert(!close(r->control.fd));
    r->control.fd = -1;
    assert(!authorised(r)); /* The transfer never admits a replacement session. */
    assert(!close(r->event.fd));
    free(r);
}
#define MANAGED_GENERATION 5u
#define CONFIGURATION_GENERATION 17u
/* One managed attempt: a fresh generation after the previous process ended. */
static void begin_attempt(struct receiver *r, struct wlan_receiver_session *session,
                          uint64_t generation) {
    struct dm_configuration config = {0};
    uint64_t previous = session->generation;
    r->terminate = r->owner_session_started = 0;
    r->event_listener = r->data_listener = r->data_fd = r->timing_fd = r->listener = -1;
    r->settings_listener = r->settings_fd = -1;
    r->audio_service.fd = -1;
    for (unsigned i = 0; i < RX_SCREEN_COUNT; i++) {
        r->core.screen[i].owner = -1;
    }
    session->generation = generation;
    dsicarplay_attempt_begin(receiver_fixture_dsi(r), generation);
    config.resolution = DM_RESOLUTION_1024;
    config.width = DM_PRESET_1024_WIDTH;
    config.height = DM_PRESET_1024_HEIGHT;
    config.input_features = DM_INPUT_KNOB;
    if (previous != generation) {
        assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), CONFIGURATION_GENERATION,
                                            previous, &config) == WD_ERR_STALE_GENERATION);
    }
    assert(startup_service_tick(r) && !r->native.configured); /* No configuration yet. */
    assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), CONFIGURATION_GENERATION,
                                        generation, &config) == WD_OK);
    assert(startup_service_tick(r) && r->native.configured && r->native.start_deadline);
}
static void open_control(struct receiver *r, int control[2]) {
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    r->control.fd = control[0];
    r->event.fd = dup(control[0]);
    assert(r->event.fd >= 0);
    r->core.lifetime.phase = CP_PHASE_SESSION;
    r->event.encrypted = r->control.encrypted = 1;
}
int main(void) {
    char directory[] = "/tmp/siw-receiver-XXXXXX", gate[512];
    const char token[] = "0123456789abcdef0123456789abcdef";
    struct receiver *r = calloc(1, sizeof(*r));
    struct wlan_receiver_session session = {MANAGED_GENERATION, managed_event, NULL, NULL};
    struct wlan_receiver_host host = {receiver_fixture_stopping, NULL, NULL, getpid(), &session};
    assert(r && mkdtemp(directory));
    r->host = &host;
    char log_path[512];
    assert(snprintf(log_path, sizeof(log_path), "%s/receiver.log", directory) > 0);
    int log_fd = open(log_path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(log_fd >= 0 && !cp_log_start(log_fd, "receiver-test"));
    {
        int sockets[2];
        unsigned char bytes[32] = {0};
        struct ap_http_request reply = {0};
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
        r->event.fd = sockets[0];
        r->iap_helper = "/synthetic/helper";
        r->net_sent = r->core.events.transaction[CP_EVENT_TUNNEL].pending = 1;
        r->core.events.transaction[CP_EVENT_TUNNEL].write_end = 14;
        r->app.tx_n = 6;
        r->app.tx_kind = 1; /* Detection marker, before any subscriptions. */
        r->app.pending_at = r->app.now = r->app.start = airplay_clock_now_ms();
        assert(cp_channel_queue(&r->event, bytes, 20));
        test_send_limit = 7;
        assert(flush_channel(r, &r->event));
        assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending && r->app.tx_n &&
               !r->app.marker_sent);
        /* Compaction and a later command must not move the iAP boundary. */
        assert(cp_channel_queue(&r->event, bytes, 3));
        assert(flush_channel(r, &r->event));
        assert(!r->core.events.transaction[CP_EVENT_TUNNEL].pending && !r->app.tx_n &&
               r->app.marker_sent);
        assert(r->event.tx_n - r->event.tx_at == 9);
        strcpy(reply.method, "RTSP/1.0");
        reply.response = 1;
        strcpy(reply.path, "500");
        r->core.events.transaction[CP_EVENT_TUNNEL].pending = 2;
        r->core.events.transaction[CP_EVENT_COMMAND].pending = 3;
        assert(handle_peer_response(r, &r->event, &reply));
        assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending == 2 &&
               r->core.events.transaction[CP_EVENT_COMMAND].pending == 3);
        strcpy(reply.cseq, "1");
        assert(handle_peer_response(r, &r->event, &reply));
        assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending == 2 &&
               r->core.events.transaction[CP_EVENT_COMMAND].pending == 3);
        assert(!handle_peer_response(r, &r->control, &reply));
        r->core.events.transaction[CP_EVENT_TUNNEL].pending = 0;
        r->core.events.transaction[CP_EVENT_COMMAND].write_end = 20;
        r->core.hmi.kind = DM_COMMAND_BUTTON;
        assert(flush_channel(r, &r->event));
        assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
        r->core.events.transaction[CP_EVENT_VIDEO].pending = 4;
        r->core.events.transaction[CP_EVENT_VIDEO].write_end = 23;
        assert(handle_peer_response(r, &r->event, &reply));
        assert(r->core.events.transaction[CP_EVENT_VIDEO].pending == 4);
        assert(flush_channel(r, &r->event));
        assert(!r->core.events.transaction[CP_EVENT_VIDEO].pending);
        close(sockets[0]);
        close(sockets[1]);
        test_send_limit = 0;
        memset(r, 0, sizeof(*r));
        r->host = &host;
    }
    {
        int sockets[2];
        struct ap_http_request request = {0};
        unsigned char trailing[3] = {0};
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
        r->control.fd = sockets[0];
        r->core.lifetime.phase = CP_PHASE_SESSION;
        strcpy(request.cseq, "3");
        strcpy(request.method, AP_HTTP_METHOD_RECORD);
        assert(handle_session(r, &r->control, &request, NULL));
        assert(r->core.record.accepted && !r->core.record.delivered);
        uint64_t boundary = r->core.record.write_end;
        test_send_limit = 7;
        assert(flush_channel(r, &r->control));
        assert(!r->core.record.delivered);
        assert(cp_channel_queue(&r->control, trailing, sizeof(trailing)));
        assert(r->core.record.write_end == boundary);
        while (r->control.diagnostic.tx_bytes < boundary) {
            assert(flush_channel(r, &r->control));
        }
        assert(r->core.record.delivered && r->core.record.delivered_at);
        close(sockets[0]);
        close(sockets[1]);
        test_send_limit = 0;
        memset(r, 0, sizeof(*r));
        r->host = &host;
    }
    {
        struct ap_http_request reply = {0};
        const char *sequences[] = {"", "0", "2junk", "3", "2"};
        strcpy(reply.method, AP_HTTP_RTSP_VERSION);
        r->core.events.transaction[CP_EVENT_TUNNEL].pending = 2;
        r->core.events.transaction[CP_EVENT_VIDEO].pending = 3;
        for (unsigned status = 0; status < 2; status++) {
            strcpy(reply.path, status ? "500" : AP_HTTP_STATUS_OK);
            for (unsigned i = 0; i < sizeof(sequences) / sizeof(sequences[0]); i++) {
                strcpy(reply.cseq, sequences[i]);
                assert(handle_peer_response(r, &r->event, &reply));
                assert(r->core.events.transaction[CP_EVENT_TUNNEL].pending == 2 &&
                       r->core.events.transaction[CP_EVENT_VIDEO].pending == 3);
                assert(!handle_peer_response(r, &r->control, &reply));
            }
        }
        assert(r->event_response == 10);
        r->core.events.transaction[CP_EVENT_TUNNEL].pending =
            r->core.events.transaction[CP_EVENT_VIDEO].pending = r->event_response = 0;
        assert(handle_peer_response(r, &r->event, &reply)); /* No pending command. */
        r->event_response = 0;
    }
    assert(snprintf(gate, sizeof(gate), "%s/gate", directory) > 0);
    r->token = token;
    r->gate = gate;
    /* Only the live gate and its BT owner authorize; no saved rows or cache. */
    assert(write_record(gate, (const unsigned char *)"0123456789abcdef0123456789abcdef\n", 33));
    r->authorization_owner = 1;
    assert(!authorised(r)); /* init is never an authorizing BT owner */
    r->authorization_owner = getpid();
    assert(authorised(r));
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r));
    host.provider = r->provider;
    strcpy(r->device_id, "02:00:00:00:00:01");
    strcpy(r->info_bluetooth_id, r->device_id);
    assert(carplay_info_identity(&r->writer, r->device_id, &r->info_n));
    memcpy(r->info, r->writer.bytes, r->info_n);
    begin_attempt(r, &session, MANAGED_GENERATION);
    int control[2];
    open_control(r, control);
    struct ap_http_request request = {0};
    strcpy(request.cseq, "4");
    strcpy(request.method, AP_HTTP_METHOD_RECORD);
    assert(handle_session(r, &r->control, &request, NULL));
    assert(native_manager_tick(r) && !managed_starts); /* Queued RECORD is not delivery. */
    test_send_limit = 7;
    assert(flush_channel(r, &r->control) && !r->core.record.delivered);
    assert(native_manager_tick(r) && !managed_starts);
    while (!r->core.record.delivered) {
        assert(flush_channel(r, &r->control));
    }
    test_send_limit = 0;
    /* On-time delivery can be processed after the startup deadline. */
    r->native.start_deadline = r->core.record.delivered_at;
    r->control.encrypted = 0;
    assert(native_manager_tick(r) && !managed_starts);
    r->control.encrypted = 1;
    r->native.configured = 0;
    assert(native_manager_tick(r) && !managed_starts);
    r->native.configured = 1;
    r->app.error = IAP2_NETWORK_ERROR_SEND_ACK_TIMEOUT;
    assert(native_manager_tick(r) && !managed_starts); /* Known protocol error cannot start. */
    r->app.error = IAP2_NETWORK_ERROR_NONE;
    assert(!r->app.core.identify_accepted && !r->app.core.auth_success && !r->app.ready);
    assert(native_manager_tick(r) && managed_starts == 1 && r->owner_session_started &&
           !r->native.start_deadline);
    assert(startup_service_tick(r) && !r->terminate);      /* Authentication still pending. */
    assert(native_manager_tick(r) && managed_starts == 1); /* STARTED once. */
    /* Network protocol failure after STARTED ends this receiver process. */
    r->data_fd = dup(control[0]);
    /* Independent literal AuthenticationFailed CSM, through the real core. */
    const unsigned char rejected[] = {'@', '@', 0, 6, 0xaa, 0x04};
    iap2_core_init(&r->app.core, IAP2_CORE_CONTROL | IAP2_CORE_AUTH | IAP2_CORE_NETWORK);
    assert(!iap2_core_handle_control_message(&r->app.core, rejected, sizeof(rejected)));
    assert(wlan_iap2_tunnel_error_code(&r->app) == IAP2_CORE_ERROR_AUTHENTICATION_REJECTED);
    assert(!application_tick(r));
    session_close(r);
    close(control[1]);
    assert(r->terminate && !r->native.configured && r->control.fd < 0);
    assert(native_manager_tick(r) && managed_starts == 1);
    /* The next process gets a new generation; the old one stays stale. A
     * late delivered RECORD cannot turn a timed-out attempt into STARTED. */
    begin_attempt(r, &session, MANAGED_GENERATION + 1);
    open_control(r, control);
    strcpy(request.method, AP_HTTP_METHOD_RECORD);
    assert(handle_session(r, &r->control, &request, NULL));
    assert(flush_channel(r, &r->control) && r->core.record.delivered_at);
    r->native.start_deadline = r->core.record.delivered_at - 1;
    assert(native_manager_tick(r) && managed_starts == 1);
    assert(!startup_service_tick(r) && r->terminate && !r->owner_session_started);
    session_close(r); /* receiver_run's final cleanup */
    close(control[1]);
    assert(!r->native.configured);
    /* Real localhost accept backlog: an already readable listener is accepted
     * while the current gate is open. Expiry ends the attempt before the main
     * loop accepts again; the closed gate rejects a second queued socket. No
     * sleeps or extension of the startup budget, and TCP alone never starts. */
    begin_attempt(r, &session, MANAGED_GENERATION + 2);
    r->bind_address.s_addr = htonl(INADDR_LOOPBACK);
    unsigned tcp_port = 0;
    r->listener = receiver_listen_on(r, &tcp_port, 0, 0);
    assert(r->listener >= 0);
    int client = queued_control_client(tcp_port, r->listener);
    int accepted = accept_peer(r, r->listener, 1);
    assert(accepted >= 0 && !r->owner_session_started);
    close(accepted);
    close(client);
    client = queued_control_client(tcp_port, r->listener);
    r->native.start_deadline = airplay_clock_now_ms() - 1;
    assert(!startup_service_tick(r) && r->terminate);
    session_close(r);
    assert(!r->native.configured && accept_peer(r, r->listener, 1) < 0);
    assert(authorised(r)); /* Authorization survives; service gate does not. */
    close(client);
    close(r->listener);
    r->listener = -1;
    assert(managed_starts == 1);
    managed_starts = 0;
    managed_wifi_handoff(receiver_fixture_dsi(r), gate, token);
    unlink(gate);
    cp_log_stop();
    char log_bytes[32768] = {0};
    assert(lseek(log_fd, 0, SEEK_SET) == 0);
    assert(read(log_fd, log_bytes, sizeof(log_bytes) - 1) > 0);
    assert(strstr(log_bytes, "result=accepted reason=ok authorized=1 handshake_permitted=1"));
    assert(strstr(log_bytes, "result=rejected reason=service_gate_closed authorized=1 "
                             "handshake_permitted=0"));
    close(log_fd);
    unlink(log_path);
    rmdir(directory);
    receiver_fixture_platform_stop(r);
    free(r);
    return 0;
}
