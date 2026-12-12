#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/airplay/server.h"
#include "../src/common/async_log.h"
#include "../src/carplay_manager/airplay/playback_reply.h"
#include <arpa/inet.h>
#include "wired_configuration_fixture.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include "../src/carplay_manager/profile/audio_focus.h"
#include <unistd.h>
static struct usb_airplay_server server;
static uint64_t now_ms(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
}
static unsigned pending_home, pending_url, media_allowed = 1;
static unsigned park_valid, parked, playback_bridge = 1;
static int pending_media, pending_night = -1;
static unsigned pending_media_release;
static void modes(void *context, const struct dm_state *state) {
    (void)context;
    cp_log_printf("wired_fixture=modes_changed screen=%d audio=%d\n", state->screen, state->audio);
}
static int text_input(void *context, int state) {
    (void)context;
    cp_log_printf("wired_fixture=text_input state=%d\n", state);
    return 1;
}
static int take(void *context, struct dm_request *q) {
    (void)context;
    if (pending_url) {
        memset(q, 0, sizeof(*q));
        q->kind = DM_COMMAND_UI_URL;
        q->url_present = 1;
        strcpy(q->url, "tel:+37112345678");
        q->client = 7;
        pending_url = 0;
        return 1;
    }
    if (pending_night >= 0) {
        memset(q, 0, sizeof(*q));
        q->kind = DM_COMMAND_NIGHT;
        q->argument = pending_night;
        q->client = 7;
        pending_night = -1;
        return 1;
    }
    if (pending_media) {
        memset(q, 0, sizeof(*q));
        q->kind = DM_COMMAND_BUTTON;
        q->argument = pending_media > 0 ? DM_BUTTON_SKIP_FORWARD : DM_BUTTON_SKIP_BACKWARD;
        q->button_state = pending_media_release ? DM_BUTTON_RELEASED : DM_BUTTON_PRESSED;
        q->client = 7;
        if (pending_media_release) {
            pending_media = 0;
        }
        pending_media_release = !pending_media_release;
        return 1;
    }
    if (!pending_home) {
        return 0;
    }
    unsigned mode = pending_home == 2;
    pending_home = 0;
    memset(q, 0, sizeof(*q));
    q->kind = mode ? DM_COMMAND_MODES : DM_COMMAND_UI;
    q->argument = DM_UI_HOME;
    if (mode) {
        q->resources = 1;
        q->resource[0] = (struct dm_resource_request){
            DM_SCREEN, DM_UNTAKE, DM_PRIORITY_LOW, DM_CONSTRAINT_LEVEL_1, DM_CONSTRAINT_LEVEL_1, 0};
    }
    q->client = 7;
    return 1;
}
static int bluetooth_handoff(void *context, const char *address) {
    (void)context;
    if (!strcmp(address, "02:11:22:33:44:66")) {
        return 0;
    }
    assert(!strcmp(address, "02:11:22:33:44:55"));
    cp_log_puts("wired_fixture=bluetooth_handoff");
    return 1;
}
static int media_owner(void *context, unsigned client) {
    (void)context;
    return media_allowed && client == 7;
}
static void complete(void *context, unsigned client, unsigned kind, unsigned events,
                     enum wd_error error, unsigned cseq, int detail) {
    (void)context;
    (void)kind;
    (void)events;
    (void)detail;
    cp_log_printf("wired_fixture=command_completed client=%u result=%u cseq=%u\n", client,
                  (unsigned)error, cseq);
}
static uint64_t focus_tokens[WAI_PCM_SPEECH + 1];
static unsigned focus_prepared[WAI_PCM_SPEECH + 1], focus_grant = 1, focus_lost, focus_fail;
static unsigned capture_disabled;
static int fixture_capture_enabled(void *ctx, uint64_t id) {
    (void)ctx;
    (void)id;
    return !capture_disabled;
}
static int fixture_audio_begin(void *ctx, unsigned lane, uint64_t id, uint64_t deadline) {
    (void)ctx;
    assert(server.session.core.record.delivered && id && deadline);
    cp_log_printf("fixture_audio_begin role=%u token=%llu\n", lane, (unsigned long long)id);
    focus_tokens[lane] = id;
    focus_prepared[lane] = 0;
    return 1;
}
static int fixture_audio_prepared(void *ctx, unsigned lane, uint64_t id) {
    (void)ctx;
    assert(id && id == focus_tokens[lane]);
    focus_prepared[lane] = 1;
    return 1;
}
static int fixture_audio_poll(void *ctx, unsigned lane, uint64_t id, uint64_t now) {
    (void)ctx;
    assert(id && id == focus_tokens[lane] && now);
    return focus_fail                            ? CP_AUDIO_FOCUS_FAILED
           : focus_lost                          ? CP_AUDIO_FOCUS_LOST
           : focus_prepared[lane] && focus_grant ? CP_AUDIO_FOCUS_GRANTED
                                                 : CP_AUDIO_FOCUS_PENDING;
}
static void fixture_audio_cancel(void *ctx, unsigned lane, uint64_t id) {
    (void)ctx;
    (void)id;
    focus_prepared[lane] = 0;
    cp_log_printf("wired_fixture=audio_cancel lane=%u\n", lane);
}
static unsigned char playback_body[AP_PLAYBACK_REPLY_BYTES];
static size_t playback_body_size;
static unsigned playback_notification;
static uint64_t playback_key, playback_stream, playback_deadline;
static unsigned fixture_playback(void *context, uint64_t key, uint64_t stream,
                                 const struct cp_playback_command *command, uint64_t now) {
    (void)context;
    struct ap_playback_reply reply;
    struct ap_playback_scalar uuid = {0};
    struct ap_playback_state state = {.ready = 1,
                                      .playing = 1,
                                      .position_known = 1,
                                      .duration_known = 1,
                                      .position_ms = 12345,
                                      .duration_ms = 60000};
    assert(!playback_deadline && key && stream);
    assert(ap_playback_reply_capture(&reply, &command->inner, command->message));
    assert(ap_playback_reply_encode(&reply, &uuid, &state, playback_body, sizeof(playback_body),
                                    &playback_body_size));
    playback_key = key;
    playback_stream = stream;
    playback_deadline = now + 50;
    return 0;
}
static unsigned fixture_playback_poll(void *context, uint64_t key, uint64_t now) {
    (void)context;
    assert(playback_deadline && key == playback_key);
    if (now < playback_deadline) {
        return 0;
    }
    playback_deadline = 0;
    return 200;
}
static size_t fixture_playback_reply(void *context, uint64_t key, const unsigned char **body,
                                     uint64_t *stream) {
    (void)context;
    assert(!playback_deadline && key == playback_key);
    *body = playback_body;
    *stream = playback_stream;
    size_t n = playback_body_size;
    playback_body_size = 0;
    return n;
}
static size_t fixture_playback_event(void *context, const unsigned char **body, uint64_t *stream) {
    (void)context;
    if (!playback_notification || !playback_stream) {
        return 0;
    }
    struct ap_playback_scalar uuid = {0};
    size_t n = 0;
    assert(ap_playback_event_encode(playback_notification, &uuid, playback_body,
                                    sizeof(playback_body), &n));
    playback_notification = 0;
    *body = playback_body;
    *stream = playback_stream;
    return n;
}
static int fixture_playback_allowed(void *context) {
    (void)context;
    return park_valid && parked && playback_bridge;
}
static void fixture_playback_close(void *context, uint64_t stream) {
    (void)context;
    if (!stream || stream == playback_stream) {
        playback_notification = 0;
        playback_body_size = playback_deadline = 0;
    }
}
int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    assert(!cp_log_start(STDERR_FILENO, "wired_server_test"));
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    assert(inet_pton(AF_INET6, "::1", &address.sin6_addr) == 1);
#ifdef __APPLE__
    address.sin6_len = sizeof(address);
#endif
    usb_airplay_server_init(&server);
    server.configuration = wired_configuration_fixture();
    assert(!usb_airplay_server_open(&server, &address, 0, 7, 0, argv[1]));
    unsigned port = argc == 3 ? (unsigned)strtoul(argv[2], NULL, 10) : 0;
    int opened = usb_airplay_server_open(&server, &address, port, 7, 1, argv[1]);
    if (!opened) {
        usb_airplay_server_stop(&server, now_ms());
        assert(usb_airplay_server_reap(&server, now_ms()));
        cp_log_stop();
        return 2;
    }
    const unsigned char mac[WI_MAC_BYTES] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    assert(carplay_info_device_init(&server.info, mac));
    server.session.audio.helper_path = "build/wireless-media-test/helper-MOCK-DRIVER";
    server.session.audio.focus = (struct cp_audio_focus){fixture_audio_begin,
                                                         fixture_audio_prepared,
                                                         fixture_audio_poll,
                                                         fixture_audio_cancel,
                                                         NULL,
                                                         fixture_capture_enabled};
    server.session.platform.bluetooth_handoff = bluetooth_handoff;
    server.session.platform.playback = fixture_playback;
    server.session.platform.playback_poll = fixture_playback_poll;
    server.session.platform.playback_reply = fixture_playback_reply;
    server.session.platform.playback_event = fixture_playback_event;
    server.session.platform.playback_close = fixture_playback_close;
    server.session.platform.playback_allowed = fixture_playback_allowed;
    server.session.platform.hmi.modes = modes;
    server.session.platform.hmi.text_input = text_input;
    server.session.platform.hmi.take = take;
    server.session.platform.hmi.media_owner = media_owner;
    server.session.platform.hmi.complete = complete;
    /* Test protocol data output, not diagnostic logging. */
    printf("%u\n", server.port);
    fflush(stdout);
    int f = fcntl(STDIN_FILENO, F_GETFL);
    assert(f >= 0 && fcntl(STDIN_FILENO, F_SETFL, f | O_NONBLOCK) >= 0);
    uint64_t end = now_ms() + 30000;
    while (now_ms() < end) {
        char command;
        unsigned ready = 1;
        if (read(STDIN_FILENO, &command, 1) == 1) {
            if (command == 'N' || command == 'P') {
                /* This fixture replaces native admission: model the provider's
                 * focus rejection before handing a request to the session. */
                if (!media_allowed) {
                    cp_log_printf("wired_fixture=command_completed client=7 result=%u cseq=0\n",
                                  (unsigned)WD_ERR_INPUT_FOCUS);
                } else {
                    pending_media = command == 'N' ? 1 : -1;
                }
            } else if (command == 'X') {
                media_allowed = 0;
            } else if (command == 'Y') {
                media_allowed = 1;
            } else if (command == 'V') {
                park_valid = parked = 1;
            } else if (command == 'J') {
                park_valid = 1;
                parked = 0;
            } else if (command == '?') {
                park_valid = parked = 0;
            } else if (command == 'w') {
                playback_notification = AP_PLAYBACK_NOTIFY_PAUSED;
            } else if (command == 'e') {
                playback_notification = AP_PLAYBACK_NOTIFY_ERROR;
            } else if (command == 'Z') {
                playback_bridge = 0;
            } else if (command == 'z') {
                playback_bridge = 1;
            } else if (command == 'p') {
                capture_disabled = 1;
            } else if (command == 'u') {
                capture_disabled = 0;
            } else if (command == 'D') {
                focus_grant = 0;
            } else if (command == 'G') {
                focus_grant = 1;
            } else if (command == 'L') {
                focus_lost = 1;
            } else if (command == 'R') {
                focus_lost = 0;
            } else if (command == 'F') {
                focus_fail = 1;
            } else if (command == 'S' || command == 'C') {
                assert(server.session.audio.helper.pid > 0);
                assert(kill(server.session.audio.helper.pid, command == 'S' ? SIGSTOP : SIGCONT) ==
                       0);
            } else if (command == 'K') {
                assert(server.session.audio.helper.pid > 0);
                kill(server.session.audio.helper.pid, SIGKILL);
            } else if (command == '0' || command == '1') {
                pending_night = command - '0';
            } else if (command == 'M') {
                pending_home = 2;
            } else if (command == 'T') {
                pending_url = 1;
            } else if (command == 'H') {
                pending_home = 1;
            } else {
                ready = 0;
            }
        }
        if (!usb_airplay_server_tick(&server, 7, ready, now_ms())) {
            break;
        }
        struct timespec t = {0, 1000000L};
        nanosleep(&t, NULL);
    }
    assert(now_ms() < end);
    usb_airplay_server_stop(&server, now_ms());
    while (!usb_airplay_server_reap(&server, now_ms())) {
        assert(now_ms() < end);
        struct timespec t = {0, 1000000L};
        nanosleep(&t, NULL);
    }
    assert(server.listener < 0 && server.connection < 0 && server.event_listener < 0 &&
           server.timing < 0);
    assert(!server.control.security.client.pid);
    assert(server.session.settings.listener < 0 && server.session.settings.fd < 0 &&
           !server.session.settings.configured && !server.session.settings.active);
    cp_log_stop();
    return 0;
}
