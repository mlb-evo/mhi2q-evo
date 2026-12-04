#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
struct wd_native {
    void (*shared_init)(void *, void *, void (*)(void *, void *), void *);
    void (*shared_destroy)(void *);
    void (*string_create)(void *, const char *, unsigned);
    void (*proxy_copy)(void *, const void *);
    void (*proxy_destroy)(void *);
};
struct ownership {
    unsigned refs;
    void (*release)(void *, void *);
    void *owner;
};
static unsigned objects, proxies, fail_strings;
static void shared_init(void *out, void *p, void (*release)(void *, void *), void *owner) {
    struct wd_shared *s = out;
    struct ownership *c = malloc(sizeof(*c));
    assert(c);
    c->refs = 1;
    c->release = release;
    c->owner = owner;
    s->control = c;
    s->pointer = p;
    s->owner = owner;
    ++objects;
}
static void shared_destroy(void *input) {
    struct wd_shared *s = input;
    struct ownership *c = s->control;
    if (c && !--c->refs) {
        c->release(s->pointer, c->owner);
        free(c);
        --objects;
    }
    memset(s, 0, sizeof(*s));
}
static void string_free(void *p, void *owner) {
    (void)owner;
    free(p);
}
static void string_create(void *out, const char *text, unsigned encoding) {
    assert(encoding == 3);
    if (fail_strings)
        return;
    char *copy = malloc(strlen(text) + 1);
    assert(copy);
    strcpy(copy, text);
    shared_init(out, copy, string_free, NULL);
}
static void proxy_copy(void *out, const void *in) {
    memcpy(out, in, sizeof(struct wd_proxy));
    ++proxies;
}
static void proxy_destroy(void *p) {
    (void)p;
    assert(proxies);
    --proxies;
}
static void release_array(void *p, void *owner) {
    struct wd_array *a = p;
    struct wd_native *n = owner;
    for (unsigned i = 0; i < a->count; ++i)
        n->shared_destroy(&a->items[i]);
    free(a->items);
    free(a);
}
#include "../src/carplay_manager/dsicarplay/dsicarplay_phone_native.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_now_playing_native.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_coverart_native.h"
static struct dsicarplay_provider *model;
static unsigned reply_count, last_count, last_validity, fail_dispatch, end_during_dispatch;
static unsigned last_status, last_direction;
static struct wd_shared retained_value;
static int calls_reply(void *self, const void *value, int validity) {
    (void)self;
    /* External calls must run without the model mutex. */
    assert(!pthread_mutex_trylock(&model->mutex));
    pthread_mutex_unlock(&model->mutex);
    const struct wd_shared *s = value;
    const struct wd_array *a = s->pointer;
    last_count = a->count;
    last_validity = (unsigned)validity;
    ++reply_count;
    if (a->count) {
        const struct wd_call_wire *c = a->items[0].pointer;
        assert(!strcmp(c->uuid.pointer, "a"));
        assert(!strcmp(c->remote.pointer, "1") && !strcmp(c->name.pointer, "A"));
        last_status = (unsigned)c->status;
        last_direction = (unsigned)c->direction;
    }
    shared_destroy(&retained_value);
    retained_value = *s;
    ++((struct ownership *)s->control)->refs; /* Mimic a retaining COMM proxy. */
    if (end_during_dispatch) {
        end_during_dispatch = 0;
        dsicarplay_phone_end(model);
    }
    return (int)fail_dispatch;
}
static int telephony_reply(void *self, const void *value, int validity) {
    (void)self;
    assert(!pthread_mutex_trylock(&model->mutex));
    pthread_mutex_unlock(&model->mutex);
    const struct wd_telephony_wire *w = ((const struct wd_shared *)value)->pointer;
    assert(w->signal == 0 && w->registration == 4 && w->airplane == 0 &&
           !strcmp(w->carrier.pointer, "C"));
    last_validity = (unsigned)validity;
    ++reply_count;
    return (int)fail_dispatch;
}
static void publish(struct wd_client *c, void *iface) {
    pthread_mutex_lock(&model->mutex);
    publish_phone_locked(model, c, iface);
    pthread_mutex_unlock(&model->mutex);
}
static void subscribe(struct wd_client *c, unsigned attr) {
    pthread_mutex_lock(&model->mutex);
    c->notifications |= 1u << attr;
    c->confirm |= 1u << attr;
    dsicarplay_phone_subscribe_locked(model, c, attr);
    pthread_mutex_unlock(&model->mutex);
}
static unsigned music_validity[3], music_count[3], metadata_during_playback;
static int music_order[16];
static unsigned music_order_count;
static int media_record(unsigned index, int validity) {
    assert(!pthread_mutex_trylock(&model->mutex));
    pthread_mutex_unlock(&model->mutex);
    music_validity[index] = (unsigned)validity;
    ++music_count[index];
    if (music_order_count < 16)
        music_order[music_order_count++] = (int)index;
    if (end_during_dispatch) {
        end_during_dispatch = 0;
        dsicarplay_phone_end(model);
    }
    return (int)fail_dispatch;
}
static int track_reply(void *iface, const void *value, int validity) {
    (void)iface;
    const struct wd_shared *s = value;
    const struct wd_track_wire *w = s->pointer;
    if ((validity & ~0x80) == 1) {
        assert(!strcmp(w->title.pointer, "T") && w->duration_ms == 180000);
        assert(!strcmp(w->artist.pointer, "A") && !strcmp(w->composer.pointer, "C"));
    }
    shared_destroy(&retained_value);
    retained_value = *s;
    ++((struct ownership *)s->control)->refs;
    return media_record(0, validity);
}
static int playback_reply(void *iface, const void *value, int validity) {
    (void)iface;
    const struct wd_playback_wire *w = ((const struct wd_shared *)value)->pointer;
    if ((validity & ~0x80) == 1)
        assert(w->status == 2 && w->shuffle == 2 && w->repeat == 1 && !strcmp(w->app.pointer, "P"));
    if (metadata_during_playback) {
        metadata_during_playback = 0;
        pthread_mutex_lock(&model->mutex);
        struct iap2_now_playing_state changed = model->now_playing;
        uint64_t epoch = model->phone_epoch;
        pthread_mutex_unlock(&model->mutex);
        strcpy(changed.track.album, "Late");
        changed.track.present |= 1u << 6;
        assert(dsicarplay_now_playing_update(model, epoch, &changed));
    }
    return media_record(1, validity);
}
static int position_reply(void *iface, int position, int validity) {
    (void)iface;
    if ((validity & ~0x80) == 1)
        assert(position == 12345);
    return media_record(2, validity);
}
static void publish_music(struct wd_client *client, void *iface) {
    pthread_mutex_lock(&model->mutex);
    publish_now_playing_locked(model, client, iface);
    pthread_mutex_unlock(&model->mutex);
}
static void music_test(struct wd_client *a, struct wd_client *b) {
    void *slots[9] = {0};
    slots[6] = track_reply;
    slots[7] = playback_reply;
    slots[8] = position_reply;
    struct {
        void **vtable;
    } iface = {slots};
    uint64_t epoch = dsicarplay_phone_begin(model);
    a->notifications = b->notifications = 0;
    a->call_count = b->call_count = 0;
    for (unsigned attribute = 3; attribute <= 5; ++attribute)
        subscribe(a, attribute);
    publish_music(a, &iface);
    for (unsigned i = 0; i < 3; ++i)
        assert(music_count[i] == 1 && music_validity[i] == 0x82);
    struct iap2_now_playing_state state = {0};
    state.track.present = (1u << 1) | (1u << 4) | (1u << 12) | (1u << 18);
    strcpy(state.track.title, "T");
    strcpy(state.track.artist, "A");
    strcpy(state.track.composer, "C");
    state.track.duration_ms = 180000;
    state.playback.present = (1u << 0) | (1u << 5) | (1u << 6) | (1u << 7);
    state.playback.status = 2;
    state.playback.shuffle = 2;
    state.playback.repeat = 1;
    strcpy(state.playback.app, "P");
    state.position.present = 1;
    state.position.elapsed_ms = 12345;
    assert(dsicarplay_now_playing_update(model, epoch, &state));
    music_order_count = 0;
    publish_music(a, &iface);
    assert(music_order_count == 3 && music_order[0] == 0 && music_order[1] == 1 &&
           music_order[2] == 2);
    for (unsigned i = 0; i < 3; ++i)
        assert(music_validity[i] == 1);
    for (unsigned attribute = 3; attribute <= 5; ++attribute)
        subscribe(b, attribute);
    fail_dispatch = 1;
    publish_music(b, &iface);
    assert(b->confirm & (1u << 3));
    unsigned count = music_count[0];
    publish_music(b, &iface);
    assert(music_count[0] == count);
    fail_dispatch = 0;
    b->now_playing_retry_after = 0;
    fail_strings = 1;
    publish_music(b, &iface);
    assert(music_count[0] == count && (b->confirm & (1u << 3)));
    fail_strings = 0;
    b->now_playing_retry_after = 0;
    publish_music(b, &iface);
    for (unsigned i = 0; i < 3; ++i)
        assert(music_validity[i] == 0x81);
    /* A metadata update also dirties elapsed, to restore the Java reset. */
    strcpy(state.track.album, "Album");
    state.track.present |= 1u << 6;
    assert(dsicarplay_now_playing_update(model, epoch, &state));
    uint64_t position_revision = a->now_playing_revision[2];
    publish_music(a, &iface);
    assert(a->now_playing_revision[2] > position_revision);
    subscribe(a, 4);
    metadata_during_playback = 1;
    unsigned before_position = music_count[2];
    publish_music(a, &iface);
    assert(a->now_playing_revision[0] != model->now_playing.revisions[0] &&
           music_count[2] == before_position);
    publish_music(a, &iface);
    assert(a->now_playing_revision[0] == model->now_playing.revisions[0] &&
           music_count[2] > before_position);
    /* A late track-only re-subscription must also restore an already
     * subscribed elapsed value, even with no global revision change. */
    a->notifications &= ~(1u << 3);
    unsigned before_track = music_count[0];
    strcpy(state.track.album, "Hidden");
    assert(dsicarplay_now_playing_update(model, epoch, &state));
    publish_music(a, &iface);
    assert(music_count[0] == before_track);
    subscribe(a, 3);
    before_position = music_count[2];
    publish_music(a, &iface);
    assert(music_count[2] > before_position);
    subscribe(a, 3);
    end_during_dispatch = 1;
    publish_music(a, &iface);
    assert(!dsicarplay_now_playing_update(model, epoch, &state));
    publish_music(a, &iface);
    for (unsigned i = 0; i < 3; ++i)
        assert((music_validity[i] & ~0x80u) == 2);
    shared_destroy(&retained_value);
    a->notifications = b->notifications = 0;
}
static unsigned cover_replies, cover_validity;
static int cover_id;
static int cover_reply(void *self, const void *input, int validity) {
    (void)self;
    assert(!pthread_mutex_trylock(&model->mutex));
    pthread_mutex_unlock(&model->mutex);
    const struct wd_shared *s = input;
    ++cover_replies;
    cover_validity = (unsigned)validity;
    shared_destroy(&retained_value);
    if ((validity & ~0x80) == 1) {
        const struct wd_coverart_wire *w = s->pointer;
        assert(w && !strcmp(w->url.pointer, "/var/app/icab/tmp/37/coverart.png"));
        cover_id = w->id;
        retained_value = *s;
        ++((struct ownership *)s->control)->refs;
    } else
        assert(!s->pointer); /* Stock optional ResourceLocator null withdrawal. */
    if (end_during_dispatch) {
        end_during_dispatch = 0;
        dsicarplay_phone_end(model);
    }
    return (int)fail_dispatch;
}
static void publish_cover(struct wd_client *c, void *iface) {
    pthread_mutex_lock(&model->mutex);
    publish_coverart_locked(model, c, iface);
    pthread_mutex_unlock(&model->mutex);
}
static void coverart_test(struct wd_client *a, struct wd_client *b) {
    const char *path = "/var/app/icab/tmp/37/coverart.png";
    void *slots[10] = {0};
    slots[9] = cover_reply;
    struct {
        void **vtable;
    } iface = {slots};
    uint64_t epoch = dsicarplay_phone_begin(model);
    a->notifications = b->notifications = 0;
    subscribe(a, 6);
    publish_cover(a, &iface);
    assert(cover_replies == 1 && cover_validity == 0x82);
    assert(!dsicarplay_coverart_update(model, epoch - 1, path, 0));
    assert(!dsicarplay_coverart_update(model, epoch, "", 0));
    assert(dsicarplay_coverart_update(model, epoch, path, 0));
    uint64_t revision = model->coverart.revision;
    assert(dsicarplay_coverart_update(model, epoch, path, 0));
    assert(model->coverart.revision == revision); /* Duplicate within one session. */
    publish_cover(a, &iface);
    assert(cover_replies == 2 && cover_validity == 1 && cover_id == 0);
    assert(dsicarplay_coverart_update(model, epoch, path, UINT32_MAX));
    publish_cover(a, &iface);
    assert(cover_replies == 3 && cover_id == -1); /* signed ResourceLocator preserves CRC bits */
    subscribe(b, 6);
    fail_dispatch = 1;
    publish_cover(b, &iface);
    assert(cover_validity == 0x81 && b->confirm & (1u << 6));
    unsigned count = cover_replies;
    publish_cover(b, &iface);
    assert(cover_replies == count); /* bounded retry */
    fail_dispatch = 0;
    b->coverart_retry_after = 0;
    fail_strings = 1;
    publish_cover(b, &iface);
    assert(cover_replies == count);
    fail_strings = 0;
    b->coverart_retry_after = 0;
    publish_cover(b, &iface);
    assert(cover_replies == count + 1 && !(b->confirm & (1u << 6)));
    subscribe(a, 6);
    end_during_dispatch = 1;
    publish_cover(a, &iface);
    assert(a->coverart_revision != model->coverart.revision && a->confirm & (1u << 6));
    assert(!dsicarplay_coverart_update(model, epoch, path, 123));
    publish_cover(a, &iface);
    assert(cover_validity == 0x82 && !retained_value.pointer);
    epoch = dsicarplay_phone_begin(model);
    assert(dsicarplay_coverart_update(model, epoch, path, UINT32_MAX));
    publish_cover(a, &iface);
    assert(cover_id == -1 && cover_validity == 1);
    assert(dsicarplay_coverart_update(model, epoch, NULL, 0));
    publish_cover(a, &iface);
    assert(cover_validity == 2 && !model->coverart.valid && !retained_value.pointer);
    uint64_t cleared_revision = model->coverart.revision;
    assert(dsicarplay_coverart_update(model, epoch, NULL, 0));
    assert(model->coverart.revision == cleared_revision);
    a->notifications = 0;
    count = cover_replies;
    publish_cover(a, &iface);
    assert(cover_replies == count);
    shared_destroy(&retained_value);
    assert(!objects && !proxies);
}
int main(void) {
    struct wd_native n = {shared_init, shared_destroy, string_create, proxy_copy, proxy_destroy};
    model = dsicarplay_start_extended(NULL, 1, NULL);
    assert(model);
    model->native = &n;
    void *vtable[16] = {0};
    vtable[4] = (void *)calls_reply;
    vtable[5] = (void *)telephony_reply;
    void **iface = vtable;
    struct wd_client *a = &model->clients[0], *b = &model->clients[1];
    a->id = 1;
    b->id = 2;
    uint64_t epoch = dsicarplay_phone_begin(model);
    subscribe(a, 8);
    publish(a, &iface);
    assert(last_count == 0 && last_validity == 0x82 && !a->call_count);
    struct iap2_phone_state state = {0};
    state.calls.valid = 1;
    assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    publish(a, &iface);
    assert(last_count == 0 && last_validity == 1);
    state.calls.count = 1;
    strcpy(state.calls.items[0].remote, "1");
    strcpy(state.calls.items[0].name, "A");
    strcpy(state.calls.items[0].uuid, "a");
    state.calls.items[0].status = 2;
    state.calls.items[0].direction = 1;
    assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    state.calls.items[0].status = 4;
    assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    assert(a->call_count == 2);
    subscribe(a, 8);
    assert(a->call_count == 2); /* Re-subscription retains ringing then active. */
    publish(a, &iface);
    assert(last_status == 3 && last_direction == 0 && a->call_count == 1);
    unsigned before = reply_count;
    fail_dispatch = 1;
    publish(a, &iface);
    assert(last_status == 1 && a->call_count == 1);
    before = reply_count;
    publish(a, &iface);
    assert(reply_count == before);
    a->phone_retry_after = 0;
    fail_dispatch = 0;
    fail_strings = 1;
    before = reply_count;
    publish(a, &iface);
    assert(reply_count == before && a->call_count == 1);
    fail_strings = 0;
    a->phone_retry_after = 0;
    publish(a, &iface);
    assert(a->call_count == 0);
    subscribe(b, 8);
    publish(b, &iface);
    assert(last_validity == 0x81 && last_status == 1);
    /* Independent per-client dirty/confirmation state. */
    assert(!(a->confirm & (1u << 8)) && !(b->confirm & (1u << 8)));
    subscribe(a, 8);
    fail_dispatch = 1;
    publish(a, &iface);
    assert(a->confirm & (1u << 8));
    fail_dispatch = 0;
    a->phone_retry_after = 0;
    publish(a, &iface);
    assert(last_validity == 0x81 && !a->call_count);
    end_during_dispatch = 1;
    subscribe(a, 8);
    publish(a, &iface);
    assert(a->call_count ==
           1); /* End enqueued an invalid withdrawal; stale success cannot pop it. */
    assert(!dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    publish(a, &iface);
    assert((last_validity & ~0x80u) == 2 && last_count == 0);
    /* Native values retained beyond the callback remain owned. */
    shared_destroy(&retained_value);
    assert(!objects && !proxies);
    epoch = dsicarplay_phone_begin(model);
    a->notifications = b->notifications = 0;
    a->call_count = b->call_count = 0;
    state.communications.present = 0x37;
    state.communications.signal = 0;
    state.communications.registration = 4;
    strcpy(state.communications.carrier, "C");
    assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_COMMUNICATIONS));
    subscribe(a, 7);
    publish(a, &iface);
    assert(last_validity == 0x81);
    fail_dispatch = 1;
    state.communications.airplane = 0;
    assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_COMMUNICATIONS));
    uint64_t previous = a->phone_revision;
    publish(a, &iface);
    assert(a->phone_revision == previous);
    fail_dispatch = 0;
    a->phone_retry_after = 0;
    publish(a, &iface);
    assert(last_validity == 1 && a->phone_revision > previous);
    /* Unsubscribed clients get no queued transitions. A late subscriber gets cache. */
    a->notifications = b->notifications = 0;
    a->call_count = b->call_count = 0;
    assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    assert(!a->call_count && !b->call_count);
    subscribe(a, 8);
    publish(a, &iface);
    assert(last_validity == 0x81 && last_count == 1);
    /* Overflow never silently coalesces a significant call transition. */
    for (unsigned i = 0; i < 16; ++i) {
        state.calls.items[0].status = i % 2 ? 4 : 5;
        assert(dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    }
    state.calls.items[0].status = 2;
    assert(!dsicarplay_phone_update(model, epoch, &state, IAP2_PHONE_CALLS));
    shared_destroy(&retained_value);
    music_test(a, b);
    coverart_test(a, b);
    model->native = NULL;
    dsicarplay_close(model);
    assert(!objects && !proxies);
    return 0;
}
