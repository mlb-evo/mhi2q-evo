/* Contract trace: READY -> START -> STARTED -> capture gate -> PAUSE/RESUME. */
#include "../src/carplay_manager/usb/airplay/audio.h"
#include "../src/carplay_manager/usb/airplay/ports.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <string.h>
#include <unistd.h>

struct focus_fixture {
    struct usb_airplay_audio *audio;
    unsigned capture_calls, enabled, begin_calls;
};
int wai_helper_start(struct wai_helper *h, const char *path, uint64_t generation, uint64_t now) {
    (void)h;
    (void)path;
    (void)generation;
    (void)now;
    assert(!"existing synthetic helper must be retained");
    return 0;
}
int wai_helper_poll(struct wai_helper *h, uint64_t now) {
    (void)h;
    (void)now;
    return 0;
}
void wai_helper_stop(struct wai_helper *h, uint64_t now) {
    (void)now;
    h->stopping = 1;
}
static int begin(void *context, unsigned role, uint64_t id, uint64_t deadline) {
    (void)role;
    (void)id;
    (void)deadline;
    ++((struct focus_fixture *)context)->begin_calls;
    return 1;
}
static void cancel(void *context, unsigned role, uint64_t id) {
    (void)context;
    (void)role;
    (void)id;
}
static int prepared(void *context, unsigned role, uint64_t id) {
    (void)context;
    assert(role == WAI_PCM_SPEECH && id == 43);
    return 1;
}
static int poll_focus(void *context, unsigned role, uint64_t id, uint64_t now) {
    (void)context;
    (void)now;
    assert(role == WAI_PCM_SPEECH && id == 43);
    return CP_AUDIO_FOCUS_GRANTED;
}
static int media_prepared(void *context, unsigned role, uint64_t id) {
    (void)context;
    (void)id;
    assert(role == WAI_PCM_MEDIA);
    return 1;
}
static int media_poll(void *context, unsigned role, uint64_t id, uint64_t now) {
    (void)context;
    (void)id;
    (void)now;
    assert(role == WAI_PCM_MEDIA);
    return CP_AUDIO_FOCUS_GRANTED;
}
static int capture_enabled(void *context, uint64_t id) {
    struct focus_fixture *f = context;
    assert(id == 43 && f->audio->lane[WIRED_AUDIO_MAIN].state.started);
    ++f->capture_calls;
    return f->enabled;
}
static void report(int fd, enum wai_op op) {
    struct wai_message m;
    wai_init(&m, op, 47);
    m.lane = WIRED_AUDIO_MAIN;
    m.stream_generation = 41;
    assert(wai_send(fd, &m) == 1);
}
static void expect(int fd, enum wai_op op) {
    struct wai_message m;
    assert(wai_receive(fd, &m, 47) == 1);
    assert(m.op == op && m.lane == WIRED_AUDIO_MAIN && m.stream_generation == 41);
    assert(wai_receive(fd, &m, 47) == 0);
}
int main(void) {
    struct usb_airplay_audio audio;
    struct focus_fixture f = {&audio, 0, 0, 0};
    int sockets[2];
    struct wai_message m;
    const uint64_t now = 1000;
    assert(!cp_log_start(STDOUT_FILENO, "wired-start-test"));
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, sockets));
    assert(wai_nonblock(sockets[0]) && wai_nonblock(sockets[1]));
    usb_airplay_audio_init(&audio);
    audio.helper = (struct wai_helper){.fd = sockets[0],
                                       .pid = 1,
                                       .generation = 47,
                                       .report_at = now,
                                       .heartbeat_at = now + WAI_STATUS_MS};
    audio.focus = (struct cp_audio_focus){.context = &f,
                                          .prepared = prepared,
                                          .poll = poll_focus,
                                          .capture_enabled = capture_enabled};
    struct cp_audio_lane *l = &audio.lane[WIRED_AUDIO_MAIN];
    l->state.active = l->state.configured = 1;
    l->state.generation = 41;
    l->focus_id = 43;
    l->state.deadline = now + WAI_PREPARE_MS;
    l->role = WAI_PCM_SPEECH;
    l->peer_data_port = 123;
    l->focus_required = l->capture = l->input = 1;
    report(sockets[1], WAI_READY);
    assert(usb_airplay_audio_tick(&audio, now));
    assert(l->state.ready && l->state.start_sent && !l->state.started && !f.capture_calls);
    expect(sockets[1], WAI_START);
    /* A late STARTED from another lane generation cannot open capture. */
    wai_init(&m, WAI_STARTED, 47);
    m.lane = WIRED_AUDIO_MAIN;
    m.stream_generation = 40;
    assert(wai_send(sockets[1], &m) == 1);
    assert(usb_airplay_audio_tick(&audio, now + 1));
    assert(!f.capture_calls && wai_receive(sockets[1], &m, 47) == 0);
    report(sockets[1], WAI_STARTED);
    assert(usb_airplay_audio_tick(&audio, now + 2));
    assert(l->state.started && l->state.capture_paused && f.capture_calls == 1);
    expect(sockets[1], WAI_CAPTURE_PAUSE);
    f.enabled = 1;
    assert(usb_airplay_audio_tick(&audio, now + 3));
    assert(l->state.started && !l->state.capture_paused && f.capture_calls == 2);
    expect(sockets[1], WAI_CAPTURE_RESUME);
    /* Generations are allocated at SETUP: exhaustion refuses the new lane
     * without wrapping, focus publication or a CONFIGURE. */
    memset(&l->state, 0, sizeof(l->state));
    audio.focus.begin = begin;
    audio.focus.cancel = cancel;
    struct sockaddr_in6 loopback = {0};
    loopback.sin6_family = AF_INET6;
    loopback.sin6_addr.s6_addr[15] = 1;
    struct cp_ip_address local, peer;
    cp_ip_v6(&local, &loopback);
    cp_ip_v6(&peer, &loopback);
    audio.next_generation = UINT64_MAX;
    assert(!usb_airplay_audio_prepare(&audio, WIRED_AUDIO_MAIN, 0, 0,
                                      WAC_FORMAT_PCM_S16_48000_STEREO, WAI_PCM_MEDIA, 0, &local,
                                      &peer, now + 4));
    assert(l->state.failed && !l->state.active && !f.begin_calls);
    assert(usb_airplay_audio_tick(&audio, now + 5));
    assert(audio.next_generation == UINT64_MAX && wai_receive(sockets[1], &m, 47) == 0);
    /* Type-103 CONFIGURE deferred by IPC backpressure is resent with the
     * SETUP key: the lane keeps it until close. */
    unsigned char key[WAI_KEY_BYTES];
    for (unsigned i = 0; i < sizeof(key); ++i) {
        key[i] = (unsigned char)(0xa0 + i);
    }
    struct ap_setup_descriptor d;
    memset(&d, 0, sizeof(d));
    d.role = AP_SETUP_ROLE_MEDIA;
    d.format.value = WAC_FORMAT_REFERENCE_AAC_LC_48000;
    d.buffered_key = key;
    d.buffered_key_size = sizeof(key);
    audio.next_generation = 60;
    audio.focus.prepared = media_prepared;
    audio.focus.poll = media_poll;
    assert(usb_airplay_audio_buffered(&audio, &d, 61, &local, &peer, now + 6));
    struct cp_audio_lane *media = &audio.lane[WIRED_AUDIO_MEDIA];
    wai_init(&m, WAI_STATUS, 47);
    unsigned filled = 0;
    while (wai_send(sockets[0], &m) == 1) {
        ++filled;
    }
    assert(filled);
    assert(usb_airplay_audio_tick(&audio, now + 7));
    assert(media->state.active && !media->state.configured);
    while (filled--) {
        assert(wai_receive(sockets[1], &m, 47) == 1 && m.op == WAI_STATUS);
    }
    assert(usb_airplay_audio_tick(&audio, now + 8));
    assert(media->state.configured);
    assert(wai_receive(sockets[1], &m, 47) == 1);
    assert(m.op == WAI_CONFIGURE_BUFFERED && m.lane == WIRED_AUDIO_MEDIA &&
           m.size == WAI_BUFFERED_CONFIG_BYTES);
    struct wai_buffered_configuration config;
    memcpy(&config, m.payload, sizeof(config));
    assert(!memcmp(config.key, key, sizeof(key)));
    assert(config.data_port == CP_WIRED_AUDIO_BUFFERED_DATA_PORT &&
           config.packet_format == BAP_PACKET_RTP &&
           config.stream_type == RX_STREAM_MAIN_BUFFERED_AUDIO);
    /* Closing the lane wipes the key. */
    usb_airplay_audio_stop(&audio, now + 9);
    static const unsigned char zero[WAI_KEY_BYTES];
    assert(!memcmp(media->buffered_key, zero, sizeof(zero)));
    assert(!close(sockets[0]) && !close(sockets[1]));
    cp_log_stop();
    return 0;
}
