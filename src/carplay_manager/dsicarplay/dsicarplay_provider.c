#define _POSIX_C_SOURCE 200809L
#include "dsicarplay_internal.h"
#include "../airplay/clock.h"
#include "../../common/wireless_audio/audio_ipc.h"
#include "../input/knob_protocol.h"
#include <time.h>
#include "../../common/async_log.h"
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
int dsicarplay_audio_publication_validity(struct wd_client *c, int negotiated) {
    int validity = negotiated ? DM_VALID : DM_INVALID;
    /* CONFIRM targets only unconfirmed Java listeners. A subsequent audio
     * change must reach ordinary listeners even if a subscription is pending. */
    if (c->confirm & (1u << DM_ATTRIBUTE_AUDIO)) {
        c->confirm &= ~(1u << DM_ATTRIBUTE_AUDIO);
        validity |= DM_CONFIRM;
    } else {
        c->audio_changed = 0;
    }
    return validity;
}
struct wd_audio_transaction *dsicarplay_audio_transaction(struct dsicarplay_provider *d) {
    struct wd_audio_transaction *roles[] = {&d->telephony, &d->microphone, &d->alert, &d->media};
    /* Publish each prepared request independently. Granted higher-priority
     * roles cannot starve a newly prepared lower-priority request. */
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); ++i) {
        if (roles[i]->prepared && !roles[i]->failed && roles[i]->pending &&
            !roles[i]->acknowledged) {
            return roles[i];
        }
    }
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); ++i) {
        if (roles[i]->prepared && !roles[i]->failed && (roles[i]->pending || roles[i]->granted)) {
            return roles[i];
        }
    }
    return &d->media;
}
/* Called under the DSI mutex; publication does not require phone ownership. */
int dsicarplay_media_publication_ready(struct dsicarplay_provider *d, struct wd_client *c,
                                       uint64_t now) {
    struct wd_audio_transaction *t = dsicarplay_audio_transaction(d);
    return d->ready && d->valid && !d->stopping && !d->native_failed &&
           d->configuration_client == c->id && !c->media_retired &&
           (c->notifications & (1u << DM_ATTRIBUTE_AUDIO)) && t->client == c->id && !t->failed &&
           t->prepared && t->generation == d->generation &&
           ((t->pending && now < t->deadline) || t->granted);
}
/* Caller holds the model mutex. Repeated notification delivery must not
 * extend the ACK budget, including confirmation plus ordinary delivery. */
int dsicarplay_media_dispatch_begin(struct dsicarplay_provider *d, struct wd_client *c,
                                    uint64_t now) {
    struct wd_audio_transaction *t = dsicarplay_audio_transaction(d);
    if (!dsicarplay_media_publication_ready(d, c, now) || !t->pending) {
        return 0;
    }
    if (!t->published) {
        t->deadline = now + WD_AUDIO_ACK_TIMEOUT_MS;
    }
    t->published = t->dispatching = 1;
    t->dispatch_ack = 0;
    return 1;
}
const char *dsicarplay_error_name(enum wd_error error) {
    static const char *const names[WD_ERROR_COUNT] = {"ok",
                                                      "provider_unavailable",
                                                      "invalid_arguments",
                                                      "invalid_resource_array",
                                                      "invalid_app_array",
                                                      "invalid_reason_string",
                                                      "unknown_client",
                                                      "ack_unavailable",
                                                      "provider_stopping",
                                                      "native_failed",
                                                      "observe_mode",
                                                      "session_not_ready",
                                                      "queue_full",
                                                      "session_closed",
                                                      "plist_encode_failed",
                                                      "cseq_unavailable",
                                                      "header_encode_failed",
                                                      "event_queue_failed",
                                                      "response_timeout",
                                                      "phone_rejected",
                                                      "stale_generation",
                                                      "invalid_configuration",
                                                      "input_focus_unavailable",
                                                      "start_timeout"};
    return (unsigned)error < WD_ERROR_COUNT ? names[error] : "invalid_local_error";
}
static void failure_locked(struct dsicarplay_provider *d, unsigned client, enum wd_error error,
                           unsigned cseq, int detail, unsigned kind) {
    unsigned i;
    if (kind > DM_COMMAND_COUNT) {
        kind = DM_COMMAND_COUNT;
    }
    for (i = 0; i < WD_CLIENT_LIMIT; i++) {
        if (client && d->clients[i].id == client) {
            struct wd_client *c = &d->clients[i];
            c->error[kind] |= 1u << error;
            c->failures[kind][error].cseq = cseq;
            c->failures[kind][error].detail = detail;
            c->failures[kind][error].request_type = dm_request_type(kind);
            dsicarplay_signal(d);
            break;
        }
    }
    cp_log_printf("dsicarplay=mode_completion client=%u cseq=%u reason=%s detail=%d rpc=%s\n",
                  client, cseq, dsicarplay_error_name(error), detail, dm_command_name(kind));
}
static void request_failure_locked(struct dsicarplay_provider *d, const struct dm_request *q,
                                   enum wd_error error) {
    for (unsigned i = 0; i < (q->input_events ? q->input_events : 1); ++i) {
        failure_locked(d, q->client, error, 0, 0, q->kind);
    }
}
static void audio_cancel_locked(struct dsicarplay_provider *d, struct wd_audio_transaction *t) {
    unsigned i;
    if (t->published && (t == &d->media || (t->pending && !t->acknowledged))) {
        for (i = 0; i < WD_CLIENT_LIMIT; ++i) {
            if (d->clients[i].id == t->client) {
                d->clients[i].media_retired = 1;
                d->clients[i].audio_changed = 1;
            }
        }
    }
    t->pending = t->acknowledged = t->granted = 0;
    t->failed = 1;
    if (t != &d->media) {
        for (i = 0; i < WD_CLIENT_LIMIT; ++i) {
            if (d->clients[i].id == t->client) {
                d->clients[i].audio_changed = 1;
            }
        }
    }
    dsicarplay_signal(d);
}
static void audio_cancel(struct dsicarplay_provider *d, struct wd_audio_transaction *t) {
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    audio_cancel_locked(d, t);
    pthread_mutex_unlock(&d->mutex);
}
static int audio_begin(struct dsicarplay_provider *d, struct wd_audio_transaction *t,
                       int audio_type, uint64_t stream, uint64_t deadline) {
    unsigned i;
    int result = 0, owner = AM_NONE;
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    /* A completed transaction permits another stream on this proxy, but
     * its HMI route must be requested and acknowledged again. Cancelled
     * unanswered transactions still retire the proxy. */
    owner = d->state.audio;
    if (d->ready && d->valid && !d->stopping && !d->native_failed && !t->pending &&
        airplay_clock_now_ms() < deadline) {
        for (i = 0; i < WD_CLIENT_LIMIT; ++i) {
            struct wd_client *c = &d->clients[i];
            if (!c->id || c->id != d->configuration_client || c->media_retired ||
                !(c->notifications & (1u << DM_ATTRIBUTE_AUDIO))) {
                continue;
            }
            memset(t, 0, sizeof(*t));
            t->audio_type = audio_type;
            t->stream = stream;
            t->client = c->id;
            t->generation = d->generation;
            t->deadline = deadline;
            t->pending = 1;
            /* SETUP registers the transaction. Successful audio-service
             * preparation schedules the type notification separately. */
            dsicarplay_signal(d);
            result = 1;
            break;
        }
    }
    pthread_mutex_unlock(&d->mutex);
    cp_log_printf("audio_hmi stage=begin stream=%llu accepted=%d owner=%d "
                  "deadline_ms=%llu\n",
                  (unsigned long long)stream, result, owner, (unsigned long long)deadline);
    return result;
}
static int audio_prepared(struct dsicarplay_provider *d, struct wd_audio_transaction *t,
                          uint64_t stream) {
    unsigned i;
    int accepted = 0, changed = 0;
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    if (t->stream == stream && !t->failed && d->ready && d->valid && !d->stopping &&
        !d->native_failed && t->generation == d->generation &&
        (t->granted || (t->pending && airplay_clock_now_ms() < t->deadline))) {
        for (i = 0; i < WD_CLIENT_LIMIT; ++i) {
            struct wd_client *c = &d->clients[i];
            if (c->id && c->id == t->client && c->id == d->configuration_client &&
                !c->media_retired && (c->notifications & (1u << DM_ATTRIBUTE_AUDIO))) {
                if (!t->prepared) {
                    t->prepared = changed = 1;
                    t->deadline = airplay_clock_now_ms() + WD_AUDIO_PUBLICATION_TIMEOUT_MS;
                    c->audio_changed = 1;
                    dsicarplay_signal(d);
                }
                accepted = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&d->mutex);
    if (changed) {
        cp_log_printf("audio_hmi stage=stream_prepared stream=%llu accepted=%d\n",
                      (unsigned long long)stream, accepted);
    }
    return accepted;
}
static int audio_poll(struct dsicarplay_provider *d, struct wd_audio_transaction *t,
                      uint64_t stream, uint64_t now) {
    unsigned i, live = 0;
    int result;
    if (!d) {
        return WD_MEDIA_FAILED;
    }
    pthread_mutex_lock(&d->mutex);
    for (i = 0; i < WD_CLIENT_LIMIT; ++i) {
        if (d->clients[i].id && d->clients[i].id == t->client &&
            (d->clients[i].notifications & (1u << DM_ATTRIBUTE_AUDIO))) {
            live = 1;
        }
    }
    if (!live || t->client != d->configuration_client || !d->ready || !d->valid || d->stopping ||
        d->native_failed || t->generation != d->generation ||
        (t->pending && !t->acknowledged && now >= t->deadline)) {
        audio_cancel_locked(d, t);
    }
    if (t->pending && !t->failed && t->acknowledged && !t->dispatching) {
        t->pending = 0;
        t->granted = 1;
    }
    result = t->stream != stream || t->failed ? WD_MEDIA_FAILED
             : t->granted && t->focus_lost    ? WD_MEDIA_FOCUS_LOST
             : t->granted                     ? WD_MEDIA_GRANTED
                                              : WD_MEDIA_PENDING;
    pthread_mutex_unlock(&d->mutex);
    return result;
}
void dsicarplay_media_release(struct dsicarplay_provider *d, uint64_t stream) {
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    struct wd_audio_transaction *t = &d->media;
    if (t->stream == stream) {
        /* The ordinary HMI ACK already completed this grant. Revoking its PCM
         * backend does not leave an unanswered request to poison the next one.
         * Keep cancel's retirement rule for pending/unconfirmed publication. */
        if (t->granted && t->acknowledged && !t->pending && !t->dispatching) {
            t->published = 0;
            for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
                if (d->clients[i].id == t->client) {
                    d->clients[i].audio_changed = 1;
                }
            }
        }
        audio_cancel_locked(d, t);
    }
    pthread_mutex_unlock(&d->mutex);
}
int dsicarplay_media_begin(struct dsicarplay_provider *d, uint64_t stream, uint64_t deadline) {
    return d ? audio_begin(d, &d->media, DM_AUDIO_MEDIA, stream, deadline) : 0;
}
int dsicarplay_media_prepared(struct dsicarplay_provider *d, uint64_t stream) {
    return d ? audio_prepared(d, &d->media, stream) : 0;
}
int dsicarplay_media_poll(struct dsicarplay_provider *d, uint64_t stream, uint64_t now) {
    return d ? audio_poll(d, &d->media, stream, now) : WD_MEDIA_FAILED;
}
void dsicarplay_microphone_cancel(struct dsicarplay_provider *d) {
    if (d) {
        audio_cancel(d, &d->microphone);
    }
}
int dsicarplay_microphone_capture_enabled(struct dsicarplay_provider *d) {
    int enabled = 0;
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    /* One rule for USB and WLAN (user-approved, 2026-11-08): capture only while
     * the current session's modes report Siri recognizing on the phone. */
    enabled = !d->microphone.capture_paused && d->valid && d->state.speech == AM_CONTROLLER &&
              d->state.speech_mode == AM_SPEECH_RECOGNIZING;
    pthread_mutex_unlock(&d->mutex);
    return enabled;
}
/* Each non-media role keeps its own transaction and ACK identity. */
int dsicarplay_main_output_begin(struct dsicarplay_provider *d, unsigned role, uint64_t stream,
                                 uint64_t deadline) {
    int type = role == WAI_OUTPUT_ALERT ? DM_AUDIO_ALERT : DM_AUDIO_TELEPHONY;
    if (role != WAI_OUTPUT_ALERT && role != WAI_OUTPUT_TELEPHONY) {
        return 0;
    }
    return d ? audio_begin(d, role == WAI_OUTPUT_ALERT ? &d->alert : &d->telephony, type, stream,
                           deadline)
             : 0;
}
int dsicarplay_microphone_begin(struct dsicarplay_provider *d, uint64_t stream, uint64_t deadline) {
    return d ? audio_begin(d, &d->microphone, DM_AUDIO_SPEECH_RECOGNITION, stream, deadline) : 0;
}
static struct wd_audio_transaction *voice_transaction(struct dsicarplay_provider *d,
                                                      uint64_t stream) {
    return d->alert.stream == stream       ? &d->alert
           : d->telephony.stream == stream ? &d->telephony
                                           : &d->microphone;
}
void dsicarplay_audio_release(struct dsicarplay_provider *d, uint64_t stream) {
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    struct wd_audio_transaction *t = voice_transaction(d, stream);
    if (t->stream == stream) {
        audio_cancel_locked(d, t);
    }
    pthread_mutex_unlock(&d->mutex);
}
int dsicarplay_microphone_prepared(struct dsicarplay_provider *d, uint64_t stream) {
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    struct wd_audio_transaction *t = voice_transaction(d, stream);
    pthread_mutex_unlock(&d->mutex);
    return audio_prepared(d, t, stream);
}
int dsicarplay_microphone_poll(struct dsicarplay_provider *d, uint64_t stream, uint64_t now) {
    if (!d) {
        return WD_MEDIA_FAILED;
    }
    pthread_mutex_lock(&d->mutex);
    struct wd_audio_transaction *t = voice_transaction(d, stream);
    pthread_mutex_unlock(&d->mutex);
    return audio_poll(d, t, stream, now);
}
int dsicarplay_audio_ack(struct dsicarplay_provider *d, unsigned client, int audio_type) {
    unsigned i;
    int accepted = 0, matched = 0;
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    struct wd_audio_transaction *t = audio_type == DM_AUDIO_MEDIA       ? &d->media
                                     : audio_type == DM_AUDIO_ALERT     ? &d->alert
                                     : audio_type == DM_AUDIO_TELEPHONY ? &d->telephony
                                                                        : &d->microphone;
    if (!d->stopping) {
        for (i = 0; i < WD_CLIENT_LIMIT; i++) {
            if (client && d->clients[i].id == client) {
                d->clients[i].audio_ack_received = 1;
                d->clients[i].audio_ack_type = audio_type;
                accepted = 1;
                if (t->pending && t->published && !t->failed && !d->clients[i].media_retired &&
                    t->client == client && d->configuration_client == client &&
                    (d->clients[i].notifications & (1u << DM_ATTRIBUTE_AUDIO)) &&
                    t->generation == d->generation && d->ready && d->valid &&
                    audio_type == t->audio_type && airplay_clock_now_ms() < t->deadline) {
                    if (t->dispatching) {
                        t->dispatch_ack = 1;
                    } else {
                        t->acknowledged = 1;
                        struct wd_audio_transaction *next = dsicarplay_audio_transaction(d);
                        if (next != t && next->prepared && next->pending && !next->acknowledged) {
                            d->clients[i].audio_changed = 1;
                        }
                        matched = 1;
                    }
                }
                dsicarplay_signal(d);
                break;
            }
        }
    }
    pthread_mutex_unlock(&d->mutex);
    cp_log_printf("dsicarplay=responseUpdateMainAudioType client=%u type=%d available=%d "
                  "accepted=%d matched=%d\n",
                  client, audio_type, audio_type > DM_AUDIO_UNKNOWN, accepted, matched);
    return accepted;
}
void dsicarplay_signal(struct dsicarplay_provider *d) {
    const unsigned char wake = 1;
    /* Pipe bytes are wakeup data, not diagnostic output. EAGAIN means a wake
     * is already pending; the mutex protects the actual work. */
    if (write(d->wake[1], &wake, sizeof(wake)) < 0 && errno != EAGAIN && errno != EINTR) {
        cp_log_printf("dsicarplay=wakeup_failed errno=%d\n", errno);
    }
    pthread_cond_signal(&d->condition);
}
int dsicarplay_extension_attach(struct dsicarplay_provider *d, void *agent) {
    if (!d->extension.attach) {
        return 1;
    }
    pthread_mutex_lock(&d->mutex);
    int allowed =
        agent && d->native_started && !d->native_failed && !d->stopping && !d->extension_started;
    if (allowed) {
        d->extension_started = 1;
    }
    pthread_mutex_unlock(&d->mutex);
    return allowed && d->extension.attach(d->extension.context, agent);
}
void dsicarplay_extension_withdraw(struct dsicarplay_provider *d) {
    if (d->extension_started && !d->extension_withdrawn) {
        d->extension_withdrawn = 1;
        d->extension.withdraw(d->extension.context);
    }
}
int dsicarplay_extension_finish(struct dsicarplay_provider *d) {
    if (d->retain_native) {
        return 0;
    }
    if (!d->extension_started || d->extension_detached) {
        return 1;
    }
    if (!d->extension_withdrawn || !d->extension.detached(d->extension.context)) {
        d->retain_native = 1;
        return 0;
    }
    d->extension_detached = 1;
    return 1;
}
struct dsicarplay_provider *
dsicarplay_start_extended(const char *framework, int active,
                          const struct dsicarplay_extension *extension) {
    if (extension &&
        (!framework || !extension->attach || !extension->withdraw || !extension->detached)) {
        return NULL;
    }
    struct dsicarplay_provider *d = calloc(1, sizeof(*d));
    int i;
    if (!d) {
        return NULL;
    }
    d->wake[0] = d->wake[1] = -1;
    if (pthread_mutex_init(&d->mutex, NULL)) {
        free(d);
        return NULL;
    }
    if (pthread_cond_init(&d->condition, NULL)) {
        pthread_mutex_destroy(&d->mutex);
        free(d);
        return NULL;
    }
    if (pipe(d->wake)) {
        goto fail;
    }
    for (i = 0; i < 2; i++) {
        int flags = fcntl(d->wake[i], F_GETFL, 0);
        if (flags < 0 || fcntl(d->wake[i], F_SETFL, flags | O_NONBLOCK) < 0 ||
            fcntl(d->wake[i], F_SETFD, FD_CLOEXEC) < 0) {
            goto fail;
        }
    }
    d->generation = 1;
    d->next_client = 1;
    d->active = active;
    d->framework = framework;
    if (extension) {
        d->extension = *extension;
    }
    if (framework) {
#ifdef __QNXNTO__
        if (pthread_create(&d->thread, NULL, dsicarplay_native_worker, d)) {
            goto fail;
        }
        d->thread_started = 1;
#else
        cp_log_puts("dsicarplay=unsupported_native_host");
        goto fail;
#endif
    }
    return d;
fail:
    for (i = 0; i < 2; i++) {
        if (d->wake[i] >= 0) {
            close(d->wake[i]);
        }
    }
    pthread_cond_destroy(&d->condition);
    pthread_mutex_destroy(&d->mutex);
    free(d);
    return NULL;
}
static int now_playing_dirty_locked(const struct dsicarplay_provider *, const struct wd_client *);
int dsicarplay_close(struct dsicarplay_provider *d) {
    if (!d) {
        return 1;
    }
    dsicarplay_phone_end(d);
    pthread_mutex_lock(&d->mutex);
    if (d->thread_started && d->native_started && !d->native_failed) {
        struct timespec until;
        if (!clock_gettime(CLOCK_REALTIME, &until)) {
            until.tv_sec += WD_DSI_DRAIN_MS / 1000u;
            for (;;) {
                int pending = 0;
                for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
                    const struct wd_client *c = &d->clients[i];
                    if (c->id &&
                        (now_playing_dirty_locked(d, c) ||
                         ((c->notifications & (1u << DM_ATTRIBUTE_CALLS) && c->call_count) ||
                          (c->notifications & (1u << DM_ATTRIBUTE_TELEPHONY) &&
                           c->phone_revision != d->phone.revisions[IAP2_PHONE_COMMUNICATIONS])))) {
                        pending = 1;
                    }
                }
                if (!pending || d->native_failed ||
                    pthread_cond_timedwait(&d->condition, &d->mutex, &until) == ETIMEDOUT) {
                    break;
                }
            }
        }
    }
    d->stopping = 1;
    d->count = 0;
    dsicarplay_signal(d);
    pthread_mutex_unlock(&d->mutex);
    if (d->thread_started) {
        pthread_join(d->thread, NULL);
        d->thread_started = 0;
    }
    if (d->retain_native) {
        cp_log_puts("dsicarplay=shutdown_retained reason=shared_service_dependencies");
        return 0;
    }
    close(d->wake[0]);
    close(d->wake[1]);
    pthread_cond_destroy(&d->condition);
    pthread_mutex_destroy(&d->mutex);
    free(d);
    return 1;
}
int dsicarplay_wakeup(const struct dsicarplay_provider *d) {
    return d ? d->wake[0] : -1;
}
void dsicarplay_drain(struct dsicarplay_provider *d) {
    unsigned char bytes[64];
    if (!d) {
        return;
    }
    while (read(d->wake[0], bytes, sizeof(bytes)) > 0) {
    }
    struct timespec observed;
    uint64_t wake_ns = 0;
    if (!clock_gettime(CLOCK_MONOTONIC, &observed)) {
        wake_ns = (uint64_t)observed.tv_sec * AP_TIME_NS_PER_SECOND + (unsigned)observed.tv_nsec;
    }
    pthread_mutex_lock(&d->mutex);
    for (unsigned i = 0; i < d->count; ++i) {
        struct dm_request *q = &d->queue[(d->head + i) % DM_QUEUE_CAPACITY];
        if (q->input_received_ns && !q->input_wake_ns && wake_ns >= q->input_received_ns) {
            q->input_wake_ns = wake_ns;
        }
    }
    pthread_mutex_unlock(&d->mutex);
}
int dsicarplay_call_status(unsigned status) {
    switch (status) {
    case IAP2_CALL_ACTIVE:
        return WD_CALL_ACTIVE;
    case IAP2_CALL_HELD:
        return WD_CALL_HELD;
    case IAP2_CALL_SENDING:
    case IAP2_CALL_RINGING:
    case IAP2_CALL_CONNECTING:
        return WD_CALL_CONNECTING;
    default:
        return WD_CALL_DISCONNECTED;
    }
}
int dsicarplay_call_direction(unsigned direction) {
    switch (direction) {
    case IAP2_CALL_INCOMING:
        return WD_CALL_INCOMING;
    case IAP2_CALL_OUTGOING:
        return WD_CALL_OUTGOING;
    default:
        return WD_CALL_UNKNOWN;
    }
}
void dsicarplay_phone_subscribe_locked(struct dsicarplay_provider *d, struct wd_client *c,
                                       unsigned id) {
    ++c->phone_subscription;
    c->phone_retry_after = 0;
    c->now_playing_retry_after = 0;
    if (id == DM_ATTRIBUTE_TEXT_INPUT) {
        c->text_input_retry_after = 0;
    }
    if (id == DM_ATTRIBUTE_COVERART) {
        c->coverart_revision = 0;
        c->coverart_retry_after = 0;
    }
    if (id >= DM_ATTRIBUTE_TRACK && id <= DM_ATTRIBUTE_POSITION) {
        c->now_playing_revision[id - DM_ATTRIBUTE_TRACK] = 0;
    }
    if (id == DM_ATTRIBUTE_CALLS && !c->call_count) {
        /* Repeated subscriptions must retain queued call transitions. */
        c->call_head = 0;
        c->call_count = 1;
        c->call_queue[0].calls = d->phone.calls;
        c->call_queue[0].revision = d->phone.revisions[IAP2_PHONE_CALLS];
    } else if (id == DM_ATTRIBUTE_TELEPHONY) {
        c->phone_revision = 0;
    }
}
void dsicarplay_phone_reset_locked(struct dsicarplay_provider *d) {
    uint64_t phone = d->phone.revisions[IAP2_PHONE_COMMUNICATIONS] + 1;
    uint64_t calls = d->phone.revisions[IAP2_PHONE_CALLS] + 1;
    memset(&d->phone, 0, sizeof(d->phone));
    d->phone.revisions[IAP2_PHONE_COMMUNICATIONS] = phone;
    d->phone.revisions[IAP2_PHONE_CALLS] = calls;
    uint64_t media_revisions[IAP2_NP_ATTRIBUTE_COUNT];
    for (unsigned i = 0; i < IAP2_NP_ATTRIBUTE_COUNT; ++i) {
        media_revisions[i] = d->now_playing.revisions[i] + 1;
    }
    memset(&d->now_playing, 0, sizeof(d->now_playing));
    memcpy(d->now_playing.revisions, media_revisions, sizeof(media_revisions));
    uint64_t coverart_revision = d->coverart.revision + 1;
    memset(&d->coverart, 0, sizeof(d->coverart));
    d->coverart.revision = coverart_revision;
    ++d->phone_epoch;
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
        struct wd_client *c = &d->clients[i];
        /* Session end withdraws queued old-phone transitions immediately. */
        memset(c->call_queue, 0, sizeof(c->call_queue));
        c->call_head = c->call_count = 0;
        c->phone_retry_after = 0;
        c->now_playing_retry_after = 0;
        c->coverart_retry_after = 0;
        c->now_playing_position_changed = 0;
        if (c->notifications & (1u << DM_ATTRIBUTE_CALLS)) {
            dsicarplay_phone_subscribe_locked(d, c, DM_ATTRIBUTE_CALLS);
        }
    }
    dsicarplay_signal(d);
}
void dsicarplay_phone_end(struct dsicarplay_provider *d) {
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->phone_open) {
        dsicarplay_phone_reset_locked(d);
    }
    d->phone_open = 0;
    pthread_mutex_unlock(&d->mutex);
}
uint64_t dsicarplay_phone_begin(struct dsicarplay_provider *d) {
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    dsicarplay_phone_reset_locked(d);
    d->phone_open = 1;
    uint64_t epoch = d->phone_epoch;
    pthread_mutex_unlock(&d->mutex);
    return epoch;
}
int dsicarplay_phone_pending_locked(const struct dsicarplay_provider *d,
                                    const struct wd_client *c) {
    return airplay_clock_now_ms() >= c->phone_retry_after &&
           ((c->notifications & (1u << DM_ATTRIBUTE_CALLS) && c->call_count) ||
            (c->notifications & (1u << DM_ATTRIBUTE_TELEPHONY) &&
             (c->phone_revision != d->phone.revisions[IAP2_PHONE_COMMUNICATIONS] ||
              c->confirm & (1u << DM_ATTRIBUTE_TELEPHONY))));
}
static int now_playing_dirty_locked(const struct dsicarplay_provider *d,
                                    const struct wd_client *c) {
    for (unsigned i = 0; i < IAP2_NP_ATTRIBUTE_COUNT; ++i) {
        unsigned bit = 1u << (DM_ATTRIBUTE_TRACK + i);
        if ((c->notifications & bit) &&
            ((c->confirm & bit) || c->now_playing_revision[i] != d->now_playing.revisions[i] ||
             (i == IAP2_NP_POSITION && c->now_playing_position_changed))) {
            return 1;
        }
    }
    return 0;
}
int dsicarplay_now_playing_pending_locked(const struct dsicarplay_provider *d,
                                          const struct wd_client *c) {
    return airplay_clock_now_ms() >= c->now_playing_retry_after && now_playing_dirty_locked(d, c);
}
int dsicarplay_coverart_pending_locked(const struct dsicarplay_provider *d,
                                       const struct wd_client *c) {
    unsigned bit = 1u << DM_ATTRIBUTE_COVERART;
    return airplay_clock_now_ms() >= c->coverart_retry_after && (c->notifications & bit) &&
           ((c->confirm & bit) || c->coverart_revision != d->coverart.revision);
}
int dsicarplay_coverart_update(struct dsicarplay_provider *d, uint64_t epoch, const char *path,
                               uint32_t id) {
    if (!d || (path && (!*path || strlen(path) >= WD_COVERART_PATH_BYTES))) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int ok = d->phone_open && epoch == d->phone_epoch && !d->stopping && !d->native_failed;
    unsigned valid = path != NULL;
    if (ok && (d->coverart.valid != valid ||
               (valid && (d->coverart.id != id || strcmp(d->coverart.path, path))))) {
        if (valid) {
            strcpy(d->coverart.path, path);
        } else {
            memset(d->coverart.path, 0, sizeof(d->coverart.path));
        }
        d->coverart.id = valid ? id : 0;
        d->coverart.valid = valid;
        ++d->coverart.revision;
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
    return ok;
}
int dsicarplay_now_playing_update(struct dsicarplay_provider *d, uint64_t epoch,
                                  const struct iap2_now_playing_state *state) {
    if (!d) {
        return 1;
    }
    pthread_mutex_lock(&d->mutex);
    int ok = d->phone_open && epoch == d->phone_epoch && !d->stopping && !d->native_failed;
    if (ok) {
        if (memcmp(&d->now_playing.track, &state->track, sizeof(state->track))) {
            d->now_playing.track = state->track;
            ++d->now_playing.revisions[IAP2_NP_TRACK];
            ++d->now_playing.revisions[IAP2_NP_POSITION];
        }
        if (memcmp(&d->now_playing.playback, &state->playback, sizeof(state->playback))) {
            d->now_playing.playback = state->playback;
            ++d->now_playing.revisions[IAP2_NP_PLAYBACK];
        }
        if (memcmp(&d->now_playing.position, &state->position, sizeof(state->position))) {
            d->now_playing.position = state->position;
            ++d->now_playing.revisions[IAP2_NP_POSITION];
        }
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
    return ok;
}
int dsicarplay_phone_update(struct dsicarplay_provider *d, uint64_t epoch,
                            const struct iap2_phone_state *state, enum iap2_phone_family family) {
    if (!d) {
        return 1; /* Observe-only receiver still owns its decoded state. */
    }
    int ok = 0;
    pthread_mutex_lock(&d->mutex);
    if (!d->phone_open || epoch != d->phone_epoch || d->stopping || d->native_failed) {
        goto done;
    }
    if (family == IAP2_PHONE_CALLS) {
        if (state->calls.count > IAP2_PHONE_CALL_LIMIT) {
            goto done;
        }
        if (!memcmp(&d->phone.calls, &state->calls, sizeof(state->calls))) {
            ok = 1;
            goto done;
        }
        for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
            struct wd_client *c = &d->clients[i];
            if (c->id && c->notifications & (1u << DM_ATTRIBUTE_CALLS) &&
                c->call_count == WD_PHONE_QUEUE_CAPACITY) {
                cp_log_printf("dsicarplay=phone_queue_full client=%u action=close_session\n",
                              c->id);
                goto done;
            }
        }
        d->phone.calls = state->calls;
        ++d->phone.revisions[IAP2_PHONE_CALLS];
        for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
            struct wd_client *c = &d->clients[i];
            if (!c->id || !(c->notifications & (1u << DM_ATTRIBUTE_CALLS))) {
                continue;
            }
            unsigned at = (c->call_head + c->call_count++) % WD_PHONE_QUEUE_CAPACITY;
            c->call_queue[at].calls = state->calls;
            c->call_queue[at].revision = d->phone.revisions[IAP2_PHONE_CALLS];
        }
    } else if (family == IAP2_PHONE_COMMUNICATIONS) {
        d->phone.communications = state->communications;
        ++d->phone.revisions[IAP2_PHONE_COMMUNICATIONS];
    } else if (family == IAP2_PHONE_POWER) {
        d->phone.power = state->power;
        ++d->phone.revisions[IAP2_PHONE_POWER];
        cp_log_printf("dsicarplay=power_state present=0x%x external=%u charging=%u level=%u "
                      "consumer=wireless_diagnostics\n",
                      state->power.present, state->power.external, state->power.charging,
                      state->power.level);
    } else {
        goto done;
    }
    dsicarplay_signal(d);
    ok = 1;
    cp_log_printf("dsicarplay=phone_state family=%u epoch=%llu revision=%llu\n", (unsigned)family,
                  (unsigned long long)epoch, (unsigned long long)d->phone.revisions[family]);
done:
    pthread_mutex_unlock(&d->mutex);
    return ok;
}
int dsicarplay_text_input_pending_locked(const struct dsicarplay_provider *d,
                                         const struct wd_client *c) {
    unsigned bit = 1u << DM_ATTRIBUTE_TEXT_INPUT;
    return c->id && airplay_clock_now_ms() >= c->text_input_retry_after &&
           (c->notifications & bit) &&
           ((c->confirm & bit) || c->text_input_revision != d->text_input.revision);
}
int dsicarplay_text_input(struct dsicarplay_provider *d, int state) {
    if (!d || (state != DM_TEXT_INPUT_INACTIVE && state != DM_TEXT_INPUT_ACTIVE)) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int accepted = d->ready && !d->stopping;
    if (accepted && (!d->text_input.valid || d->text_input.state != state)) {
        d->text_input.state = state;
        d->text_input.valid = 1;
        ++d->text_input.revision;
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
    return accepted;
}
void dsicarplay_session(struct dsicarplay_provider *d, int ready) {
    unsigned i;
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (!ready && d->ready) {
        dsicarplay_phone_reset_locked(d);
        d->phone_open = 0;
    }
    if (d->ready != ready) {
        if (!ready) {
            audio_cancel_locked(d, &d->media);
            audio_cancel_locked(d, &d->microphone);
            audio_cancel_locked(d, &d->alert);
            audio_cancel_locked(d, &d->telephony);
            for (i = 0; i < d->count; i++) {
                request_failure_locked(d, &d->queue[(d->head + i) % DM_QUEUE_CAPACITY],
                                       WD_ERR_SESSION_CLOSED);
            }
        }
        d->text_input.valid = 0;
        d->text_input.state = DM_TEXT_INPUT_INACTIVE;
        ++d->text_input.revision;
        for (i = 0; i < WD_CLIENT_LIMIT; ++i) {
            d->clients[i].text_input_retry_after = 0;
        }
        d->input_failed = 0;
        d->ready = ready;
        ++d->generation;
        d->head = d->count = 0;
        d->valid = 0;
        memset(&d->state, 0, sizeof(d->state));
        for (i = 0; i < WD_CLIENT_LIMIT; i++) {
            if (d->clients[i].id) {
                d->clients[i].changed = 1;
                d->clients[i].audio_ack_received = 0;
                d->clients[i].audio_ack_type = DM_AUDIO_UNKNOWN;
                d->clients[i].button_releases = 0;
                d->clients[i].siri_release = 0;
            }
        }
        d->host_button_releases = 0;
        d->host_siri_release = 0;
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
}
void dsicarplay_state(struct dsicarplay_provider *d, const struct dm_state *state) {
    unsigned i;
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->ready) {
        int audio_gained = d->state.audio != AM_CONTROLLER && state->audio == AM_CONTROLLER;
        if (!d->valid || d->state.screen != state->screen) {
            ++d->input_focus_generation;
        }
        if ((d->media.pending || d->media.granted || d->media.dispatching) &&
            d->state.audio == AM_CONTROLLER && state->audio != AM_CONTROLLER) {
            /* A completed ACK has no outstanding same-type transaction to
             * confuse with a late reply. Pause revokes playback ownership,
             * not that grant. Pending transactions remain non-reusable. */
            if (d->media.granted) {
                d->media.focus_lost = 1;
            } else {
                audio_cancel_locked(d, &d->media);
            }
        }
        if (state->audio == AM_CONTROLLER) {
            d->media.focus_lost = 0;
        }
        struct wd_audio_transaction *outputs[] = {&d->alert, &d->telephony};
        for (unsigned n = 0; n < sizeof(outputs) / sizeof(outputs[0]); ++n) {
            struct wd_audio_transaction *t = outputs[n];
            if ((t->pending || t->granted) &&
                ((d->state.audio == AM_CONTROLLER && state->audio != AM_CONTROLLER) ||
                 (t == &d->telephony && d->state.phone == AM_CONTROLLER &&
                  state->phone != AM_CONTROLLER))) {
                audio_cancel_locked(d, t);
            }
        }
        if ((d->microphone.pending || d->microphone.granted) &&
            d->microphone.audio_type == DM_AUDIO_SPEECH_RECOGNITION) {
            if (d->state.speech == AM_CONTROLLER && state->speech != AM_CONTROLLER) {
                audio_cancel_locked(d, &d->microphone);
            } else if (state->speech == AM_CONTROLLER &&
                       state->speech_mode == AM_SPEECH_RECOGNIZING) {
                d->microphone.capture_paused = 0;
            } else if (d->state.speech_mode == AM_SPEECH_RECOGNIZING &&
                       state->speech_mode == AM_SPEECH_SPEAKING) {
                d->microphone.capture_paused = 1;
            }
        }
        d->state = *state;
        d->valid = 1;
        for (i = 0; i < WD_CLIENT_LIMIT; i++) {
            struct wd_client *c = &d->clients[i];
            if (!c->id) {
                continue;
            }
            c->changed = 1;
            /* Stock HMI clears currentActiveResource on HU audio ownership,
             * then waits for updateMainAudioType when the phone takes it.
             * Publish the current type after updateMode on the same native AO.
             * This restores an existing transaction; do not renew its ACK budget
             * or fabricate a new grant. A closed/retired route cannot replay. */
            if (audio_gained && dsicarplay_audio_transaction(d) == &d->media &&
                d->media.published &&
                dsicarplay_media_publication_ready(d, c, airplay_clock_now_ms())) {
                c->audio_changed = 1;
                cp_log_printf(
                    "audio_hmi stage=owner_restored client=%u stream=%llu replay_type=%d\n", c->id,
                    (unsigned long long)d->media.stream, d->media.audio_type);
            }
        }
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
}
/* Called under the DSI mutex. Media follows audio focus, independent of the UI. */
static int input_focus(const struct dsicarplay_provider *d, const struct dm_request *q) {
    return d->valid && (dm_media_button(q) ? d->state.audio : d->state.screen) == AM_CONTROLLER;
}
/* A press and its release, a Siri START and its STOP: two queue events. */
enum { WD_BUTTON_PAIR_EVENTS = 2, WD_SIRI_PAIR_EVENTS = 2 };
/* Validated buttons (dm_validate) are small enumerators; one bit each. */
static unsigned button_release_bit(const struct dm_request *q) {
    return 1u << q->argument;
}
static unsigned *button_release_mask(struct dsicarplay_provider *d, unsigned client) {
    if (!client) {
        return &d->host_button_releases;
    }
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
        if (d->clients[i].id == client) {
            return &d->clients[i].button_releases;
        }
    }
    return NULL;
}
static unsigned bits(unsigned mask) {
    unsigned n = 0;
    for (; mask; mask &= mask - 1u) {
        ++n;
    }
    return n;
}
static unsigned *siri_release_pending(struct dsicarplay_provider *d, unsigned client) {
    if (!client) {
        return &d->host_siri_release;
    }
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
        if (d->clients[i].id == client) {
            return &d->clients[i].siri_release;
        }
    }
    return NULL;
}
static unsigned input_reserved_slots(const struct dsicarplay_provider *d) {
    unsigned slots = bits(d->host_button_releases) + !!d->host_siri_release;
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; ++i) {
        if (d->clients[i].id) {
            slots += bits(d->clients[i].button_releases) + !!d->clients[i].siri_release;
        }
    }
    return slots;
}
static int merge_rotary(struct dm_request *target, const struct dm_request *next) {
    if (target->kind != DM_COMMAND_ROTARY || next->kind != DM_COMMAND_ROTARY ||
        target->client != next->client || target->generation != next->generation ||
        target->input_focus_generation != next->input_focus_generation || !target->argument ||
        !next->argument || (target->argument > 0) != (next->argument > 0)) {
        return 0;
    }
    int sum = target->argument + next->argument;
    if (sum < CK_AXIS_MIN || sum > CK_AXIS_MAX) {
        return 0;
    }
    target->argument = sum;
    target->input_events += next->input_events;
    return 1;
}
enum wd_error dsicarplay_admit(struct dsicarplay_provider *d, const struct dm_request *q) {
    enum wd_error error = WD_OK;
    struct timespec received;
    uint64_t received_ns = 0;
    unsigned skip = 0;
    if (q && (q->kind == DM_COMMAND_BUTTON || q->kind == DM_COMMAND_ROTARY) &&
        !clock_gettime(CLOCK_MONOTONIC, &received)) {
        received_ns =
            (uint64_t)received.tv_sec * AP_TIME_NS_PER_SECOND + (unsigned)received.tv_nsec;
    }
    if (!d) {
        return WD_ERR_PROVIDER_UNAVAILABLE;
    }
    if (!q || !dm_validate(q)) {
        return WD_ERR_INVALID_ARGUMENTS;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->stopping) {
        error = WD_ERR_STOPPING;
    } else if (d->native_failed) {
        error = WD_ERR_NATIVE_FAILED;
    } else if (!d->active) {
        error = WD_ERR_OBSERVE;
    } else if (!d->ready) {
        error = WD_ERR_SESSION_NOT_READY;
    } else if ((q->kind == DM_COMMAND_ROTARY ||
                (q->kind == DM_COMMAND_BUTTON && q->button_state == DM_BUTTON_PRESSED)) &&
               !input_focus(d, q)) {
        error = WD_ERR_INPUT_FOCUS;
    }
    if (error == WD_OK && q->kind == DM_COMMAND_ROTARY && d->count) {
        struct dm_request next = *q;
        next.generation = d->generation;
        next.input_focus_generation = d->input_focus_generation;
        next.input_events = 1;
        struct dm_request *tail = &d->queue[(d->head + d->count - 1u) % DM_QUEUE_CAPACITY];
        if (merge_rotary(tail, &next)) {
            /* Merge before the capacity check: a queued burst need not consume
             * eight slots while the previous event is still being written. */
            dsicarplay_signal(d);
            pthread_mutex_unlock(&d->mutex);
            return WD_OK;
        }
    }
    if (error == WD_OK) {
        unsigned reserved = input_reserved_slots(d);
        /* Every press reserves its release (2026-11-10, formerly media keys
         * only): a burst drops whole presses, never an undeliverable release. */
        if (q->kind == DM_COMMAND_BUTTON) {
            unsigned *mask = button_release_mask(d, q->client), bit = button_release_bit(q);
            if (!mask) {
                error = WD_ERR_CLIENT_UNKNOWN;
            } else if (q->button_state == DM_BUTTON_PRESSED) {
                if (*mask & bit) {
                    skip = 1; /* Duplicate press has no second HID edge. */
                } else if (d->count + reserved + WD_BUTTON_PAIR_EVENTS > DM_QUEUE_CAPACITY) {
                    error = WD_ERR_QUEUE_FULL;
                    cp_log_printf("dsicarplay=input_dropped client=%u button=%d reason=queue_full "
                                  "queued=%u reserved=%u\n",
                                  q->client, q->argument, d->count, reserved);
                } else {
                    *mask |= bit;
                }
            } else if (!(*mask & bit)) {
                skip = 1; /* Includes releases of rejected burst presses. */
            } else {
                *mask &= ~bit; /* Consume the reserved slot. */
            }
        } else if (q->kind == DM_COMMAND_SIRI && q->argument != DM_SIRI_PREWARM) {
            unsigned *pending = siri_release_pending(d, q->client);
            if (!pending) {
                error = WD_ERR_CLIENT_UNKNOWN;
            } else if (q->argument == DM_SIRI_START) {
                if (*pending) {
                    skip = 1;
                } else if (d->count + reserved + WD_SIRI_PAIR_EVENTS > DM_QUEUE_CAPACITY) {
                    error = WD_ERR_QUEUE_FULL;
                } else {
                    *pending = 1;
                }
            } else if (*pending) {
                *pending = 0; /* STOP consumes the slot reserved with START. */
            } else if (d->count + reserved >= DM_QUEUE_CAPACITY) {
                error = WD_ERR_QUEUE_FULL; /* Unpaired STOP is also a valid Siri cancel. */
            }
        } else if (d->count + reserved >= DM_QUEUE_CAPACITY) {
            error = WD_ERR_QUEUE_FULL;
        }
    }
    if (error == WD_ERR_QUEUE_FULL &&
        ((q->kind == DM_COMMAND_BUTTON && q->button_state == DM_BUTTON_RELEASED) ||
         (q->kind == DM_COMMAND_SIRI && q->argument == DM_SIRI_STOP))) {
        d->input_failed = 1;
        dsicarplay_signal(d);
    }
    if (error == WD_OK && !skip) {
        struct dm_request *copy = &d->queue[(d->head + d->count++) % DM_QUEUE_CAPACITY];
        *copy = *q;
        copy->generation = d->generation;
        copy->input_focus_generation = d->input_focus_generation;
        copy->input_events = 1;
        copy->input_received_ns = received_ns;
        copy->input_wake_ns = 0;
        copy->input_queue_depth = received_ns ? d->count : 0;
        copy->input_wait_reasons = copy->input_wait_samples = 0;
        copy->input_wait_mode_cseq = copy->input_wait_iap_cseq = copy->input_wait_video_cseq = 0;
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
    return error;
}
void dsicarplay_note_input_wait(struct dsicarplay_provider *d, unsigned reasons, unsigned mode_cseq,
                                unsigned iap_cseq, unsigned video_cseq) {
    if (!d || !reasons) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->count) {
        struct dm_request *q = &d->queue[d->head];
        if (q->input_received_ns) {
            q->input_wait_reasons |= reasons;
            ++q->input_wait_samples;
            if (mode_cseq) {
                q->input_wait_mode_cseq = mode_cseq;
            }
            if (iap_cseq) {
                q->input_wait_iap_cseq = iap_cseq;
            }
            if (video_cseq) {
                q->input_wait_video_cseq = video_cseq;
            }
        }
    }
    pthread_mutex_unlock(&d->mutex);
}
int dsicarplay_take(struct dsicarplay_provider *d, struct dm_request *q) {
    int ok = 0;
    unsigned i;
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    while (d->count && !ok) {
        *q = d->queue[d->head];
        d->head = (d->head + 1u) % DM_QUEUE_CAPACITY;
        --d->count;
        if (!d->ready || q->generation != d->generation) {
            request_failure_locked(d, q, WD_ERR_STALE_GENERATION);
            continue;
        }
        if (q->kind == DM_COMMAND_ROTARY &&
            q->input_focus_generation != d->input_focus_generation) {
            request_failure_locked(d, q, WD_ERR_INPUT_FOCUS);
            continue;
        }
        if ((q->kind == DM_COMMAND_ROTARY ||
             (q->kind == DM_COMMAND_BUTTON && q->button_state == DM_BUTTON_PRESSED)) &&
            !input_focus(d, q)) {
            if (q->kind == DM_COMMAND_BUTTON) {
                unsigned *mask = button_release_mask(d, q->client);
                if (mask) {
                    *mask &= ~button_release_bit(q);
                }
            }
            request_failure_locked(d, q, WD_ERR_INPUT_FOCUS);
            continue;
        }
        /* Host queue tests use client zero; native requests require a live client. */
        if (!q->client) {
            ok = 1;
        }
        for (i = 0; i < WD_CLIENT_LIMIT; i++) {
            if (q->client && d->clients[i].id == q->client) {
                ok = 1;
            }
        }
        if (!ok) {
            cp_log_printf("dsicarplay=request_discarded client=%u reason=client_disconnected\n",
                          q->client);
            if (q->kind == DM_COMMAND_SIRI && q->argument == DM_SIRI_STOP) {
                d->input_failed = 1;
                dsicarplay_signal(d);
            }
        }
    }
    /* Only merge requests still waiting under this mutex. The dequeued report
     * becomes immutable to producers, including during a partial socket write.
     * Leave an entire request queued when it would exceed the HID range. */
    if (ok && q->kind == DM_COMMAND_ROTARY && q->argument) {
        while (d->count) {
            const struct dm_request *next = &d->queue[d->head];
            if (!merge_rotary(q, next)) {
                break;
            }
            d->head = (d->head + 1u) % DM_QUEUE_CAPACITY;
            --d->count;
        }
        if (q->input_events > 1) {
            cp_log_printf("dsicarplay=rotary_batch client=%u events=%u steps=%d remaining=%u\n",
                          q->client, q->input_events, q->argument, d->count);
        }
    }
    pthread_mutex_unlock(&d->mutex);
    return ok;
}
void dsicarplay_complete_request(struct dsicarplay_provider *d, unsigned client, unsigned kind,
                                 enum wd_error error, unsigned cseq, int detail) {
    if ((unsigned)error >= WD_ERROR_COUNT) {
        cp_log_printf("dsicarplay=invalid_local_error value=%d client=%u cseq=%u\n", error, client,
                      cseq);
        return;
    }
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (error == WD_OK) {
        cp_log_printf("dsicarplay=mode_completion client=%u cseq=%u reason=ok detail=%d rpc=%s\n",
                      client, cseq, detail, dm_command_name(kind));
    } else {
        failure_locked(d, client, error, cseq, detail, kind);
    }
    pthread_mutex_unlock(&d->mutex);
}

int dsicarplay_failed(struct dsicarplay_provider *d) {
    int failed;
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    failed = d->native_failed;
    pthread_mutex_unlock(&d->mutex);
    return failed;
}

void dsicarplay_complete(struct dsicarplay_provider *d, unsigned client, enum wd_error error,
                         unsigned cseq, int detail) {
    dsicarplay_complete_request(d, client, DM_COMMAND_MODES, error, cseq, detail);
}
void dsicarplay_attempt_begin(struct dsicarplay_provider *d, uint64_t generation) {
    if (!d || !generation) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    d->attempt_bound = d->attempt_open = 1;
    d->attempt_generation = generation;
    d->configuration_attempt = 0;
    d->configuration_client = 0;
    d->startup_error = WD_OK;
    /* Pending unsent errors belong to the retired service. Stock replies carry
     * no attempt tag, so do not publish them after a new native BEGIN. */
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; i++) {
        memset(d->clients[i].error, 0, sizeof(d->clients[i].error));
        memset(d->clients[i].failures, 0, sizeof(d->clients[i].failures));
    }
    pthread_mutex_unlock(&d->mutex);
}
uint64_t dsicarplay_attempt_generation(struct dsicarplay_provider *d) {
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    uint64_t generation = d->attempt_generation;
    pthread_mutex_unlock(&d->mutex);
    return generation;
}
void dsicarplay_attempt_end(struct dsicarplay_provider *d) {
    if (!d) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    d->attempt_open = 0;
    d->configuration_attempt = 0;
    pthread_mutex_unlock(&d->mutex);
    dsicarplay_phone_end(d);
    dsicarplay_session(d, 0);
}
void dsicarplay_start_failed(struct dsicarplay_provider *d, unsigned client, uint64_t attempt,
                             enum wd_error error) {
    if (!d || error == WD_OK || (unsigned)error >= WD_ERROR_COUNT) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->attempt_bound && d->attempt_open && attempt == d->attempt_generation &&
        d->startup_error == WD_OK) {
        d->startup_error = error;
        d->configuration_client = client;
        dsicarplay_signal(d);
    }
    pthread_mutex_unlock(&d->mutex);
}
void dsicarplay_abort_start(struct dsicarplay_provider *d, uint64_t attempt, enum wd_error error) {
    unsigned client = 0, accepted = 0;
    if (!d || error == WD_OK || (unsigned)error >= WD_ERROR_COUNT) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    if (d->attempt_open && d->attempt_generation == attempt && d->startup_error == WD_OK) {
        d->startup_error = error;
        client = d->configuration_client;
        accepted = 1;
    }
    pthread_mutex_unlock(&d->mutex);
    if (accepted) {
        dsicarplay_complete_request(d, client, DM_COMMAND_COUNT, error, 0, 0);
    }
}
int dsicarplay_start_failure(struct dsicarplay_provider *d, uint64_t attempt,
                             enum wd_error *error) {
    if (!d || !error) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int failed = d->attempt_open && d->attempt_generation == attempt && d->startup_error != WD_OK;
    if (failed) {
        *error = d->startup_error;
    }
    pthread_mutex_unlock(&d->mutex);
    return failed;
}
enum wd_error dsicarplay_configuration_for(struct dsicarplay_provider *d, unsigned client,
                                           uint64_t attempt, const struct dm_configuration *c) {
    if (!d) {
        return WD_ERR_PROVIDER_UNAVAILABLE;
    }
    if (!dm_config_validate(c)) {
        return WD_ERR_CONFIGURATION;
    }
    pthread_mutex_lock(&d->mutex);
    enum wd_error error =
        d->stopping ? WD_ERR_STOPPING
        : d->attempt_bound && (!d->attempt_open || attempt != d->attempt_generation)
            ? WD_ERR_STALE_GENERATION
            : WD_OK;
    if (error == WD_OK) {
        d->configuration = *c;
        ++d->configuration_generation;
        d->configuration_attempt = attempt;
        d->configuration_client = client;
        dsicarplay_signal(d);
    }
    uint64_t generation = d->configuration_generation;
    pthread_mutex_unlock(&d->mutex);
    cp_log_printf("dsicarplay=configuration_copied generation=%llu reason=%s resolution=%d "
                  "width=%d height=%d offsets=%d,%d physical=%d,%d inputs=%d touch=%d,%d night=%d "
                  "rhd=%d bluetooth_count=%u resources=%u apps=%u name=%s\n",
                  (unsigned long long)generation, dsicarplay_error_name(error), c->resolution,
                  c->width, c->height, c->x_offset, c->y_offset, c->physical_width,
                  c->physical_height, c->input_features, c->touch_width, c->touch_height, c->night,
                  c->right_hand_drive, c->bluetooth_count, c->initial.resources, c->initial.apps,
                  c->name);
    cp_log_printf("dsicarplay=configuration_input generation=%llu knob=%u low_touch=%u "
                  "high_touch=%u touchpad=%u\n",
                  (unsigned long long)generation, !!(c->input_features & DM_INPUT_KNOB),
                  !!(c->input_features & DM_INPUT_LOW_TOUCH),
                  !!(c->input_features & DM_INPUT_HIGH_TOUCH),
                  !!(c->input_features & DM_INPUT_TOUCHPAD));
    for (unsigned i = 0; i < c->bluetooth_count; i++) {
        cp_log_printf("dsicarplay=configuration_bluetooth generation=%llu index=%u address=%s\n",
                      (unsigned long long)generation, i, c->bluetooth[i]);
    }
    for (unsigned i = 0; i < c->initial.resources; i++) {
        const struct dm_resource_request *q = &c->initial.resource[i];
        cp_log_printf("dsicarplay=initial_resource generation=%llu index=%u id=%d transfer=%d "
                      "priority=%d take=%d borrow=%d unborrow=%d\n",
                      (unsigned long long)generation, i, q->id, q->transfer, q->priority, q->take,
                      q->borrow, q->unborrow);
    }
    for (unsigned i = 0; i < c->initial.apps; i++) {
        const struct dm_app_request *q = &c->initial.app[i];
        cp_log_printf("dsicarplay=initial_app generation=%llu index=%u id=%d state=%u speech=%d\n",
                      (unsigned long long)generation, i, q->id, q->state, q->speech);
    }
    return error;
}
int dsicarplay_configuration_get(struct dsicarplay_provider *d, struct dm_configuration *c,
                                 uint64_t *generation) {
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int present = d->configuration_generation != 0 &&
                  (!d->attempt_bound ||
                   (d->attempt_open && d->configuration_attempt == d->attempt_generation &&
                    d->startup_error == WD_OK));
    if (present) {
        *c = d->configuration;
        *generation = d->configuration_generation;
    }
    pthread_mutex_unlock(&d->mutex);
    return present;
}

int dsicarplay_active(const struct dsicarplay_provider *d) {
    return d && d->active;
}

static int input_owner(struct dsicarplay_provider *d, unsigned client, int media) {
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int alive = !client;
    for (unsigned i = 0; i < WD_CLIENT_LIMIT; i++) {
        if (client && d->clients[i].id == client) {
            alive = 1;
        }
    }
    int owned = d->ready && d->valid &&
                (media ? d->state.audio : d->state.screen) == AM_CONTROLLER && alive;
    pthread_mutex_unlock(&d->mutex);
    return owned;
}
int dsicarplay_input_owner(struct dsicarplay_provider *d, unsigned client) {
    return input_owner(d, client, 0);
}
int dsicarplay_media_input_owner(struct dsicarplay_provider *d, unsigned client) {
    return input_owner(d, client, 1);
}

int dsicarplay_input_failed(struct dsicarplay_provider *d) {
    if (!d) {
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int failed = d->input_failed;
    pthread_mutex_unlock(&d->mutex);
    return failed;
}
