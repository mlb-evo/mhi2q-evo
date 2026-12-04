#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/carplay_manager/airplay/clock.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
struct wd_native {
    void (*proxy_copy)(void *, const void *);
    void (*proxy_destroy)(void *);
};
#include "../src/carplay_manager/dsicarplay/dsicarplay_text_input_native.h"
static struct dsicarplay_provider *model;
static unsigned copies, calls, action;
static int failure, last_state, last_validity;
static void copy_proxy(void *to, const void *from) {
    memcpy(to, from, sizeof(struct wd_proxy));
    ++copies;
}
static void destroy_proxy(void *proxy) {
    (void)proxy;
    assert(copies);
    --copies;
}
static int reply(void *self, int state, int validity) {
    (void)self;
    assert(!pthread_mutex_trylock(&model->mutex));
    pthread_mutex_unlock(&model->mutex);
    assert(copies == 1);
    ++calls;
    last_state = state;
    last_validity = validity;
    if (action == 1) {
        assert(dsicarplay_text_input(model, 0));
    }
    if (action == 2) {
        dsicarplay_session(model, 0);
        dsicarplay_session(model, 1);
    }
    if (action == 3) {
        pthread_mutex_lock(&model->mutex);
        ++model->clients[0].phone_subscription;
        model->clients[0].confirm |= 1u << 10;
        pthread_mutex_unlock(&model->mutex);
    }
    return failure;
}
static void publish(struct dsicarplay_provider *d) {
    void *vtable[11] = {0};
    vtable[10] = (void *)reply; /* Independent pinned P5092 reply slot. */
    void **iface = vtable;
    pthread_mutex_lock(&d->mutex);
    publish_text_input_locked(d, &d->clients[0], &iface);
    pthread_mutex_unlock(&d->mutex);
    assert(!copies);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    assert(!cp_log_start(STDOUT_FILENO, "text-input-test"));
    struct dsicarplay_provider *d = model = dsicarplay_start_extended(NULL, 1, NULL);
    assert(d && !dsicarplay_text_input(d, 1));
    struct wd_native native = {copy_proxy, destroy_proxy};
    d->native = &native;
    struct wd_client *c = &d->clients[0];
    c->id = 17;
    c->notifications = c->confirm = 1u << 10;
    publish(d);
    assert(calls == 1 && last_state == 0 && last_validity == 130);
    assert(!(c->confirm & (1u << 10)));
    dsicarplay_session(d, 1);
    publish(d);
    assert(last_validity == 2);
    assert(dsicarplay_text_input(d, 1));
    publish(d);
    assert(last_state == 1 && last_validity == 1);
    unsigned count = calls;
    assert(dsicarplay_text_input(d, 1));
    publish(d);
    assert(calls == count); /* Repeated identical updates are quiet. */
    assert(!dsicarplay_text_input(d, 2));
    assert(dsicarplay_text_input(d, 0));
    failure = 1;
    publish(d);
    assert(c->text_input_retry_after && c->text_input_revision != d->text_input.revision);
    count = calls;
    publish(d);
    assert(calls == count);
    failure = 0;
    c->text_input_retry_after = 0;
    publish(d);
    assert(c->text_input_revision == d->text_input.revision);
    assert(dsicarplay_text_input(d, 1));
    action = 1;
    publish(d);
    assert(c->text_input_revision != d->text_input.revision); /* Update during reply retained. */
    action = 0;
    publish(d);
    assert(last_state == 0 && last_validity == 1);
    c->confirm |= 1u << 10;
    action = 3;
    publish(d);
    assert(c->confirm & (1u << 10)); /* New subscription cannot lose confirmation. */
    action = 0;
    publish(d);
    assert(last_validity == 129);
    assert(dsicarplay_text_input(d, 1));
    action = 2;
    publish(d);
    assert(c->text_input_revision != d->text_input.revision && !d->text_input.valid);
    action = 0;
    publish(d);
    assert(last_state == 0 && last_validity == 2);
    c->notifications = 0;
    count = calls;
    assert(dsicarplay_text_input(d, 1));
    publish(d);
    assert(calls == count);
    dsicarplay_session(d, 0);
    assert(!dsicarplay_text_input(d, 0));
    struct bp_writer *w = calloc(1, sizeof(*w));
    assert(w);
    for (int night = 0; night <= 1; ++night) {
        char path[1024];
        struct dm_request q = {0}, got;
        size_t n;
        q.kind = DM_COMMAND_NIGHT;
        q.argument = night;
        assert(dsicarplay_admit(d, &q) != WD_OK);
        dsicarplay_session(d, 1);
        assert((dsicarplay_admit(d, &q) == WD_OK) && dsicarplay_take(d, &got));
        assert(got.kind == DM_COMMAND_NIGHT && got.argument == night);
        assert(dm_request_type(q.kind) == 1011);
        assert(dm_encode(w, &got, &n));
        assert(snprintf(path, sizeof(path), "%s/night%d", argv[1], night) < (int)sizeof(path));
        FILE *f = fopen(path, "wb");
        assert(f && fwrite(w->bytes, 1, n, f) == n && !fclose(f));
        q.argument = 2;
        assert(!dm_validate(&q) && !dm_encode(w, &q, &n));
        dsicarplay_session(d, 0);
    }
    for (unsigned i = 0; i < 12; ++i) {
        char path[1024];
        unsigned char bytes[4096];
        assert(snprintf(path, sizeof(path), "%s/input%u", argv[1], i) < (int)sizeof(path));
        FILE *f = fopen(path, "rb");
        assert(f);
        size_t n = fread(bytes, 1, sizeof(bytes), f);
        fclose(f);
        struct bp_view v;
        int state = -1;
        assert(bp_open(&v, bytes, n));
        int ok = dm_parse_text_input(&v, &state);
        if (i < 6) {
            assert(ok && state == (i == 0 || i == 5 ? 0 : 1));
        } else {
            assert(!ok && state == -1);
        }
    }
    free(w);
    d->native = NULL;
    dsicarplay_close(d);
    cp_log_stop();
    return 0;
}
