#include "../src/hook_btstack/bt_phone_abi.h"
#include "../src/hook_btstack/bt_phone_lifecycle.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
static struct bt_phone_lifecycle phones;
static unsigned char remotes[BT_PHONE_PEERS][BT_PHONE_REMOTE_BYTES];
static unsigned created, fail;
static uint64_t now_ms(void) {
    return 12345;
}
static const void *test_remote_at(uint32_t address) {
    assert(address >= BT_PHONE_REMOTE_TABLE);
    unsigned slot = (address - BT_PHONE_REMOTE_TABLE) / BT_PHONE_REMOTE_BYTES;
    assert(slot < BT_PHONE_PEERS);
    return remotes[slot];
}
static int spawn(void *context, struct bt_phone_task *task) {
    (void)context;
    assert(task);
    if (fail) {
        return EAGAIN;
    }
    ++created;
    return 0;
}
#include "observer.h"
static void event(unsigned kind, unsigned status, uint32_t remote) {
    unsigned char bytes[12] = {0};
    bytes[0] = kind;
    bytes[1] = status;
    memcpy(bytes + BT_PHONE_EVENT_REMOTE_OFFSET, &remote, sizeof(remote));
    observe_event(bytes);
}
int main(void) {
    int fd = open("/dev/null", O_WRONLY);
    assert(fd >= 0 && !cp_log_start(fd, "phone-events"));
    assert(bt_phone_lifecycle_init(&phones, spawn, NULL));
    assert(!created);
    remotes[0][BT_PHONE_REMOTE_KIND_OFFSET] = BT_PHONE_REMOTE_KIND;
    remotes[0][BT_PHONE_REMOTE_STATE_OFFSET] = BT_PHONE_REMOTE_CONNECTED;
    memcpy(remotes[0] + BT_PHONE_REMOTE_ADDRESS_OFFSET, "phone!", BT_PHONE_ADDRESS_BYTES);
    event(BT_PHONE_EVENT_CONNECT_IND, 1, BT_PHONE_REMOTE_TABLE);
    event(BT_PHONE_EVENT_CONNECT_CNF, 0, BT_PHONE_REMOTE_TABLE + 1);
    assert(!created);
    event(BT_PHONE_EVENT_CONNECT_IND, 0, BT_PHONE_REMOTE_TABLE);
    struct bt_phone_task *old = phones.active;
    assert(created == 1 && bt_phone_current(old));
    event(BT_PHONE_EVENT_CONNECT_CNF, 0, BT_PHONE_REMOTE_TABLE);
    event(BT_PHONE_EVENT_AUTHENTICATED, 0, BT_PHONE_REMOTE_TABLE);
    event(BT_PHONE_EVENT_ENCRYPTION_CHANGE, 0, BT_PHONE_REMOTE_TABLE);
    assert(created == 1);
    event(BT_PHONE_EVENT_DISCONNECT, 0, BT_PHONE_REMOTE_TABLE);
    assert(!bt_phone_current(old));
    event(BT_PHONE_EVENT_CONNECT_IND, 0, BT_PHONE_REMOTE_TABLE);
    assert(created == 1);
    bt_phone_finished(&phones, old);
    assert(created == 2 && phones.active != old);
    event(BT_PHONE_EVENT_FATAL, 0, 0);
    assert(!bt_phone_current(phones.active));
    bt_phone_finished(&phones, phones.active);
    fail = 1;
    event(BT_PHONE_EVENT_INITIALIZED, 0, 0);
    assert(!phones.active);
    fail = 0;
    event(BT_PHONE_EVENT_ENCRYPTION_CHANGE, 0, BT_PHONE_REMOTE_TABLE);
    assert(created == 3 && phones.active);
    event(BT_PHONE_EVENT_DEINITIALIZED, 0, 0);
    bt_phone_finished(&phones, phones.active);
    assert(bt_phone_lifecycle_dispose(&phones));
    cp_log_stop();
    close(fd);
    return 0;
}
