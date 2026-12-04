/* Exercise the production scheduler with a transport accepting one datagram
 * per drain, as a small QNX IPC queue can do. No audio or HU connection. */
#define wai_send status_test_send
#define main status_test_service_main
#include "../src/carplay_audio_service/carplay_audio_service.c"
#undef main
#undef wai_send
#include <assert.h>
#include <stdio.h>
static unsigned budget, calls;
static struct wai_message sent;
int status_test_send(int fd, const struct wai_message *message) {
    (void)fd;
    ++calls;
    if (!budget) {
        return 0;
    }
    --budget;
    sent = *message;
    return 1;
}
static int held_sink(void *context, const unsigned char *bytes, size_t n,
                     const struct wac_packet *packet) {
    (void)context;
    (void)bytes;
    (void)n;
    (void)packet;
    return 0;
}
static void receive_diagnostics(void) {
    struct service_lane *lane = calloc(1, sizeof(*lane));
    struct sockaddr_in local;
    struct cp_ip_address peer;
    socklen_t size = sizeof(local);
    FILE *log = tmpfile();
    char text[4096];
    assert(lane && log && !cp_log_start(fileno(log), "RECEIVE_DIAG"));
    int fd = socket(AF_INET, SOCK_DGRAM, 0), sender = socket(AF_INET, SOCK_DGRAM, 0);
    assert(fd >= 0 && sender >= 0);
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    assert(inet_pton(AF_INET, "127.0.0.1", &local.sin_addr) == 1);
    assert(!bind(fd, (struct sockaddr *)&local, size));
    assert(!getsockname(fd, (struct sockaddr *)&local, &size));
    cp_ip_v4(&peer, local.sin_addr.s_addr);
    assert(was_init_pcm(&lane->session, fd, &peer, 0x8000, held_sink, NULL, 1000));
    static const unsigned char wire[] = {0x80, 0x60, 0,   1,   0,   0,   0,   0,   0,   0,
                                         0,    7,    'P', 'R', 'I', 'V', 'A', 'T', 'E', '!'};
    assert(sendto(sender, wire, sizeof(wire), 0, (struct sockaddr *)&local, size) ==
           (ssize_t)sizeof(wire));
    fd_set reads;
    struct timeval timeout = {1, 0};
    FD_ZERO(&reads);
    FD_SET(fd, &reads);
    assert(select(fd + 1, &reads, NULL, NULL, &timeout) == 1);
    assert(was_tick(&lane->session, 1000) && lane->session.queued == 1);
    assert(lane->session.play_at == 1040);
    assert(was_tick(&lane->session, 1040));
    assert(!was_tick(&lane->session, 1141) && lane->session.error == WAS_STALE);
    lane->generation = 77;
    receive_failure_log(lane, WAI_MAIN, EIO);
    cp_log_stop();
    rewind(log);
    size_t n = fread(text, 1, sizeof(text) - 1, log);
    text[n] = 0;
    assert(strstr(text,
                  "was_error=stale was_code=6 operation=packet_stale socket_errno=0 ipc_error=5"));
    assert(strstr(text, "queued=1 capacity=16"));
    assert(strstr(text, "head_sequence=1 head_timestamp=0 head_bytes=8"));
    assert(strstr(text, "tick_at_ms=1141 session_now_ms=1141 tick_gap_ms=101"));
    assert(strstr(text, "due_valid=1 due_ms=1040 late_ms=101 stale_limit_ms=100"));
    assert(!strstr(text, "PRIVATE!"));
    assert(!lane->session.queued && lane->session.fd == -1);
    fclose(log);
    close(sender);
    free(lane);
}
int main(void) {
    receive_diagnostics();
    struct audio_service *s = calloc(1, sizeof(*s));
    assert(s);
    s->lanes[WAI_MEDIA].active = 1;
    s->lanes[WAI_MEDIA].generation = 9;
    s->lanes[WAI_MEDIA].session.authenticated = 100;
    s->media.samples = 102400;
    s->media.playout.output.driver_bytes = 409600;
    budget = 1;
    assert(service_report(s, -1, 7) == 1 && calls == 1);
    assert(sent.lane == WAI_MEDIA && sent.stream_generation == 9);
    assert(sent.stats.authenticated == 100 && sent.stats.driver_bytes == 409600);
    s->lanes[WAI_MAIN].active = 1;
    s->lanes[WAI_MAIN].generation = 10;
    unsigned cursor = s->status_lane;
    assert(service_report(s, -1, 7) == 0 && s->status_lane == cursor);
    budget = 1;
    assert(service_report(s, -1, 7) == 1 && sent.lane == WAI_MAIN);
    budget = 1;
    s->lanes[WAI_MEDIA].session.authenticated = 200;
    assert(service_report(s, -1, 7) == 1 && sent.lane == WAI_MEDIA);
    assert(sent.stats.authenticated == 200);
    s->lanes[WAI_MAIN].active = s->lanes[WAI_MEDIA].active = 0;
    budget = 1;
    assert(service_report(s, -1, 7) == 1 && sent.lane == WAI_SERVICE_LANE);
    /* Invalid role/routing combinations fail before decoder/socket setup. */
    struct wai_configuration config = {0};
    config.peer_address = 1;
    config.data_port = 1;
    config.control_port = 2;
    config.format = UINT64_C(0x40000000);
    config.output_role = 3;
    assert(!lane_open(s, WAI_MAIN, &config, 0) && errno == EINVAL);
    config.output_role = 1;
    assert(!lane_open(s, WAI_ALT, &config, 0) && errno == EINVAL);
    assert(!lane_open(s, WAI_MEDIA, &config, 0) && errno == EINVAL);
    config.input = 1;
    assert(!lane_open(s, WAI_MAIN, &config, 0) && errno == EINVAL);
    config.input = 0;
    config.format = 16;
    assert(!lane_open(s, WAI_MAIN, &config, 0) && errno == EINVAL);
    config.output_role = 0;
    config.format = UINT64_C(0x40000000);
    assert(!lane_open(s, WAI_MAIN, &config, 0) && errno == EINVAL);
    free(s);
    return 0;
}
