#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static void reset(struct dsicarplay_provider *d) {
    dsicarplay_session(d, 0);
    dsicarplay_session(d, 1);
    struct dm_state state = {0};
    state.screen = AM_CONTROLLER;
    dsicarplay_state(d, &state);
}
static enum wd_error push(struct dsicarplay_provider *d, unsigned client, int steps) {
    struct dm_request q = {0};
    q.kind = DM_COMMAND_ROTARY;
    q.argument = steps;
    q.client = client;
    q.input_events = ~0u; /* Caller cannot forge internal completion cardinality. */
    q.input_focus_generation = UINT64_MAX;
    return dsicarplay_admit(d, &q);
}
static struct dm_request take(struct dsicarplay_provider *d, int steps, unsigned events) {
    struct dm_request q;
    unsigned char report[4];
    assert(dsicarplay_take(d, &q));
    assert(q.kind == DM_COMMAND_ROTARY && q.argument == steps && q.input_events == events);
    assert(dm_input_report(&q, 0, 0, 0, report));
    assert(!report[0] && !report[1] && !report[2] && report[3] == (unsigned char)steps);
    return q;
}
int main(void) {
    FILE *log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "rotary-batch-test"));
    struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, 1, NULL);
    assert(d);
    d->clients[0].id = 17;
    d->clients[1].id = 18;
    reset(d);
    assert(push(d, 17, 1) == WD_OK);
    struct dm_request in_flight = take(d, 1, 1); /* No accumulation delay. */
    for (unsigned i = 0; i < 32; ++i) {
        assert(push(d, 17, 1) == WD_OK);
    }
    assert(d->count == 1 && in_flight.argument == 1 && in_flight.input_events == 1);
    struct dm_request burst = take(d, 32, 32);
    assert(burst.input_received_ns >= in_flight.input_received_ns);
    assert(!d->count);

    /* Direction changes and zero reports preserve their order. */
    const int directions[] = {1, 2, -1, -3, 0, 4};
    for (unsigned i = 0; i < sizeof(directions) / sizeof(directions[0]); ++i) {
        assert(push(d, 17, directions[i]) == WD_OK);
    }
    take(d, 3, 2);
    take(d, -4, 2);
    take(d, 0, 1);
    take(d, 4, 1);
    /* A button is a barrier even with matching rotary events on both sides. */
    assert(push(d, 17, 1) == WD_OK);
    struct dm_request button = {0}, got;
    button.kind = DM_COMMAND_BUTTON;
    button.argument = DM_BUTTON_SELECT;
    button.button_state = DM_BUTTON_PRESSED;
    button.client = 17;
    assert((dsicarplay_admit(d, &button) == WD_OK) && push(d, 17, 2) == WD_OK);
    take(d, 1, 1);
    assert(dsicarplay_take(d, &got) && got.kind == DM_COMMAND_BUTTON);
    take(d, 2, 1);
    /* The press holds a slot for its release until the release is queued. */
    button.button_state = DM_BUTTON_RELEASED;
    assert((dsicarplay_admit(d, &button) == WD_OK) && dsicarplay_take(d, &got) &&
           got.kind == DM_COMMAND_BUTTON && got.button_state == DM_BUTTON_RELEASED);

    /* Same delta, different native clients: never combine. */
    assert(push(d, 17, 1) == WD_OK && push(d, 18, 1) == WD_OK);
    assert(take(d, 1, 1).client == 17 && take(d, 1, 1).client == 18);
    for (int direction = -1; direction <= 1; direction += 2) {
        assert(push(d, 17, direction * 100) == WD_OK);
        assert(push(d, 17, direction * 27) == WD_OK);
        assert(push(d, 17, direction) == WD_OK);
        assert(push(d, 17, direction * 126) == WD_OK);
        take(d, direction * 127, 2);
        take(d, direction * 127, 2);
    }
    assert(push(d, 17, 128) == WD_ERR_INVALID_ARGUMENTS);
    assert(push(d, 17, -128) == WD_ERR_INVALID_ARGUMENTS);

    /* Tail merging works even at capacity, without consuming release space. */
    struct dm_request ui = {0};
    ui.kind = DM_COMMAND_UI;
    ui.argument = DM_UI_HOME;
    ui.client = 17;
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY - 1; ++i) {
        assert(dsicarplay_admit(d, &ui) == WD_OK);
    }
    assert(push(d, 17, 1) == WD_OK && push(d, 17, 2) == WD_OK);
    assert(d->count == DM_QUEUE_CAPACITY);
    assert(push(d, 17, 125) == WD_ERR_QUEUE_FULL);
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY - 1; ++i) {
        assert(dsicarplay_take(d, &got) && got.kind == DM_COMMAND_UI);
    }
    take(d, 3, 2);
    /* Exercise a wrapped queue tail. */
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY - 1; ++i) {
        assert(push(d, 17, 0) == WD_OK);
        take(d, 0, 1);
    }
    assert(push(d, 17, 1) == WD_OK && push(d, 17, 2) == WD_OK);
    assert(push(d, 18, 4) == WD_OK);
    take(d, 3, 2);
    take(d, 4, 1);

    /* A focus loss/regain invalidates old input, even without a consumer tick. */
    assert(push(d, 17, 1) == WD_OK && push(d, 17, 2) == WD_OK);
    struct dm_state state = {0};
    state.screen = AM_ACCESSORY;
    dsicarplay_state(d, &state);
    assert(push(d, 17, 3) == WD_ERR_INPUT_FOCUS);
    state.screen = AM_CONTROLLER;
    dsicarplay_state(d, &state);
    assert(push(d, 17, 4) == WD_OK && d->count == 2);
    take(d, 4, 1);
    assert(d->clients[0].error[DM_COMMAND_ROTARY] & (1u << WD_ERR_INPUT_FOCUS));
    assert(!dsicarplay_take(d, &got));
    assert(push(d, 17, 1) == WD_OK);
    reset(d);
    assert(!d->count && push(d, 17, 2) == WD_OK);
    assert(take(d, 2, 1).generation != in_flight.generation);

    /* HU burst (2026-11-10): ten RIGHT press/release pairs while nothing is
     * taken. Four pairs fit; later presses are dropped with their releases and
     * the session survives (no undeliverable release). */
    struct dm_request right = {0};
    right.kind = DM_COMMAND_BUTTON;
    right.argument = DM_BUTTON_RIGHT;
    right.client = 17;
    for (unsigned i = 0; i < 10; ++i) {
        right.button_state = DM_BUTTON_PRESSED;
        assert(dsicarplay_admit(d, &right) == (i < 4 ? WD_OK : WD_ERR_QUEUE_FULL));
        right.button_state = DM_BUTTON_RELEASED;
        assert(dsicarplay_admit(d, &right) == WD_OK);
    }
    assert(d->count == DM_QUEUE_CAPACITY && !dsicarplay_input_failed(d));
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY; ++i) {
        assert(dsicarplay_take(d, &got) && got.kind == DM_COMMAND_BUTTON &&
               got.argument == DM_BUTTON_RIGHT &&
               got.button_state == (i % 2 ? DM_BUTTON_RELEASED : DM_BUTTON_PRESSED));
    }
    /* A held press keeps a slot for its release: six other commands fill the
     * queue, the release still fits. */
    right.button_state = DM_BUTTON_PRESSED;
    assert(dsicarplay_admit(d, &right) == WD_OK);
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY - 2; ++i) {
        assert(dsicarplay_admit(d, &ui) == WD_OK);
    }
    assert(dsicarplay_admit(d, &ui) == WD_ERR_QUEUE_FULL);
    right.button_state = DM_BUTTON_RELEASED;
    assert(dsicarplay_admit(d, &right) == WD_OK && d->count == DM_QUEUE_CAPACITY &&
           !dsicarplay_input_failed(d));
    dsicarplay_close(d);
    cp_log_puts("Rotary queue: burst/range/barriers/clients/focus/wrap and immutable in-flight; "
                "button burst "
                "release reservation PASS");
    cp_log_stop();
    fclose(log);
    return 0;
}
