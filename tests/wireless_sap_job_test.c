/* Real receiver, encrypted control and CSI1 sockets; self-spawned SAP fixture. */
#include <sys/socket.h>
#include "../src/carplay_manager/session/io.h"
static size_t send_limit;
/* Limits each channel write to exercise partial sends. */
static enum cp_io partial_send(int fd, const void *bytes, size_t size, int flags, size_t *moved,
                         int *error) {
    if (send_limit && size > send_limit)
        size = send_limit;
    return cp_io_send(fd, bytes, size, flags, moved, error);
}
#define cp_io_send partial_send
#include "../src/carplay_manager/session/channel.c"
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#undef cp_io_send

static void pause_ms(unsigned ms) {
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}
static int helper(const char *hex) {
    unsigned variant = (unsigned)strtoul((char[]){hex[2], hex[3], 0}, NULL, 16);
    /* Independent literal SAP1 vector: zero status, BE16 length 40. */
    unsigned char bytes[48] = {'S', 'A', 'P', '1', 0, 0, 0, 40};
    for (unsigned i = 8; i < sizeof(bytes); i++)
        bytes[i] = (unsigned char)i;
    if (variant == 1)
        pause_ms(2200);
    if (variant == 2) {
        pause_ms(10000);
        return 1;
    }
    if (variant == 3)
        bytes[0] = 'X';
    if (variant == 5) {
        assert(write(STDOUT_FILENO, bytes, 5) == 5);
        pause_ms(20);
        assert(write(STDOUT_FILENO, bytes + 5, sizeof(bytes) - 5) == sizeof(bytes) - 5);
    } else if (variant == 6) {
        unsigned char overflow[MFI_HELPER_HEADER_SIZE + MFI_SAP_RESPONSE_MAX + 1] = {0};
        assert(write(STDOUT_FILENO, overflow, sizeof(overflow)) == sizeof(overflow));
    } else
        assert(write(STDOUT_FILENO, bytes, variant == 8 ? 10 : sizeof(bytes)) ==
               (variant == 8 ? 10 : sizeof(bytes)));
    if (variant == 4) {
        close(STDOUT_FILENO);
        pause_ms(3000);
    }
    return variant == 7 ? 1 : 0;
}
static struct ap_record_cipher peer;
static int control_peer;
static void connection(struct receiver *r) {
    int pair[2];
    const unsigned char key[32] = {0};
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(nonblock(pair[0]) && nonblock(pair[1]));
    control_peer = pair[1];
    control_connected(r, pair[0]);
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    r->control.encrypted = 1;
    ap_record_init(&r->control.cipher, key, key);
    ap_record_init(&peer, key, key);
}
static void request(struct receiver *r, unsigned variant, int pipeline) {
    unsigned char plain[512], wire[1024];
    int n = snprintf((char *)plain, sizeof(plain),
                     "POST /auth-setup RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 33\r\n\r\n");
    assert(n > 0);
    memset(plain + n, 0, MFI_SAP_REQUEST_SIZE);
    plain[n] = MFI_SAP_REQUEST_PREFIX;
    plain[n + 1] = (unsigned char)variant;
    n += MFI_SAP_REQUEST_SIZE;
    if (pipeline) {
        const char next[] = "OPTIONS * RTSP/1.0\r\nCSeq: 2\r\nContent-Length: 0\r\n\r\n";
        memcpy(plain + n, next, sizeof(next) - 1);
        n += sizeof(next) - 1;
    }
    size_t sealed;
    assert(ap_record_seal(&peer, plain, (size_t)n, wire, sizeof(wire), &sealed));
    assert(send(control_peer, wire, sealed, 0) == (ssize_t)sealed);
    uint64_t begin = airplay_clock_now_ms();
    assert(read_channel(r, &r->control));
    assert(airplay_clock_now_ms() - begin < RX_NATIVE_TICK_MS);
    assert(r->sap_pending && !r->control.tx_n);
    if (pipeline)
        assert(r->control.input_n); /* OPTIONS waits behind the deferred response. */
}
static void reap(struct receiver *r) {
    uint64_t end = airplay_clock_now_ms() + 1500;
    while (r->sap_job.started && airplay_clock_now_ms() < end) {
        assert(sap_tick(r, airplay_clock_now_ms()));
        pause_ms(5);
    }
    assert(!r->sap_job.started && !r->sap_job.pid);
}
static void cleanup(struct receiver *r) {
    session_close(r);
    reap(r);
    close(control_peer);
}
int main(int argc, char **argv) {
    if (argc == 2 && strlen(argv[1]) == 2 * MFI_SAP_REQUEST_SIZE)
        return helper(argv[1]);
    assert(argc == 1 && argv[0][0] == '/');
    signal(SIGPIPE, SIG_IGN);
    struct receiver *r = calloc(1, sizeof(*r));
    char gate[] = "/tmp/sap-gate.XXXXXX", log_path[] = "/tmp/sap-log.XXXXXX";
    static const char token[] = "0123456789abcdef0123456789abcdef";
    int fd = mkstemp(gate), log = mkstemp(log_path);
    assert(r && fd >= 0 && log >= 0 && !cp_log_start(log, "SAPTEST"));
    assert(write(fd, token, 32) == 32 && write(fd, "\n", 1) == 1);
    close(fd);
    r->gate = gate;
    r->token = token;
    r->sap_helper = argv[0];
    r->control.fd = r->event.fd = r->listener = -1;
    r->event_listener = r->data_listener = r->data_fd = r->timing_fd = -1;
    r->settings_listener = r->settings_fd = -1;
    for (unsigned i = 0; i < RX_SCREEN_COUNT; i++)
        r->core.screen[i].owner = -1;
    r->audio_service.fd = -1;
    bt_handoff_child_init(&r->handoff_child);
    receiver_fixture_host(r, 7);
    /* Slow SAP keeps the event loop live; encrypted reply ordering. */
    connection(r);
    request(r, 1, 1);
    uint64_t end = airplay_clock_now_ms() + 4000;
    while (r->sap_pending && airplay_clock_now_ms() < end) {
        assert(receiver_video_ipc_progress(r));
        assert(sap_tick(r, airplay_clock_now_ms()));
        pause_ms(10);
    }
    assert(!r->sap_pending);
    assert(!r->control.input_n);
    send_limit = 1;
    assert(flush_channel(r, &r->control) && r->control.tx_at == 1);
    send_limit = 0;
    while (r->control.tx_n)
        assert(flush_channel(r, &r->control));
    unsigned char wire[2048], plain[2048];
    ssize_t received = recv(control_peer, wire, sizeof(wire), 0);
    size_t at = 0, total = 0, consumed, n;
    while (at < (size_t)received) {
        assert(ap_record_open(&peer, wire + at, (size_t)received - at, plain + total,
                              sizeof(plain) - total, &consumed, &n) == 1);
        at += consumed;
        total += n;
    }
    struct ap_http_request reply;
    assert(ap_http_parse(plain, total, &reply) == 1 && !strcmp(reply.cseq, "1") &&
           reply.body == 40);
    assert(ap_http_parse(plain + reply.total, total - reply.total, &reply) == 1 &&
           !strcmp(reply.cseq, "2"));
    cleanup(r);
    /* Fragmentation, invalid magic, overflow, nonzero exit and short frame. */
    const unsigned variants[] = {5, 3, 6, 7, 8};
    for (unsigned i = 0; i < sizeof(variants) / sizeof(variants[0]); i++) {
        connection(r);
        request(r, variants[i], 0);
        uint64_t limit = airplay_clock_now_ms() + 1500;
        int ok = 1;
        while (r->sap_pending && ok && airplay_clock_now_ms() < limit) {
            ok = sap_tick(r, airplay_clock_now_ms());
            pause_ms(5);
        }
        assert(variants[i] == 5 ? !r->sap_pending && ok : !ok);
        cleanup(r);
    }
    /* EOF alone is not completion; absolute job deadline cancels live child. */
    connection(r);
    request(r, 4, 0);
    uint64_t limit = airplay_clock_now_ms() + 1000;
    while (!r->sap_job.eof && airplay_clock_now_ms() < limit) {
        assert(sap_tick(r, airplay_clock_now_ms()));
        pause_ms(5);
    }
    assert(r->sap_job.eof && r->sap_pending && r->sap_job.pid > 0 && !r->control.tx_n);
    assert(!sap_tick(r, r->sap_job.start_ms + MFI_SAP_JOB_TIMEOUT_MS));
    cleanup(r);
    /* Existing native startup deadline wins while SAP is pending. */
    connection(r);
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r));
    cm_native_session_begin(&r->native, r->host->session->generation);
    request(r, 2, 0);
    r->native.configured = 1;
    r->native.start_deadline = airplay_clock_now_ms();
    assert(!startup_service_tick(r) && r->terminate);
    session_close(r);
    assert(!r->sap_pending && r->control.fd < 0 && !r->native.start_deadline);
    cleanup(r);
    receiver_fixture_platform_stop(r);
    r->terminate = 0;
    /* Old control epoch or SI generation never receives a deferred reply. */
    for (unsigned stale_generation = 0; stale_generation < 2; stale_generation++) {
        connection(r);
        request(r, 0, 0);
        if (stale_generation)
            ++((struct wlan_receiver_session *)r->host->session)->generation;
        else
            ++r->control_epoch;
        limit = airplay_clock_now_ms() + 1000;
        while (r->sap_pending && airplay_clock_now_ms() < limit) {
            assert(sap_tick(r, airplay_clock_now_ms()));
            pause_ms(5);
        }
        assert(!r->sap_pending && !r->control.tx_n);
        cleanup(r);
    }
    /* Peer EOF cancels immediately; fresh connection uses a new epoch. */
    connection(r);
    request(r, 2, 0);
    uint64_t epoch = r->control_epoch;
    close(control_peer);
    control_peer = -1;
    assert(!read_channel(r, &r->control));
    session_close(r);
    assert(!r->sap_pending);
    reap(r);
    connection(r);
    assert(r->control_epoch > epoch);
    request(r, 0, 0);
    limit = airplay_clock_now_ms() + 1000;
    while (r->sap_pending && airplay_clock_now_ms() < limit) {
        assert(sap_tick(r, airplay_clock_now_ms()));
        pause_ms(5);
    }
    assert(!r->sap_pending && r->control.tx_n);
    cleanup(r);
    cp_log_stop();
    close(log);
    unlink(log_path);
    unlink(gate);
    free(r);
    puts("SAP job: slow helper/live heartbeat, encrypted ordered replies, fragmentation, malformed "
         "output, EOF/exit, deadline, startup cancellation, stale epoch and reconnect "
         "PASS");
    return 0;
}
