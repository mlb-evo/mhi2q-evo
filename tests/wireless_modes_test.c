#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv) {
    struct dm_request q = {0}, got;
    struct bp_writer *w = calloc(1, sizeof(*w));
    struct dm_state state;
    struct bp_view v;
    unsigned char input[4096];
    size_t n;
    unsigned params;
    FILE *f;
    assert(argc == 3 && w);
    assert(!cp_log_start(STDOUT_FILENO, "TEST"));
    q.resources = 2;
    q.apps = 3;
    q.resource[0] = (struct dm_resource_request){2, 1, 1, 2, 3, 0};
    q.resource[1] = (struct dm_resource_request){1, 3, 0, 0, 0, 2};
    q.app[0] = (struct dm_app_request){1, 0, 0};
    q.app[1] = (struct dm_app_request){2, 1, 0};
    q.app[2] = (struct dm_app_request){3, 0, 3};
    strcpy(q.reason, "test");
    assert(dm_encode(w, &q, &n));
    f = fopen(argv[1], "wb");
    assert(f);
    assert(fwrite(w->bytes, 1, n, f) == n);
    fclose(f);
    for (unsigned transfer = 1; transfer <= 4; transfer++) {
        struct dm_request variant = {0};
        char path[512];
        variant.resources = 1;
        variant.resource[0].id = 1;
        variant.resource[0].transfer = (int)transfer;
        variant.apps = 1;
        variant.app[0].id = 3;
        variant.app[0].speech = transfer == 1 ? 0 : 1;
        assert(dm_encode(w, &variant, &n));
        assert(snprintf(path, sizeof(path), "%s.%u", argv[1], transfer) < (int)sizeof(path));
        f = fopen(path, "wb");
        assert(f);
        assert(fwrite(w->bytes, 1, n, f) == n);
        fclose(f);
    }
    f = fopen(argv[2], "rb");
    assert(f);
    n = fread(input, 1, sizeof(input), f);
    fclose(f);
    assert(bp_open(&v, input, n) && bp_dict(&v, v.root, "params", &params));
    assert(dm_parse(&v, params, &state));
    assert(state.screen == 1 && state.audio == 2 && state.phone == 2 && state.navigation == 1 &&
           state.speech == 1 && state.speech_mode == 2);
    assert(dm_owner(state.screen) == 2 && dm_owner(state.audio) == 1 &&
           dm_speech(state.speech_mode) == 3);
    struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, 1, NULL);
    assert(d);
    assert(dsicarplay_admit(d, &q) != WD_OK);
    dsicarplay_session(d, 1);
    dsicarplay_state(d, &state);
    assert(d->valid && d->state.screen == 1);
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY; i++)
        assert(dsicarplay_admit(d, &q) == WD_OK);
    assert(dsicarplay_admit(d, &q) != WD_OK);
    q.resource[0].id = 1; /* Submission copies native arguments. */
    assert(dsicarplay_take(d, &got) && got.resource[0].id == 2);
    uint64_t generation = got.generation;
    dsicarplay_session(d, 0);
    assert(!d->valid && !d->count && !dsicarplay_take(d, &got));
    dsicarplay_session(d, 1);
    q.resource[0].id = 2;
    assert((dsicarplay_admit(d, &q) == WD_OK) && dsicarplay_take(d, &got) &&
           got.generation != generation);
    q.resource[1].id = 2;
    assert(!dm_validate(&q));
    q.resource[1].id = 1;
    q.resource[0].transfer = 5;
    assert(!dm_validate(&q));
    q.resource[0].transfer = 1;
    memset(q.reason, 'x', sizeof(q.reason));
    assert(!dm_validate(&q));
    dsicarplay_close(d);
    d = dsicarplay_start_extended(NULL, 0, NULL);
    assert(d);
    dsicarplay_session(d, 1);
    got.reason[0] = 0;
    assert(dsicarplay_admit(d, &got) != WD_OK);
    dsicarplay_close(d);
    free(w);
    cp_log_stop();
    return 0;
}
