#define _POSIX_C_SOURCE 200809L
#include "../src/hook_btstack/bt_phone_lifecycle.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

struct fixture {
    struct bt_phone_task *created[BT_PHONE_TASK_LIMIT];
    unsigned count, fail;
};
static int spawn(void *context, struct bt_phone_task *task) {
    struct fixture *fixture = context;
    if (fixture->fail) {
        return EAGAIN;
    }
    assert(fixture->count < BT_PHONE_TASK_LIMIT);
    fixture->created[fixture->count++] = task;
    return 0;
}
static void retry_test(void) {
    const unsigned char address[] = {1, 2, 3, 4, 5, 6};
    struct fixture fixture = {0};
    struct bt_phone_lifecycle state;
    assert(bt_phone_lifecycle_init(&state, spawn, &fixture));
    assert(bt_phone_connected(&state, address));
    for (unsigned i = 0; i < 3; ++i) {
        struct bt_phone_task *task = state.active;
        assert(task && fixture.count == i + 1);
        assert(bt_phone_connected(&state, address)); /* Duplicate does not reset budget. */
        assert(bt_phone_retry_open(&state, task) == (i < 2));
        assert(fixture.count == i + 1); /* Cleanup must finish before spawn. */
        bt_phone_finished(&state, task);
        assert(!bt_phone_current(task));
        assert(!bt_phone_retry_open(&state, task)); /* Stale worker cannot retry. */
    }
    assert(!state.active && fixture.count == 3);
    bt_phone_disconnected(&state, address);
    assert(bt_phone_connected(&state, address)); /* Real reconnect gets a fresh budget. */
    struct bt_phone_task *task = state.active;
    assert(task && fixture.count == 4);
    bt_phone_disconnected(&state, address);
    assert(!bt_phone_retry_open(&state, task));
    bt_phone_finished(&state, task);
    assert(!state.active);
    assert(bt_phone_connected(&state, address));
    task = state.active;
    assert(bt_phone_retry_open(&state, task));
    bt_phone_stopping(&state); /* Shutdown clears even an already queued retry. */
    assert(!bt_phone_retry_open(&state, task));
    bt_phone_finished(&state, task);
    assert(!state.active && fixture.count == 5);
    assert(bt_phone_lifecycle_dispose(&state));
}
int main(void) {
    int fd = open("/dev/null", O_WRONLY);
    assert(fd >= 0 && !cp_log_start(fd, "phone-lifecycle-test"));
    retry_test();
    const unsigned char a[] = {1, 2, 3, 4, 5, 6}, b[] = {6, 5, 4, 3, 2, 1};
    struct fixture fixture = {0};
    struct bt_phone_lifecycle state;
    assert(bt_phone_lifecycle_init(&state, spawn, &fixture));
    assert(!state.active && !fixture.count); /* No discovery thread at boot. */
    /* A connection is equally eligible at boot or hours later: no boot deadline. */
    assert(bt_phone_connected(&state, a) && fixture.count == 1);
    struct bt_phone_task *first = fixture.created[0];
    assert(bt_phone_current(first));
    assert(bt_phone_connected(&state, a) && fixture.count == 1);
    assert(bt_phone_connected(&state, b) && fixture.count == 1); /* Serialized core. */
    bt_phone_disconnected(&state, a);
    assert(!bt_phone_current(first));
    assert(bt_phone_connected(&state, a) && fixture.count == 1); /* Wait for old cleanup. */
    bt_phone_finished(&state, first);
    assert(fixture.count == 2 && state.active != first);
    struct bt_phone_task *second = fixture.created[1];
    assert(second->generation > first->generation && bt_phone_current(second));
    bt_phone_finished(&state, first); /* Late finish cannot release a new worker. */
    assert(state.active == second && fixture.count == 2);
    bt_phone_stopping(&state);
    assert(!bt_phone_current(second));
    bt_phone_finished(&state, second);
    assert(!state.active);
    bt_phone_resumed(&state);
    fixture.fail = 1;
    assert(!bt_phone_connected(&state, a) && !state.active);
    fixture.fail = 0;
    assert(bt_phone_connected(&state, a) && fixture.count == 3);
    struct bt_phone_task *third = fixture.created[2];
    assert(third != first && third->generation > second->generation);
    assert(!bt_phone_lifecycle_dispose(&state));
    bt_phone_stopping(&state);
    bt_phone_finished(&state, third);
    assert(bt_phone_lifecycle_dispose(&state));
    cp_log_stop();
    close(fd);
    puts("BT event lifecycle: delayed connect, duplicate, cancel/reconnect, stale finish and "
         "create failure PASS");
    return 0;
}
