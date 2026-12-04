#ifndef WLAN_BLUETOOTH_HANDOFF_CHILD_H
#define WLAN_BLUETOOTH_HANDOFF_CHILD_H
#include <stdint.h>
#include <sys/types.h>
#include "../profile/commands.h"
#define BT_HANDOFF_CHILD_STOP_TIMEOUT_MS 7000u
#define BT_HANDOFF_TYPE_FIELD WC_TYPE
#define BT_HANDOFF_PARAMS_FIELD WC_PARAMS
#define BT_HANDOFF_DEVICE_FIELD WC_DEVICE_ID
#define BT_HANDOFF_ADDRESS_LENGTH WC_BLUETOOTH_ADDRESS_BYTES
struct bt_handoff_child {
    pid_t pid;
    int input;
    uint64_t stop_at;
};
void bt_handoff_child_init(struct bt_handoff_child *child);
int bt_handoff_child_start(struct bt_handoff_child *child, const char *helper, const char *config,
                           const char *address);
void bt_handoff_child_release(struct bt_handoff_child *child, uint64_t now);
void bt_handoff_child_poll(struct bt_handoff_child *child, uint64_t now);
void bt_handoff_child_finish(struct bt_handoff_child *child);
int bt_handoff_address_valid(const char *address);
#endif
