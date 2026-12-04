#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/carplay_manager/airplay/clock.h"
#include "../src/common/wireless_audio/audio_ipc.h"
#include <assert.h>
#include <unistd.h>
#include "../src/common/async_log.h"
static struct dsicarplay_provider *create(void) {
    struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, 1, NULL);
    struct dm_state state = {0};
    assert(d);
    d->clients[0].id = 17;
    d->clients[0].notifications = 1u << 12;
    d->clients[1].id = 18;
    d->configuration_client = 17;
    dsicarplay_session(d, 1);
    state.audio = 1;
    dsicarplay_state(d, &state);
    return d;
}
static void complete_route(struct dsicarplay_provider *d, uint64_t stream, uint64_t now) {
    assert(dsicarplay_media_poll(d, stream, now) == WD_MEDIA_PENDING);
    assert(dsicarplay_media_prepared(d, stream));
    assert(d->clients[0].audio_changed);
    assert(dsicarplay_audio_publication_validity(&d->clients[0], 1) == DM_VALID);
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], now));
    d->media.dispatching = 0;
    assert(dsicarplay_media_poll(d, stream, now) == WD_MEDIA_PENDING);
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
    assert(dsicarplay_media_poll(d, stream, now) == WD_MEDIA_GRANTED);
}
static void ack_without_owner(void) {
    for (unsigned ack_first = 0; ack_first < 2; ++ack_first) {
        uint64_t now = airplay_clock_now_ms(), deadline = now + WAI_PREPARE_MS;
        struct dsicarplay_provider *d = create();
        struct dm_state state = {0};
        state.audio = ack_first ? AM_ACCESSORY : AM_NONE;
        dsicarplay_state(d, &state);
        assert(dsicarplay_media_begin(d, 1, deadline));
        assert(d->media.pending && !d->clients[0].audio_changed);
        assert(!dsicarplay_media_publication_ready(d, &d->clients[0], now));
        assert(dsicarplay_media_prepared(d, 1));
        assert(d->clients[0].audio_changed);
        assert(dsicarplay_media_publication_ready(d, &d->clients[0], now));
        assert(!dsicarplay_media_publication_ready(d, &d->clients[1], now));
        assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA)); /* unpublished */
        assert(!d->media.acknowledged);
        assert(dsicarplay_media_prepared(d, 1));
        d->media.published = 1; /* successful native dispatch model */
        d->clients[0].audio_changed = 0;
        if (ack_first) {
            d->media.dispatching = 1;
            assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
            assert(d->media.dispatch_ack && !d->media.acknowledged);
            d->media.dispatching = 0;
            assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
            assert(d->media.acknowledged && dsicarplay_media_poll(d, 1, now) == 1);
        }
        dsicarplay_state(d, &state); /* repeated HU ownership */
        assert(dsicarplay_media_poll(d, 1, now) == (ack_first ? 1 : 0));
        state.audio = AM_CONTROLLER;
        dsicarplay_state(d, &state);
        assert(d->clients[0].audio_changed);
        assert(dsicarplay_audio_publication_validity(&d->clients[0], 1) == DM_VALID);
        if (!ack_first) {
            assert(!dsicarplay_media_poll(d, 1, now));
            assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
        }
        assert(dsicarplay_media_poll(d, 1, now) == 1);
        assert(d->media.deadline > now);
        state.audio = AM_ACCESSORY;
        dsicarplay_state(d, &state);
        assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_FOCUS_LOST);
        assert(d->media.granted && !d->clients[0].media_retired);
        state.audio = AM_CONTROLLER;
        dsicarplay_state(d, &state);
        assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_GRANTED);
        dsicarplay_close(d);
    }
    for (unsigned failure = 0; failure < 3; ++failure) {
        uint64_t now = airplay_clock_now_ms();
        struct dsicarplay_provider *d = create();
        struct dm_state state = {0};
        state.audio = AM_ACCESSORY;
        dsicarplay_state(d, &state);
        assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
        assert(dsicarplay_media_prepared(d, 1));
        d->media.published = 1;
        if (failure == 0) {
            d->media.deadline = airplay_clock_now_ms();
        }
        assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
        assert(d->media.acknowledged == (failure != 0) && !d->media.granted);
        if (failure == 1) {
            dsicarplay_session(d, 0);
            dsicarplay_session(d, 1);
        } else if (failure == 2) {
            dsicarplay_media_release(d, 1);
        }
        state.audio = AM_CONTROLLER;
        dsicarplay_state(d, &state);
        assert(dsicarplay_media_poll(d, 1, airplay_clock_now_ms()) == -1);
        assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
        assert(!d->media.granted && d->clients[0].media_retired);
        assert(!dsicarplay_media_publication_ready(d, &d->clients[0], now));
        dsicarplay_close(d);
    }
}
static void independent_deadlines(void) {
    struct dsicarplay_provider *d = create();
    uint64_t now = airplay_clock_now_ms();
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, 1));
    uint64_t dispatch_at = d->media.deadline - 1;
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], dispatch_at));
    uint64_t ack_deadline = dispatch_at + WD_AUDIO_ACK_TIMEOUT_MS;
    assert(d->media.deadline == ack_deadline);
    d->media.dispatching = 0;
    assert(dsicarplay_media_poll(d, 1, dispatch_at + 1) == 0);
    /* CONFIRM plus ordinary publication cannot restart the wait. */
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], dispatch_at + 1));
    assert(d->media.deadline == ack_deadline);
    d->media.dispatching = 0;
    assert(dsicarplay_media_poll(d, 1, ack_deadline - 1) == 0);
    assert(dsicarplay_media_poll(d, 1, ack_deadline) == -1);
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
    assert(!d->media.granted && !d->media.acknowledged);
    dsicarplay_close(d);
    d = create();
    now = airplay_clock_now_ms();
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, 1));
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], now));
    d->media.dispatching = 0;
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
    /* A timely ACK remains valid if the receiver polls after its wait deadline. */
    assert(dsicarplay_media_poll(d, 1, d->media.deadline) == 1);
    dsicarplay_close(d);
}
static void microphone_route(void) {
    struct dsicarplay_provider *d = create();
    uint64_t now = airplay_clock_now_ms();
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    complete_route(d, 1, now); /* Existing media grant survives microphone role. */
    assert(dsicarplay_microphone_begin(d, 2, now + WAI_PREPARE_MS));
    assert(dsicarplay_microphone_prepared(d, 2));
    assert(dsicarplay_audio_transaction(d) == &d->microphone);
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], now));
    d->microphone.dispatching = 0;
    assert(dsicarplay_audio_ack(d, 17, 2)); /* Media ACK cannot authorize input. */
    assert(dsicarplay_microphone_poll(d, 2, now) == WD_MEDIA_PENDING);
    assert(dsicarplay_audio_ack(d, 18, 4)); /* Wrong client cannot authorize it. */
    assert(dsicarplay_microphone_poll(d, 2, now) == WD_MEDIA_PENDING);
    assert(dsicarplay_audio_ack(d, 17, 4));
    assert(dsicarplay_microphone_poll(d, 2, now) == WD_MEDIA_GRANTED);
    assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_GRANTED);
    dsicarplay_microphone_cancel(d);
    assert(dsicarplay_audio_transaction(d) == &d->media);
    assert(!d->clients[0].media_retired && d->clients[0].audio_changed);
    assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_GRANTED);
    assert(dsicarplay_microphone_begin(d, 3, now + WAI_PREPARE_MS));
    assert(dsicarplay_microphone_prepared(d, 3));
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], now));
    d->microphone.dispatching = 0;
    assert(dsicarplay_audio_ack(d, 17, 4));
    assert(dsicarplay_microphone_poll(d, 3, now) == WD_MEDIA_GRANTED);
    struct dm_state state = d->state;
    state.speech = AM_CONTROLLER;
    state.speech_mode = AM_SPEECH_RECOGNIZING;
    dsicarplay_state(d, &state);
    state.speech_mode = AM_SPEECH_SPEAKING;
    dsicarplay_state(d, &state);
    assert(dsicarplay_microphone_poll(d, 3, now) == WD_MEDIA_GRANTED);
    assert(!dsicarplay_microphone_capture_enabled(d));
    state.speech_mode = AM_SPEECH_RECOGNIZING;
    dsicarplay_state(d, &state);
    assert(dsicarplay_microphone_capture_enabled(d));
    /* Shared USB/WLAN rule: an unpaused microphone still needs the current
     * modes to report Siri recognizing. */
    state.speech_mode = AM_SPEECH_NONE;
    dsicarplay_state(d, &state);
    assert(!d->microphone.capture_paused && !dsicarplay_microphone_capture_enabled(d));
    state.speech_mode = AM_SPEECH_RECOGNIZING;
    dsicarplay_state(d, &state);
    assert(dsicarplay_microphone_capture_enabled(d));
    state.speech = AM_ACCESSORY;
    dsicarplay_state(d, &state);
    assert(dsicarplay_microphone_poll(d, 3, now) == WD_MEDIA_FAILED);
    assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_GRANTED);
    dsicarplay_close(d);
}
static void confirmed_media_release(void) {
    uint64_t now = airplay_clock_now_ms();
    struct dsicarplay_provider *d = create();
    assert(dsicarplay_media_begin(d, 101, now + WAI_PREPARE_MS));
    complete_route(d, 101, now);
    dsicarplay_media_release(d, 100); /* stale backend cannot release a newer owner */
    assert(d->media.granted && !d->clients[0].media_retired);
    dsicarplay_media_release(d, 101);
    assert(!d->media.granted && !d->clients[0].media_retired && d->clients[0].audio_changed);
    assert(dsicarplay_audio_publication_validity(&d->clients[0], 0) == DM_INVALID);
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
    assert(!d->media.granted && !d->media.acknowledged);
    assert(dsicarplay_media_begin(d, 102, now + WAI_PREPARE_MS));
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
    assert(!d->media.acknowledged && !d->media.granted);
    complete_route(d, 102, now); /* must publish and ACK a new ordinary update */
    dsicarplay_media_release(d, 102);
    assert(dsicarplay_media_begin(d, 103, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, 103));
    assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], now));
    d->media.dispatching = 0;
    dsicarplay_media_release(d, 103); /* unanswered publication remains ambiguous */
    assert(d->clients[0].media_retired);
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA));
    assert(!dsicarplay_media_begin(d, 104, now + WAI_PREPARE_MS));
    dsicarplay_close(d);
}

/* Saved CarPlayDSIManager.updateMode releases currentActiveResource for HU
 * ownership and waits for a new audio-type update on phone ownership. */
static void replay_type_after_phone_ownership(void) {
    struct dsicarplay_provider *d = create();
    struct wd_client *c = &d->clients[0];
    struct dm_state state = {0};
    uint64_t now = airplay_clock_now_ms();
    state.audio = AM_ACCESSORY;
    dsicarplay_state(d, &state);
    assert(dsicarplay_media_begin(d, 701, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, 701));
    assert(dsicarplay_media_dispatch_begin(d, c, now));
    d->media.dispatching = 0;
    assert(dsicarplay_audio_publication_validity(c, 1) == 1);
    assert(dsicarplay_audio_ack(d, 17, 2));
    assert(dsicarplay_media_poll(d, 701, now) == WD_MEDIA_GRANTED);
    uint64_t deadline = d->media.deadline;
    dsicarplay_state(d, &state); /* Mode callback after ACK removes HMI's route. */
    assert(!c->audio_changed);
    state.audio = AM_CONTROLLER;
    dsicarplay_state(d, &state);
    assert(c->audio_changed); /* Must republish type after the ownership mode. */
    assert(dsicarplay_media_publication_ready(d, c, now));
    assert(dsicarplay_audio_publication_validity(c, 1) == 1);
    assert(!c->audio_changed && d->media.acknowledged && d->media.granted);
    assert(d->media.deadline == deadline && !c->media_retired);
    dsicarplay_state(d, &state); /* Duplicate modes do not flood audio-type callbacks. */
    assert(!c->audio_changed);
    state.audio = AM_ACCESSORY;
    dsicarplay_state(d, &state);
    assert(dsicarplay_media_poll(d, 701, now) == WD_MEDIA_FOCUS_LOST);
    state.audio = AM_CONTROLLER;
    dsicarplay_state(d, &state);
    assert(c->audio_changed && dsicarplay_media_poll(d, 701, now) == WD_MEDIA_GRANTED);
    (void)dsicarplay_audio_publication_validity(c, 1);
    dsicarplay_media_release(d, 701);
    (void)dsicarplay_audio_publication_validity(c, 0);
    state.audio = AM_ACCESSORY;
    dsicarplay_state(d, &state);
    state.audio = AM_CONTROLLER;
    dsicarplay_state(d, &state);
    assert(!c->audio_changed); /* Closed/failed streams cannot restore a route. */
    dsicarplay_close(d);
}

static void concurrent_roles(void) {
    struct dsicarplay_provider *d = create();
    uint64_t now = airplay_clock_now_ms();
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    complete_route(d, 1, now);
    assert(dsicarplay_main_output_begin(d, WAI_OUTPUT_ALERT, 2, now + WAI_PREPARE_MS));
    assert(dsicarplay_main_output_begin(d, WAI_OUTPUT_TELEPHONY, 3, now + WAI_PREPARE_MS));
    assert(dsicarplay_microphone_begin(d, 4, now + WAI_PREPARE_MS));
    for (uint64_t id = 2; id <= 4; ++id) {
        assert(dsicarplay_microphone_prepared(d, id));
    }
    /* Each pending role is published/acknowledged, even with media granted. */
    for (unsigned n = 0; n < 3; ++n) {
        struct wd_audio_transaction *t = dsicarplay_audio_transaction(d);
        assert(t != &d->media && !t->acknowledged);
        assert(dsicarplay_media_dispatch_begin(d, &d->clients[0], now));
        t->dispatching = 0;
        assert(dsicarplay_audio_ack(d, 17, t->audio_type));
        assert(dsicarplay_microphone_poll(d, t->stream, now) == WD_MEDIA_GRANTED);
    }
    dsicarplay_audio_release(d, 99);
    assert(dsicarplay_microphone_poll(d, 3, now) == WD_MEDIA_GRANTED);
    dsicarplay_audio_release(d, 2);
    assert(dsicarplay_microphone_poll(d, 2, now) == WD_MEDIA_FAILED);
    assert(dsicarplay_microphone_poll(d, 3, now) == WD_MEDIA_GRANTED);
    assert(dsicarplay_microphone_poll(d, 4, now) == WD_MEDIA_GRANTED);
    assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_GRANTED);
    assert(!d->clients[0].media_retired);
    dsicarplay_close(d);
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "HMI_TEST"));
    concurrent_roles();
    microphone_route();
    replay_type_after_phone_ownership();
    confirmed_media_release();
    ack_without_owner();
    independent_deadlines();
    uint64_t now = airplay_clock_now_ms();
    struct dsicarplay_provider *d = create();
    struct wd_client *c = &d->clients[0];
    /* Independent literal dispatcher contract from saved P5092 bytecode:
     * 0x80 selects unconfirmed listeners, removes the flag and confirms them;
     * an ordinary update must use validity 1 to reach an existing listener. */
    c->confirm = 1u << 12;
    assert(dsicarplay_audio_publication_validity(c, 0) == 0x82);
    assert(!(c->confirm & (1u << 12)));
    assert(dsicarplay_audio_ack(d, 17, 2)); /* unsolicited */
    assert(!d->media.granted);
    assert(dsicarplay_media_begin(d, UINT64_MAX, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, UINT64_MAX));
    assert(c->audio_changed && !(c->confirm & (1u << 12)));
    assert(dsicarplay_audio_publication_validity(c, 1) == 1);
    assert(!c->audio_changed);
    /* A simultaneous new subscription and changed state need both deliveries. */
    c->confirm = 1u << 12;
    c->audio_changed = 1;
    assert(dsicarplay_audio_publication_validity(c, 1) == 0x81);
    assert(c->audio_changed);
    assert(dsicarplay_audio_publication_validity(c, 1) == 1);
    assert(!c->audio_changed);
    assert(!dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    assert(dsicarplay_audio_ack(d, 17, 2)); /* before publication */
    assert(!dsicarplay_media_poll(d, UINT64_MAX, now));
    /* Simulates successful AO RPC dispatch only; no host COMM ABI claim. */
    assert(dsicarplay_media_prepared(d, d->media.stream));
    d->media.published = 1;
    assert(dsicarplay_audio_ack(d, 18, 2));
    assert(dsicarplay_audio_ack(d, 17, 3));
    assert(!dsicarplay_media_poll(d, UINT64_MAX, now));
    d->media.dispatching = 1;
    assert(dsicarplay_audio_ack(d, 17, 2));
    assert(d->media.dispatch_ack && !d->media.granted);
    assert(!dsicarplay_media_poll(d, UINT64_MAX, now));
    d->media.dispatching = 0;
    assert(dsicarplay_audio_ack(d, 17, 2));
    assert(dsicarplay_media_poll(d, UINT64_MAX, now) == 1);
    assert(dsicarplay_media_poll(d, 1, now) == -1);
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    complete_route(d, 1, now);
    struct dm_state lost = d->state;
    lost.audio = AM_ACCESSORY;
    dsicarplay_state(d, &lost);
    assert(dsicarplay_media_poll(d, 1, now) == WD_MEDIA_FOCUS_LOST);
    assert(d->media.granted && !c->media_retired && !c->audio_changed);
    dsicarplay_state(d, &lost); /* repeated pause must keep the grant */
    lost.audio = AM_CONTROLLER;
    dsicarplay_state(d, &lost);
    assert(c->audio_changed && dsicarplay_media_publication_ready(d, c, now));
    assert(dsicarplay_audio_publication_validity(c, 1) == DM_VALID);
    assert(dsicarplay_media_begin(d, 2, now + WAI_PREPARE_MS));
    assert(!d->media.granted && d->media.pending && !c->audio_changed);
    assert(dsicarplay_audio_ack(d, 17, DM_AUDIO_MEDIA)); /* old/unpublished ACK */
    assert(!d->media.acknowledged);
    complete_route(d, 2, now); /* fresh ordinary route update and ACK */
    d->native_failed = 1;
    assert(dsicarplay_media_poll(d, 2, now) == WD_MEDIA_FAILED);
    d->native_failed = 0; /* A native failure still retires the published proxy. */
    assert(c->media_retired && !dsicarplay_media_begin(d, 3, now + WAI_PREPARE_MS));
    assert(dsicarplay_audio_ack(d, 17, 2) && !d->media.granted);
    dsicarplay_close(d);
    d = create();
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, d->media.stream));
    d->media.published = 1;
    assert(dsicarplay_media_poll(d, 1, d->media.deadline) == -1);
    assert(dsicarplay_audio_ack(d, 17, 2) && !d->media.granted);
    assert(!dsicarplay_media_begin(d, 2, now + 5000 + WAI_PREPARE_MS));
    dsicarplay_close(d);
    d = create();
    assert(dsicarplay_media_begin(d, 1, now + WAI_PREPARE_MS));
    assert(dsicarplay_media_prepared(d, d->media.stream));
    d->media.published = 1;
    dsicarplay_session(d, 0);
    assert(dsicarplay_audio_ack(d, 17, 2) && !d->media.granted);
    dsicarplay_session(d, 1);
    assert(!dsicarplay_media_begin(d, 2, now + WAI_PREPARE_MS));
    dsicarplay_close(d);
    cp_log_puts("HMI: subscription confirmation versus ordinary updates, wrong client/type, "
                "unsolicited/late ACK, live grant, ACK without ownership, owner loss, shared "
                "deadline, cancel PASS");
    cp_log_stop();
    return 0;
}
