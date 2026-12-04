#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include <assert.h>
#include <string.h>

int main(void) {
    /* Literal P5092 element layout: int32 id/owner, then int32 speechMode.
     * Owner 0x102 catches accidental decoding through AppStateRequest's byte. */
    const unsigned char resource_bytes[] = {1, 0, 0, 0, 2, 0, 0, 0};
    const unsigned char app_bytes[] = {3, 0, 0, 0, 2, 1, 0, 0, 3, 0, 0, 0};
    struct wd_shared item = {0}, shared = {0};
    struct wd_array array = {1, &item};
    struct wd_mode_resource resource;
    struct wd_mode_app app;
    unsigned count;
    shared.pointer = &array;
    item.pointer = (void *)resource_bytes;
    assert(dsicarplay_copy_array(&shared, &resource, &count, DM_RESOURCE_COUNT, sizeof(resource)));
    assert(count == 1 && resource.id == 1 && resource.owner == 2);
    item.pointer = (void *)app_bytes;
    assert(dsicarplay_copy_array(&shared, &app, &count, DM_APP_COUNT, sizeof(app)));
    assert(count == 1 && app.id == 3 && app.owner == 0x102 && app.speech == 3);
    item.pointer = NULL;
    assert(!dsicarplay_copy_array(&shared, &app, &count, DM_APP_COUNT, sizeof(app)));
    assert(count == 0);
    array.count = DM_APP_COUNT + 1;
    assert(!dsicarplay_copy_array(&shared, &app, &count, DM_APP_COUNT, sizeof(app)));
    array.count = 1;
    array.items = NULL;
    assert(!dsicarplay_copy_array(&shared, &app, &count, DM_APP_COUNT, sizeof(app)));
    array.count = 0;
    assert(dsicarplay_copy_array(&shared, &app, &count, DM_APP_COUNT, sizeof(app)));
    assert(count == 0);
    assert(dsicarplay_copy_array(NULL, &app, &count, DM_APP_COUNT, sizeof(app)));

    struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, 1, NULL);
    assert(d);
    d->clients[0].id = 17;
    dsicarplay_session(d, 1);
    struct dm_state before = d->state;
    assert(!dsicarplay_audio_ack(d, 18, 2));
    assert(!d->clients[0].audio_ack_received);
    assert(dsicarplay_audio_ack(d, 17, 2));
    assert(d->clients[0].audio_ack_received && d->clients[0].audio_ack_type == 2);
    assert(!d->valid && !memcmp(&before, &d->state, sizeof(before)));
    assert(dsicarplay_audio_ack(d, 17, 0));
    assert(d->clients[0].audio_ack_type == DM_AUDIO_UNKNOWN);
    assert(dsicarplay_audio_ack(d, 17, -1));
    assert(d->clients[0].audio_ack_type == -1);
    dsicarplay_session(d, 0);
    assert(!d->clients[0].audio_ack_received);
    assert(d->clients[0].audio_ack_type == DM_AUDIO_UNKNOWN);
    assert(dsicarplay_audio_ack(d, 17, 2));
    dsicarplay_session(d, 1);
    assert(!d->clients[0].audio_ack_received);
    d->stopping = 1;
    assert(!dsicarplay_audio_ack(d, 17, 2));
    assert(!d->clients[0].audio_ack_received);
    dsicarplay_close(d);
    return 0;
}
