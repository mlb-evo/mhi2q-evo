#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/runtime.c"
#include "../src/carplay_manager/dsicarplay/dsicarplay_port.c"
#include "../src/carplay_manager/native_session.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static uint64_t now = 1000;
static struct dm_state provider_state;
static unsigned provider_state_valid;
static unsigned audio_kind, text_updates;
static int last_text_state;
static unsigned opens, polls, stops, begins, ends, unavailable = 1, fail_provider;
static unsigned have_config, valid_config = 1, started, native_ready, completed, next_request,
                             modes_applied;
int dsicarplay_vehicle_snapshot(struct dsicarplay_provider *d, struct cm_vehicle_measurements *m,
                                struct cm_vehicle_identity *identity) {
    assert(d && !m && identity);
    *identity = (struct cm_vehicle_identity){0};
    return 0;
}
int dsicarplay_text_input(struct dsicarplay_provider *d, int state) {
    assert(d && native_ready);
    ++text_updates;
    last_text_state = state;
    return 1;
}

uint64_t airplay_clock_now_ms(void) {
    return now;
}
static unsigned bt_requests, bt_releases, bt_polls;
int cm_native_bluetooth_request(struct cm_manager *m, unsigned epoch, const char *address) {
    assert(m && epoch == 7 && !strcmp(address, "02:11:22:33:44:55"));
    ++bt_requests;
    return 1;
}
void cm_native_bluetooth_poll(struct cm_manager *m) {
    assert(m);
    ++bt_polls;
}
void cm_native_bluetooth_release(struct cm_manager *m, unsigned epoch) {
    assert(m && epoch == 7);
    ++bt_releases;
}
void usb_airplay_server_init(struct usb_airplay_server *s) {
    memset(s, 0, sizeof(*s));
    s->control.session = &s->session.core;
    s->event_connection = -1;
}
int usb_airplay_server_open_carplay0(struct usb_airplay_server *s, uint64_t epoch,
                                     const char *helper) {
    assert(epoch == 7 && !strcmp(helper, "/mnt/app/root/hooks/carplay_manager"));
    ++opens;
    if (unavailable) {
        errno = ENODEV;
        return 0;
    }
    s->active = 1;
    return 1;
}
int usb_airplay_server_tick(struct usb_airplay_server *s, uint64_t epoch, unsigned ready,
                            uint64_t at) {
    assert(s->active && have_config && epoch == 7 && ready == 1 && at == now);
    ++polls;
    return 1;
}
int usb_airplay_server_configure(struct usb_airplay_server *s,
                                 const struct dm_configuration *config, uint64_t generation,
                                 uint64_t at) {
    assert(s->active && config && at == now);
    s->configuration = *config;
    s->configuration_generation = generation;
    return 1;
}
void usb_airplay_server_stop(struct usb_airplay_server *s, uint64_t at) {
    assert(at == now && !native_ready);
    s->active = 0;
    ++stops;
}
int usb_airplay_server_reap(struct usb_airplay_server *s, uint64_t at) {
    assert(!s->active && at == now);
    return 1;
}
int usb_airplay_session_ready(const struct usb_airplay_session *s,
                              const struct usb_airplay_control *c, int event_fd) {
    return c->session->record.accepted && event_fd >= 0 &&
           !cp_phase_finishing(s->core.lifetime.phase);
}
int usb_airplay_session_started(const struct usb_airplay_session *s,
                                const struct usb_airplay_control *c, int event_fd) {
    return usb_airplay_session_ready(s, c, event_fd) && c->session->record.delivered;
}
void dsicarplay_attempt_begin(struct dsicarplay_provider *d, uint64_t epoch) {
    assert(d && epoch == 7);
    ++begins;
}
void dsicarplay_attempt_end(struct dsicarplay_provider *d) {
    assert(d);
    ++ends;
}
void dsicarplay_session(struct dsicarplay_provider *d, int ready) {
    assert(d);
    native_ready = (unsigned)ready;
}
int dsicarplay_failed(struct dsicarplay_provider *d) {
    assert(d);
    return fail_provider;
}
int dsicarplay_configuration_get(struct dsicarplay_provider *d, struct dm_configuration *c,
                                 uint64_t *gen) {
    assert(d);
    memset(c, 0, sizeof(*c));
    *gen = 1;
    return have_config;
}
int carplay_info_configuration_valid(const struct dm_configuration *c) {
    assert(c);
    return valid_config;
}
int dsicarplay_start_failure(struct dsicarplay_provider *d, uint64_t generation,
                             enum wd_error *error) {
    assert(d && generation == 7 && error);
    return 0;
}
void dsicarplay_abort_start(struct dsicarplay_provider *d, uint64_t generation,
                            enum wd_error error) {
    assert(d && generation == 7 &&
           (error == WD_ERR_CONFIGURATION || error == WD_ERR_START_TIMEOUT));
}
void dsicarplay_state(struct dsicarplay_provider *d, const struct dm_state *state) {
    assert(d && state && native_ready);
    provider_state = *state;
    provider_state_valid = 1;
    ++modes_applied;
}
int dsicarplay_take(struct dsicarplay_provider *d, struct dm_request *q) {
    assert(d);
    memset(q, 0, sizeof(*q));
    q->client = 11;
    return next_request;
}
int dsicarplay_input_owner(struct dsicarplay_provider *d, unsigned client) {
    assert(d && client == 11);
    return 1;
}
void dsicarplay_complete_request(struct dsicarplay_provider *d, unsigned client, unsigned kind,
                                 enum wd_error error, unsigned cseq, int detail) {
    assert(d && client == 11 && (kind == DM_COMMAND_UI || kind == DM_COMMAND_ROTARY) &&
           error == WD_ERR_RESPONSE_TIMEOUT && cseq == 3 && !detail);
    ++completed;
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    assert(m->wired_record_ready && native_ready && epoch == 7 && state == CM_STARTED);
    ++started;
}
int dsicarplay_media_begin(struct dsicarplay_provider *d, uint64_t id, uint64_t deadline) {
    assert(d && id && deadline);
    audio_kind = WAI_PCM_MEDIA;
    return 1;
}
int dsicarplay_main_output_begin(struct dsicarplay_provider *d, unsigned role, uint64_t id,
                                 uint64_t deadline) {
    assert(role == WAI_OUTPUT_ALERT || role == WAI_OUTPUT_TELEPHONY);
    int result = dsicarplay_media_begin(d, id, deadline);
    audio_kind = role == WAI_OUTPUT_ALERT ? WAI_PCM_ANNOUNCEMENT : WAI_PCM_TELEPHONY;
    return result;
}
int dsicarplay_media_prepared(struct dsicarplay_provider *d, uint64_t id) {
    assert(d && id);
    return 1;
}
int dsicarplay_microphone_begin(struct dsicarplay_provider *d, uint64_t id, uint64_t deadline) {
    int result = dsicarplay_media_begin(d, id, deadline);
    audio_kind = WAI_PCM_SPEECH;
    return result;
}
/* Mirrors the provider rule: capture only while the published modes report
 * Siri recognizing (the real rule is covered by wireless_media_hmi_test). */
int dsicarplay_microphone_capture_enabled(struct dsicarplay_provider *d) {
    assert(d);
    return provider_state_valid && provider_state.speech == AM_CONTROLLER &&
           provider_state.speech_mode == AM_SPEECH_RECOGNIZING;
}
int dsicarplay_microphone_prepared(struct dsicarplay_provider *d, uint64_t id) {
    return dsicarplay_media_prepared(d, id);
}
int dsicarplay_media_poll(struct dsicarplay_provider *d, uint64_t id, uint64_t at) {
    assert(d && id && at);
    return WD_MEDIA_GRANTED;
}
int dsicarplay_microphone_poll(struct dsicarplay_provider *d, uint64_t id, uint64_t at) {
    return dsicarplay_media_poll(d, id, at);
}
void dsicarplay_media_release(struct dsicarplay_provider *d, uint64_t id) {
    assert(d && id == 41);
}
void dsicarplay_audio_release(struct dsicarplay_provider *d, uint64_t id) {
    assert(d && id == 41);
}
void dsicarplay_microphone_cancel(struct dsicarplay_provider *d) {
    assert(d);
}
int cm_usb_iap2_application_start(struct cm_usb_iap2_application *a, int fd,
                                  struct dsicarplay_provider *p, uint64_t at) {
    (void)a;
    (void)fd;
    assert(p && at);
    return 1;
}
int cm_usb_iap2_application_tick(struct cm_usb_iap2_application *a, uint64_t at) {
    (void)a;
    assert(at);
    return 1;
}
void cm_usb_iap2_application_stop(struct cm_usb_iap2_application *a) {
    (void)a;
}
int cm_usb_iap2_application_busy(const struct cm_usb_iap2_application *a, uint64_t at) {
    (void)a;
    (void)at;
    return 0;
}
int dsicarplay_media_input_owner(struct dsicarplay_provider *d, unsigned client) {
    return dsicarplay_input_owner(d, client);
}
int main(void) {
    FILE *log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "wired-runtime-test"));
    struct cm_manager m = {0};
    m.mutex = (pthread_mutex_t)PTHREAD_MUTEX_INITIALIZER;
    m.epoch = 7;
    m.session_ready = 1;
    struct dsicarplay_provider *provider = (void *)&m;
    struct cm_usb_runtime *r = cm_usb_runtime_create(&m, provider);
    assert(r && !opens && !begins && !cm_usb_runtime_create(&m, provider));
    assert(!m.usb_network.tick(r, 7) && m.usb_network.authenticated(r, 7));
    assert(begins == 1 && !m.usb_network.authenticated(r, 7));
    assert(!r->server.session.audio.focus.begin(r->server.session.audio.focus.context,
                                                WIRED_AUDIO_MAIN, 41, now + 1000));
    assert(!r->server.session.audio.focus.prepared(r->server.session.audio.focus.context,
                                                   WIRED_AUDIO_MAIN, 41));
    assert(r->server.session.audio.focus.poll(r->server.session.audio.focus.context,
                                              WIRED_AUDIO_MAIN, 41, now) == WD_MEDIA_FAILED);
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && opens == 1 && !polls);
    unavailable = 0;
    now += 100;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && opens == 2 && polls == 0);
    struct dm_request request;
    next_request = 1;
    assert(!r->server.session.platform.hmi.take(r->server.session.platform.hmi.context, &request));
    r->server.session.core.record.accepted = 1;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && !started && !native_ready);
    r->server.event_connection = 8;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && !started && !native_ready);
    const struct dm_state state = {AM_CONTROLLER, AM_ACCESSORY, 0, 0, 0, 0};
    r->server.session.platform.hmi.modes(r->server.session.platform.hmi.context, &state);
    assert(!modes_applied);
    assert(r->server.session.platform.hmi.text_input(r->server.session.platform.hmi.context, 1) &&
           !text_updates);
    have_config = 1;
    /* Accepted RECORD admits native HMI; STARTED waits for its delivery. */
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && !started && native_ready);
    r->server.session.core.record.delivered = 1;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && started == 1 && native_ready);
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && started == 1 && modes_applied == 1);
    assert(text_updates == 1 && last_text_state == 1);
    assert(r->server.session.platform.hmi.text_input(r->server.session.platform.hmi.context, 0));
    assert(text_updates == 2 && last_text_state == 0);
    assert(
        !r->server.session.audio.focus.capture_enabled(r->server.session.audio.focus.context, 41));
    struct dm_state speech_state = state;
    speech_state.speech = AM_CONTROLLER;
    speech_state.speech_mode = AM_SPEECH_SPEAKING;
    r->server.session.platform.hmi.modes(r->server.session.platform.hmi.context, &speech_state);
    assert(
        !r->server.session.audio.focus.capture_enabled(r->server.session.audio.focus.context, 41));
    speech_state.speech_mode = AM_SPEECH_RECOGNIZING;
    r->server.session.platform.hmi.modes(r->server.session.platform.hmi.context, &speech_state);
    assert(
        r->server.session.audio.focus.capture_enabled(r->server.session.audio.focus.context, 41));
    for (unsigned lane = 0; lane <= WAI_PCM_SPEECH; ++lane) {
        assert(r->server.session.audio.focus.begin(r->server.session.audio.focus.context, lane, 41,
                                                   now + 1000));
        assert(audio_kind == lane);
        assert(r->server.session.audio.focus.prepared(r->server.session.audio.focus.context, lane,
                                                      41));
        assert(r->server.session.audio.focus.poll(r->server.session.audio.focus.context, lane, 41,
                                                  now) == WD_MEDIA_GRANTED);
        r->server.session.audio.focus.cancel(r->server.session.audio.focus.context, lane, 41);
    }
    assert(r->server.session.platform.bluetooth_handoff(r, "02:11:22:33:44:55"));
    assert(bt_requests == 1 && bt_polls);
    assert(r->server.session.platform.hmi.take(r->server.session.platform.hmi.context, &request) &&
           request.client == 11);
    assert(r->server.session.platform.hmi.input_owner(r->server.session.platform.hmi.context, 11));
    request.kind = DM_COMMAND_UI;
    r->server.session.platform.hmi.complete(r->server.session.platform.hmi.context, request.client,
                                            request.kind, request.input_events,
                                            WD_ERR_RESPONSE_TIMEOUT, 3, 0);
    assert(completed == 1);
    request.kind = DM_COMMAND_ROTARY;
    request.input_events = 3;
    r->server.session.platform.hmi.complete(r->server.session.platform.hmi.context, request.client,
                                            request.kind, request.input_events,
                                            WD_ERR_RESPONSE_TIMEOUT, 3, 0);
    assert(completed == 4); /* Every original native request receives the result. */
    assert(!m.usb_network.tick(r, 8));
    fail_provider = 1;
    assert(!m.usb_network.tick(r, 7));
    fail_provider = 0;
    m.usb_network.stop(r);
    assert(stops == 1 && ends == 1 && !native_ready && !m.wired_record_ready);
    assert(bt_releases && !r->server.session.platform.bluetooth_handoff(r, "02:11:22:33:44:55"));
    m.usb_network.stop(r);
    assert(stops == 1);
    assert(m.usb_network.authenticated(r, 7));
    r->server.ended = 1;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_ENDED);
    m.usb_network.stop(r);
    assert(m.usb_network.authenticated(r, 7));
    valid_config = 0;
    assert(!m.usb_network.tick(r, 7));
    m.usb_network.stop(r);
    assert(m.usb_network.authenticated(r, 7));
    have_config = valid_config = 1;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING);
    now += CP_SERVICE_START_TIMEOUT_MS;
    assert(!m.usb_network.tick(r, 7));
    m.usb_network.stop(r);
    assert(m.usb_network.authenticated(r, 7));
    /* Shared native lifecycle (the WLAN rule): no limit while waiting for the
     * HMI configuration; the start timer begins with a valid one. */
    have_config = 0;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && r->server.active);
    now += 10 * CP_SERVICE_START_TIMEOUT_MS;
    assert(m.usb_network.tick(r, 7) == CM_NETWORK_RUNNING && !r->native.configured);
    m.usb_network.stop(r);
    cm_usb_runtime_close(&r);
    assert(!r && !m.usb_network.context && !m.usb_network.authenticated &&
           !m.usb_network.vehicle_identity && !m.usb_network.tick && !m.usb_network.stop);
    pthread_mutex_destroy(&m.mutex);
    cp_log_stop();
    fclose(log);
    return 0;
}
