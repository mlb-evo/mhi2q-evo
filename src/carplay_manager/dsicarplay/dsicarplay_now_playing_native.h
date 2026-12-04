/* P5092 private typed publication, also compiled by mock-COMM tests. */
#ifndef DSICARPLAY_NOW_PLAYING_NATIVE_H
#define DSICARPLAY_NOW_PLAYING_NATIVE_H
struct wd_track_wire {
    struct wd_shared title;
    int duration_ms;
    struct wd_shared album, artist, genre, composer;
};
struct wd_playback_wire {
    int status, shuffle, repeat;
    struct wd_shared app;
};
#ifdef __QNXNTO__
typedef char wd_track_layout[(sizeof(struct wd_track_wire) == 0x40 &&
                              offsetof(struct wd_track_wire, duration_ms) == 0xc &&
                              offsetof(struct wd_track_wire, composer) == 0x34)
                                 ? 1
                                 : -1];
typedef char wd_playback_layout[(sizeof(struct wd_playback_wire) == 0x18 &&
                                 offsetof(struct wd_playback_wire, app) == 0xc)
                                    ? 1
                                    : -1];
#endif
static void release_track(void *pointer, void *owner) {
    struct wd_native *n = owner;
    struct wd_track_wire *w = pointer;
    n->shared_destroy(&w->title);
    n->shared_destroy(&w->album);
    n->shared_destroy(&w->artist);
    n->shared_destroy(&w->genre);
    n->shared_destroy(&w->composer);
    free(w);
}
static void release_playback(void *pointer, void *owner) {
    struct wd_native *n = owner;
    struct wd_playback_wire *w = pointer;
    n->shared_destroy(&w->app);
    free(w);
}
static int track_create(struct wd_native *n, struct wd_shared *out,
                        const struct iap2_np_track *in) {
    struct wd_track_wire *w = calloc(1, sizeof(*w));
    if (!w)
        return 0;
    w->duration_ms = (int)in->duration_ms;
    struct wd_shared *strings[] = {&w->title, &w->album, &w->artist, &w->genre, &w->composer};
    const char *texts[] = {in->title, in->album, in->artist, in->genre, in->composer};
    for (unsigned i = 0; i < sizeof(strings) / sizeof(strings[0]); ++i) {
        n->string_create(strings[i], texts[i], WD_SHARED_TEXT_ENCODING);
        if (!strings[i]->pointer) {
            release_track(w, n);
            return 0;
        }
    }
    n->shared_init(out, w, release_track, n);
    return 1;
}
static int playback_create(struct wd_native *n, struct wd_shared *out,
                           const struct iap2_np_playback *in) {
    struct wd_playback_wire *w = calloc(1, sizeof(*w));
    if (!w)
        return 0;
    /* iAP2 and P5092 DSI status/shuffle/repeat values match independently
     * verified spec enums and the saved Java constants/COMM serializer. */
    w->status = (int)in->status;
    w->shuffle = (int)in->shuffle;
    w->repeat = (int)in->repeat;
    n->string_create(&w->app, in->app, WD_SHARED_TEXT_ENCODING);
    if (!w->app.pointer) {
        release_playback(w, n);
        return 0;
    }
    n->shared_init(out, w, release_playback, n);
    return 1;
}
static void publish_now_playing_locked(struct dsicarplay_provider *d, struct wd_client *c,
                                       void *iface) {
    struct wd_native *n = d->native;
    if (airplay_clock_now_ms() < c->now_playing_retry_after)
        return;
    const unsigned slots[] = {WD_REPLY_TRACK_SLOT, WD_REPLY_PLAYBACK_SLOT, WD_REPLY_POSITION_SLOT};
    for (unsigned index = 0; index < IAP2_NP_ATTRIBUTE_COUNT; ++index) {
        unsigned attribute = DM_ATTRIBUTE_TRACK + index, bit = 1u << attribute;
        /* A concurrent metadata update may arrive during an earlier external
         * dispatch. Publish its track before elapsed, since Java resets the
         * position on metadata delivery. */
        if (index == IAP2_NP_POSITION && (c->notifications & (1u << DM_ATTRIBUTE_TRACK)) &&
            c->now_playing_revision[IAP2_NP_TRACK] != d->now_playing.revisions[IAP2_NP_TRACK])
            return;
        uint64_t revision = d->now_playing.revisions[index];
        if (!(c->notifications & bit) ||
            (!(c->confirm & bit) && c->now_playing_revision[index] == revision &&
             !(index == IAP2_NP_POSITION && c->now_playing_position_changed)))
            continue;
        int valid = iap2_now_playing_valid(&d->now_playing, index);
        int validity = (valid ? DM_VALID : DM_INVALID) | ((c->confirm & bit) ? DM_CONFIRM : 0);
        struct wd_shared value = {0};
        int created = 1, position = (int)d->now_playing.position.elapsed_ms;
        if (index == IAP2_NP_TRACK)
            created = track_create(n, &value, &d->now_playing.track);
        else if (index == IAP2_NP_PLAYBACK)
            created = playback_create(n, &value, &d->now_playing.playback);
        if (!created) {
            cp_log_printf("dsicarplay=now_playing_reply_failed attribute=%u reason=allocation\n",
                          attribute);
            c->now_playing_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
            return;
        }
        struct wd_proxy retained;
        unsigned client = c->id, subscription = c->phone_subscription;
        uint64_t epoch = d->phone_epoch;
        void *method = (*(void ***)iface)[slots[index]];
        n->proxy_copy(&retained, &c->proxy);
        pthread_mutex_unlock(&d->mutex);
        int result;
        if (index == IAP2_NP_POSITION)
            result = ((int (*)(void *, int, int))method)(iface, position, validity);
        else
            result = ((int (*)(void *, const void *, int))method)(iface, &value, validity);
        n->shared_destroy(&value);
        pthread_mutex_lock(&d->mutex);
        n->proxy_destroy(&retained);
        if (result) {
            /* Accepted replies are routine (one per metadata change). */
            cp_log_printf("dsicarplay=now_playing_reply client=%u attribute=%u epoch=%llu "
                          "revision=%llu validity=%d result=%d hmi_acceptance=unconfirmed\n",
                          client, attribute, (unsigned long long)epoch,
                          (unsigned long long)revision, validity, result);
        }
        if (c->id != client || d->stopping)
            return;
        if (epoch != d->phone_epoch || subscription != c->phone_subscription ||
            !(c->notifications & bit))
            continue;
        if (result) {
            c->now_playing_retry_after = airplay_clock_now_ms() + WD_DSI_RETRY_MS;
            return;
        }
        c->confirm &= ~bit;
        c->now_playing_revision[index] = revision;
        if (index == IAP2_NP_TRACK)
            c->now_playing_position_changed = 1;
        else if (index == IAP2_NP_POSITION)
            c->now_playing_position_changed = 0;
        c->now_playing_retry_after = 0;
        pthread_cond_broadcast(&d->condition);
    }
}
#endif
